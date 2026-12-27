// UI Automation probe of the taskbar widget (ADR 0022; architecture Decision 7). TaskbarProbe.h states the contract. This
// file holds the probe thread: its COM apartment, the UI Automation objects that only that thread touches, the event
// handlers, the debounce, the mailbox and the reading.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "TaskbarProbe.h"

#include "Platform/Log.h"
#include "Platform/TaskbarSupport.h"

#include <windows.h>
// The COM base types come first: UIAutomationCore.h uses the interface keyword and IUnknown.
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib, "UIAutomationCore.lib")

namespace vitalis::host {

namespace detail {

// State of one probe thread, shared by the thread, its UI Automation handlers and the TaskbarProbe object. UI Automation
// calls the handlers on its own threads, so they only set these atomics and signal the wake event. The thread writes the
// mailbox and the UI thread takes from it. The handles are closed when the last owner goes.
struct ProbeSignal {
    ProbeSignal()
        : wake(CreateEventW(nullptr, FALSE, FALSE, nullptr))
        , stop(CreateEventW(nullptr, TRUE, FALSE, nullptr))
    {
    }
    ~ProbeSignal()
    {
        if (wake != nullptr) {
            CloseHandle(wake);
        }
        if (stop != nullptr) {
            CloseHandle(stop);
        }
    }
    ProbeSignal(const ProbeSignal&) = delete;
    ProbeSignal& operator=(const ProbeSignal&) = delete;

    // A change of the taskbar was reported. It sets the pending flag and moves the debounce deadline.
    void Notify()
    {
        lastEventMs.store(GetTickCount64());
        pending.store(true);
        SetEvent(wake);
    }

    // Stores a reading for the UI thread. Only the newest one is kept: a reading not yet taken is replaced.
    void Publish(const ProbeSnapshot& snapshot)
    {
        auto newest = std::make_unique<ProbeSnapshot>(snapshot);
        std::lock_guard<std::mutex> lock(mailboxMutex);
        mailbox = std::move(newest);
    }

    // Hands the stored reading to the UI thread. Null when none is waiting.
    std::unique_ptr<ProbeSnapshot> TakeMailbox()
    {
        std::lock_guard<std::mutex> lock(mailboxMutex);
        return std::move(mailbox);
    }

    HANDLE wake;                                // auto-reset: set by Notify and RequestProbe
    HANDLE stop;                                // manual-reset: set by Stop
    std::atomic<bool> running{false};           // true from StartThread until the thread body has returned
    std::atomic<bool> pending{false};           // an event waits for its debounce
    std::atomic<bool> requested{false};         // RequestProbe asked for a reading now
    std::atomic<bool> structureChanged{false};  // a StructureChanged event of the taskbar root came since the last reading
    std::atomic<ULONGLONG> lastEventMs{0};      // tick count of the latest event
    std::mutex mailboxMutex;
    std::unique_ptr<ProbeSnapshot> mailbox;    // the newest reading not yet taken; guarded by mailboxMutex
};

}  // namespace detail

namespace {

using Microsoft::WRL::ComPtr;

// The timeout of each UI Automation call, in milliseconds. A call past it fails with UIA_E_TIMEOUT, which is reported as
// the timeout status.
constexpr DWORD kCallTimeoutMs = 500;
// The quiet time after the last event before a reading is taken (ms).
constexpr ULONGLONG kDebounceMs = 100;
// ProbeWaitMs returns this value when nothing is due; the wait passes it to WaitForMultipleObjects unchanged.
static_assert(vitalis::kProbeWaitInfinite == INFINITE, "kProbeWaitInfinite must equal INFINITE");
// Restarts of a dead probe thread allowed until a snapshot whose status is not com_error is taken.
constexpr std::uint32_t kMaxRestarts = 3;

// The window class and the automation ids of the Windows 11 taskbar (build 26300; the element table is in
// Platform/TaskbarProbeModel.cpp). Elements are found by automation id, never by the localized name.
constexpr wchar_t kTaskbarClass[] = L"Shell_TrayWnd";
constexpr wchar_t kTaskbarFrameId[] = L"TaskbarFrame";
constexpr wchar_t kStartButtonId[] = L"StartButton";
constexpr wchar_t kTrayIconId[] = L"SystemTrayIcon";

// Undoes the apartment of this thread when this object made it (S_OK or S_FALSE).
class ComScope {
public:
    explicit ComScope(HRESULT hr)
        : owned_(SUCCEEDED(hr))
    {
    }
    ~ComScope()
    {
        if (owned_) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    bool owned_;
};

// One log line of a failed UI Automation or COM call. No element name or other personal text goes into it.
void LogFailure(vitalis::Log* log, vitalis::LogLevel level, const char* text, HRESULT hr)
{
    if (log == nullptr) {
        return;
    }
    char code[16] = {};
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
    log->log(level, std::string("taskbar probe: ") + text + ", HRESULT " + code);
}

// The status of a failed call: timeout when the call ran past the timeout, element_missing when the element has gone
// (it vanished between the read and a later call), com_error otherwise.
vitalis::ProbeStatus StatusOf(HRESULT hr)
{
    if (hr == static_cast<HRESULT>(UIA_E_TIMEOUT)) {
        return vitalis::ProbeStatus::Timeout;
    }
    if (hr == static_cast<HRESULT>(UIA_E_ELEMENTNOTAVAILABLE)) {
        return vitalis::ProbeStatus::ElementMissing;
    }
    return vitalis::ProbeStatus::ComError;
}

// A BSTR of the cache as a string. The BSTR belongs to the caller, so it is freed here.
std::wstring TakeBstr(BSTR text)
{
    std::wstring value = text != nullptr ? std::wstring(text, SysStringLen(text)) : std::wstring();
    SysFreeString(text);
    return value;
}

// True when the file name of a process image path is explorer.exe, compared case-insensitively.
bool IsExplorerImage(std::wstring_view imagePath)
{
    const std::size_t slash = imagePath.find_last_of(L'\\');
    const std::wstring_view fileName = slash == std::wstring_view::npos ? imagePath : imagePath.substr(slash + 1);
    constexpr std::wstring_view kExplorer = L"explorer.exe";
    return fileName.size() == kExplorer.size() &&
           CompareStringOrdinal(fileName.data(), static_cast<int>(fileName.size()), kExplorer.data(),
                                static_cast<int>(kExplorer.size()), TRUE) == CSTR_EQUAL;
}

// True when the window belongs to explorer.exe. The taskbar of any other process is not read.
bool IsExplorerWindow(HWND window)
{
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0) {
        return false;
    }
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process == nullptr) {
        return false;
    }
    wchar_t path[1024] = {};
    DWORD length = 1024;
    const BOOL found = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    return found != FALSE && IsExplorerImage(std::wstring_view(path, length));
}

// A rectangle of UI Automation (RECT, right and bottom exclusive) as a probe rectangle of width and height.
vitalis::ProbeRect ToProbeRect(const RECT& rect)
{
    vitalis::ProbeRect out;
    out.x = static_cast<std::int32_t>(rect.left);
    out.y = static_cast<std::int32_t>(rect.top);
    out.width = static_cast<std::int32_t>(rect.right - rect.left);
    out.height = static_cast<std::int32_t>(rect.bottom - rect.top);
    return out;
}

// The name of a control type, for the probed element. Interpret does not read it. The names are literals, so no text is
// copied.
std::wstring_view ControlTypeName(CONTROLTYPEID type)
{
    switch (type) {
    case UIA_ButtonControlTypeId:
        return L"Button";
    case UIA_PaneControlTypeId:
        return L"Pane";
    case UIA_WindowControlTypeId:
        return L"Window";
    case UIA_GroupControlTypeId:
        return L"Group";
    case UIA_CustomControlTypeId:
        return L"Custom";
    default:
        return {};
    }
}

// One element of a reading, with its strings owned here. The probed view of it is built after all elements are read.
struct OwnedElement {
    std::wstring className;
    std::wstring automationId;
    std::wstring_view controlType;
    vitalis::ProbeRect bounds;
};

// Reads the cached properties of one element. The bounding rectangle is required: a wrong rectangle would move the widget,
// so a failed read fails the whole reading. The other properties are text, and a failed read leaves them empty.
HRESULT ReadCached(IUIAutomationElement* element, OwnedElement& out)
{
    BSTR text = nullptr;
    element->get_CachedClassName(&text);
    out.className = TakeBstr(text);

    text = nullptr;
    element->get_CachedAutomationId(&text);
    out.automationId = TakeBstr(text);

    CONTROLTYPEID type = 0;
    if (SUCCEEDED(element->get_CachedControlType(&type))) {
        out.controlType = ControlTypeName(type);
    }

    RECT rect = {};
    const HRESULT hr = element->get_CachedBoundingRectangle(&rect);
    if (FAILED(hr)) {
        return hr;
    }
    out.bounds = ToProbeRect(rect);
    return S_OK;
}

// Handler of StructureChanged on the Shell_TrayWnd root. It flags the change and signals the probe, so that the next
// reading resolves the elements again.
class StructureHandler final : public IUIAutomationStructureChangedEventHandler {
public:
    explicit StructureHandler(std::shared_ptr<detail::ProbeSignal> signal)
        : signal_(std::move(signal))
    {
    }
    virtual ~StructureHandler() = default;
    StructureHandler(const StructureHandler&) = delete;
    StructureHandler& operator=(const StructureHandler&) = delete;

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return refs_.fetch_add(1) + 1;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = refs_.fetch_sub(1) - 1;
        if (count == 0) {
            delete this;
        }
        return count;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationStructureChangedEventHandler)) {
            *object = static_cast<IUIAutomationStructureChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement*, StructureChangeType, SAFEARRAY*) override
    {
        signal_->structureChanged.store(true);
        signal_->Notify();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    std::shared_ptr<detail::ProbeSignal> signal_;
};

// Handler of BoundingRectangle changes on the elements the probe found. It only signals the probe.
class PropertyHandler final : public IUIAutomationPropertyChangedEventHandler {
public:
    explicit PropertyHandler(std::shared_ptr<detail::ProbeSignal> signal)
        : signal_(std::move(signal))
    {
    }
    virtual ~PropertyHandler() = default;
    PropertyHandler(const PropertyHandler&) = delete;
    PropertyHandler& operator=(const PropertyHandler&) = delete;

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return refs_.fetch_add(1) + 1;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = refs_.fetch_sub(1) - 1;
        if (count == 0) {
            delete this;
        }
        return count;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (object == nullptr) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationPropertyChangedEventHandler)) {
            *object = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement*, PROPERTYID, VARIANT) override
    {
        signal_->Notify();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    std::shared_ptr<detail::ProbeSignal> signal_;
};

// An element that one handler was added to, and whether that add succeeded. The handler is removed from the same element.
struct Watch {
    ComPtr<IUIAutomationElement> element;
    bool registered = false;
};

// Everything the probe thread owns from UI Automation: the automation object, the cache request, the conditions, the
// handlers, the watched elements and the elements kept from the last resolution. Created and destroyed on the probe
// thread only. Its destructor removes the handlers before the objects they were added to are released.
class ProbeWorker {
public:
    ProbeWorker(std::shared_ptr<detail::ProbeSignal> signal, HWND notifyWindow, UINT snapshotMessage, vitalis::Log* log)
        : signal_(std::move(signal))
        , notifyWindow_(notifyWindow)
        , snapshotMessage_(snapshotMessage)
        , log_(log)
    {
    }
    ~ProbeWorker();
    ProbeWorker(const ProbeWorker&) = delete;
    ProbeWorker& operator=(const ProbeWorker&) = delete;

    // Creates the automation object with its timeouts, the cache request, the conditions and the handlers. Returns false
    // when one of them fails; the failure is logged.
    bool Create();
    // Takes one reading of the taskbar, posts it and returns it, so the caller can decide on a settle reading.
    vitalis::ProbeResultModel Snapshot();
    // Posts a snapshot with the status and no rectangles, without a reading.
    void PostFailure(vitalis::ProbeStatus status);

private:
    // One reading. The frame and the tray start are resolved again only after a structure event of the root, when the
    // taskbar window changed, or after a failed reading. A failed call ends the reading with the status of that call.
    vitalis::ProbeResultModel Read();
    // Finds the root, the frame and the tray start and registers the watches. The frame and the tray start are kept for
    // the next readings; resolved_ tells whether both were found.
    HRESULT Resolve(HWND taskbar);
    void Post(const vitalis::ProbeResultModel& model);
    HRESULT UpdateRootWatch(HWND taskbar, IUIAutomationElement* root);
    HRESULT UpdateWatch(Watch& watch, IUIAutomationElement* element);
    void RemovePropertyWatch(Watch& watch);
    bool SameElement(IUIAutomationElement* a, IUIAutomationElement* b);
    HRESULT MakeIdCondition(const wchar_t* automationId, ComPtr<IUIAutomationCondition>& out);

    std::shared_ptr<detail::ProbeSignal> signal_;
    HWND notifyWindow_;
    UINT snapshotMessage_;
    vitalis::Log* log_;
    std::uint32_t sequence_ = 0;
    std::uint32_t buildNumber_ = 0;
    ComPtr<IUIAutomation> automation_;
    ComPtr<IUIAutomationCacheRequest> cacheRequest_;
    ComPtr<IUIAutomationCondition> controlView_;
    ComPtr<IUIAutomationCondition> frameCondition_;
    ComPtr<IUIAutomationCondition> trayCondition_;
    ComPtr<IUIAutomationStructureChangedEventHandler> structureHandler_;
    ComPtr<IUIAutomationPropertyChangedEventHandler> propertyHandler_;
    Watch rootWatch_;
    HWND rootWindow_ = nullptr;
    // The elements of the last resolution, kept between readings.
    bool resolved_ = false;
    ComPtr<IUIAutomationElement> frame_;
    ComPtr<IUIAutomationElement> tray_;
    OwnedElement trayInfo_;                   // class, automation id and control type of the tray start; bounds per reading
    Watch frameWatch_;
    Watch startWatch_;
    Watch trayWatch_;
};

ProbeWorker::~ProbeWorker()
{
    // The handlers come off on this thread, before the objects they were added to are released.
    if (automation_.Get() == nullptr) {
        return;
    }
    if (rootWatch_.registered) {
        automation_->RemoveStructureChangedEventHandler(rootWatch_.element.Get(), structureHandler_.Get());
        rootWatch_.registered = false;
    }
    RemovePropertyWatch(frameWatch_);
    RemovePropertyWatch(startWatch_);
    RemovePropertyWatch(trayWatch_);
}

bool ProbeWorker::Create()
{
    buildNumber_ = static_cast<std::uint32_t>(vitalis::CurrentBuild());

    const auto setupFailed = [this](const char* text, HRESULT hr) {
        LogFailure(log_, vitalis::LogLevel::Notice, text, hr);
        return false;
    };

    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(automation_.GetAddressOf()));
    if (FAILED(hr)) {
        return setupFailed("CUIAutomation8 cannot be created", hr);
    }

    // The timeouts are IUIAutomation2 methods, which IUIAutomation6 inherits.
    ComPtr<IUIAutomation6> automation6;
    hr = automation_.As(&automation6);
    if (SUCCEEDED(hr)) {
        hr = automation6->put_ConnectionTimeout(kCallTimeoutMs);
    }
    if (SUCCEEDED(hr)) {
        hr = automation6->put_TransactionTimeout(kCallTimeoutMs);
    }
    if (FAILED(hr)) {
        return setupFailed("the UI Automation timeouts cannot be set", hr);
    }

    // One cache request for every read. Name is not cached: it is localized and personal, and matching never uses it.
    hr = automation_->CreateCacheRequest(cacheRequest_.GetAddressOf());
    if (SUCCEEDED(hr)) {
        hr = cacheRequest_->put_TreeScope(TreeScope_Element);
    }
    const PROPERTYID cachedProperties[] = {UIA_BoundingRectanglePropertyId, UIA_ClassNamePropertyId,
                                           UIA_AutomationIdPropertyId, UIA_ControlTypePropertyId};
    for (const PROPERTYID property : cachedProperties) {
        if (SUCCEEDED(hr)) {
            hr = cacheRequest_->AddProperty(property);
        }
    }
    if (FAILED(hr)) {
        return setupFailed("the cache request cannot be built", hr);
    }

    hr = automation_->get_ControlViewCondition(controlView_.GetAddressOf());
    if (SUCCEEDED(hr)) {
        hr = MakeIdCondition(kTaskbarFrameId, frameCondition_);
    }
    if (SUCCEEDED(hr)) {
        hr = MakeIdCondition(kTrayIconId, trayCondition_);
    }
    if (FAILED(hr)) {
        return setupFailed("the search conditions cannot be built", hr);
    }

    structureHandler_.Attach(new StructureHandler(signal_));
    propertyHandler_.Attach(new PropertyHandler(signal_));
    return true;
}

// A condition for one automation id within the control view.
HRESULT ProbeWorker::MakeIdCondition(const wchar_t* automationId, ComPtr<IUIAutomationCondition>& out)
{
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_BSTR;
    value.bstrVal = SysAllocString(automationId);
    ComPtr<IUIAutomationCondition> idCondition;
    const HRESULT hr = automation_->CreatePropertyCondition(UIA_AutomationIdPropertyId, value, idCondition.GetAddressOf());
    VariantClear(&value);
    if (FAILED(hr)) {
        return hr;
    }
    return automation_->CreateAndCondition(controlView_.Get(), idCondition.Get(), out.GetAddressOf());
}

vitalis::ProbeResultModel ProbeWorker::Snapshot()
{
    const vitalis::ProbeResultModel model = Read();
    Post(model);
    return model;
}

void ProbeWorker::PostFailure(vitalis::ProbeStatus status)
{
    vitalis::ProbeResultModel model;
    model.status = status;
    Post(model);
}

vitalis::ProbeResultModel ProbeWorker::Read()
{
    // Element_missing with zero rectangles, unless a step below says otherwise. A failed call also clears resolved_, so the
    // next reading resolves the elements again.
    const auto failed = [this](HRESULT hr) {
        resolved_ = false;
        vitalis::ProbeResultModel out;
        out.status = StatusOf(hr);
        return out;
    };
    vitalis::ProbeResultModel model;

    const HWND taskbar = FindWindowW(kTaskbarClass, nullptr);
    if (taskbar == nullptr || !IsExplorerWindow(taskbar)) {
        resolved_ = false;
        model.status = vitalis::ProbeStatus::NoTaskbar;
        return model;
    }

    // The flag is read before the resolution, so a structure event that comes during it is seen by the next reading.
    const bool structureChanged = signal_->structureChanged.exchange(false);
    if (!resolved_ || structureChanged || taskbar != rootWindow_) {
        const HRESULT resolution = Resolve(taskbar);
        if (FAILED(resolution)) {
            return failed(resolution);
        }
        if (!resolved_) {
            return model;
        }
    }

    // The app area and the Start button: the direct children of the kept frame, one cached call per reading.
    std::vector<OwnedElement> elements;
    ComPtr<IUIAutomationElement> start;
    ComPtr<IUIAutomationElementArray> children;
    HRESULT hr = frame_->FindAllBuildCache(TreeScope_Children, controlView_.Get(), cacheRequest_.Get(), children.GetAddressOf());
    if (FAILED(hr)) {
        return failed(hr);
    }
    int count = 0;
    hr = children->get_Length(&count);
    if (FAILED(hr)) {
        return failed(hr);
    }
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> child;
        hr = children->GetElement(i, child.GetAddressOf());
        if (FAILED(hr)) {
            return failed(hr);
        }
        OwnedElement owned;
        hr = ReadCached(child.Get(), owned);
        if (FAILED(hr)) {
            return failed(hr);
        }
        if (start.Get() == nullptr && owned.automationId == kStartButtonId) {
            start = child;
        }
        elements.push_back(std::move(owned));
    }

    // The tray start: the element kept from the resolution, read live. One property call, no search.
    RECT trayRect = {};
    hr = tray_->get_CurrentBoundingRectangle(&trayRect);
    if (FAILED(hr)) {
        return failed(hr);
    }
    trayInfo_.bounds = ToProbeRect(trayRect);

    // The Start button is watched from this reading. The frame and the tray start keep their watches from the resolution.
    hr = UpdateWatch(startWatch_, start.Get());
    if (FAILED(hr)) {
        return failed(hr);
    }

    std::vector<vitalis::ProbedElement> views;
    views.reserve(elements.size() + 1);
    for (const OwnedElement& owned : elements) {
        views.push_back(vitalis::ProbedElement{owned.className, owned.automationId, owned.controlType, owned.bounds});
    }
    views.push_back(vitalis::ProbedElement{trayInfo_.className, trayInfo_.automationId, trayInfo_.controlType,
                                           trayInfo_.bounds});
    vitalis::ProbeResultModel result = vitalis::Interpret(views, buildNumber_);
    // The alignment is read with each reading, so ProbeSettle sees a change of it.
    result.centered = vitalis::IsTaskbarCentered(vitalis::ReadTaskbarRegistryValues().alignment);
    return result;
}

HRESULT ProbeWorker::Resolve(HWND taskbar)
{
    resolved_ = false;
    frame_.Reset();
    tray_.Reset();

    ComPtr<IUIAutomationElement> root;
    HRESULT hr = automation_->ElementFromHandle(taskbar, root.GetAddressOf());
    if (FAILED(hr)) {
        return hr;
    }
    if (root.Get() == nullptr) {
        return S_OK;
    }
    hr = UpdateRootWatch(taskbar, root.Get());
    if (FAILED(hr)) {
        return hr;
    }

    // The frame lies below the root, under the input pane of the spike. Searched here, on a resolution only.
    hr = root->FindFirst(TreeScope_Descendants, frameCondition_.Get(), frame_.GetAddressOf());
    if (FAILED(hr)) {
        return hr;
    }
    // The tray start: one cached search under the root, the narrowest scope the spike verified. The tray container
    // (TrayNotifyWnd, from x 3014 in the spike) does not contain the chevron at x 3013, so it is not used as the scope.
    hr = root->FindFirstBuildCache(TreeScope_Descendants, trayCondition_.Get(), cacheRequest_.Get(), tray_.GetAddressOf());
    if (FAILED(hr)) {
        return hr;
    }
    if (tray_.Get() != nullptr) {
        hr = ReadCached(tray_.Get(), trayInfo_);
        if (FAILED(hr)) {
            return hr;
        }
    }
    hr = UpdateWatch(frameWatch_, frame_.Get());
    if (SUCCEEDED(hr)) {
        hr = UpdateWatch(trayWatch_, tray_.Get());
    }
    if (FAILED(hr)) {
        return hr;
    }
    resolved_ = frame_.Get() != nullptr && tray_.Get() != nullptr;
    return S_OK;
}

void ProbeWorker::Post(const vitalis::ProbeResultModel& model)
{
    // The reading goes to the mailbox of this thread's state, which keeps only the newest one. The message is a wake-up
    // with no data; the UI thread takes the reading with TaskbarProbe::Take(). When the window is gone, the post fails
    // and the reading waits in the mailbox until the state is released.
    ProbeSnapshot snapshot;
    snapshot.sequence = ++sequence_;
    snapshot.status = model.status;
    snapshot.startRect = model.startRect;
    snapshot.appAreaRect = model.appAreaRect;
    snapshot.trayStartRect = model.trayStartRect;
    snapshot.widgetsRect = model.widgetsRect;
    snapshot.centered = model.centered;
    const std::uint32_t sequence = snapshot.sequence;
    signal_->Publish(snapshot);
    if (PostMessageW(notifyWindow_, snapshotMessage_, 0, 0) == FALSE) {
        return;
    }
    if (log_ != nullptr) {
        log_->log(vitalis::LogLevel::Debug, "taskbar probe: snapshot " + std::to_string(sequence) + ", status " +
                                                std::string(vitalis::ProbeStatusName(model.status)));
    }
}

bool ProbeWorker::SameElement(IUIAutomationElement* a, IUIAutomationElement* b)
{
    if (a == nullptr || b == nullptr) {
        return a == b;
    }
    BOOL same = FALSE;
    return SUCCEEDED(automation_->CompareElements(a, b, &same)) && same != FALSE;
}

// The StructureChanged handler on the root, with subtree scope. It is added again only when the taskbar window changes.
HRESULT ProbeWorker::UpdateRootWatch(HWND taskbar, IUIAutomationElement* root)
{
    if (rootWatch_.registered && rootWindow_ == taskbar) {
        return S_OK;
    }
    if (rootWatch_.registered) {
        automation_->RemoveStructureChangedEventHandler(rootWatch_.element.Get(), structureHandler_.Get());
    }
    rootWatch_.element = root;
    rootWindow_ = taskbar;
    rootWatch_.registered = false;
    const HRESULT hr = automation_->AddStructureChangedEventHandler(root, TreeScope_Subtree, nullptr, structureHandler_.Get());
    rootWatch_.registered = SUCCEEDED(hr);
    return hr;
}

// The BoundingRectangle handler on one element. It is added again only when the element changes identity.
HRESULT ProbeWorker::UpdateWatch(Watch& watch, IUIAutomationElement* element)
{
    if (SameElement(watch.element.Get(), element) && (element == nullptr || watch.registered)) {
        return S_OK;
    }
    RemovePropertyWatch(watch);
    watch.element = element;
    if (element == nullptr) {
        return S_OK;
    }
    PROPERTYID watched[1] = {UIA_BoundingRectanglePropertyId};
    const HRESULT hr = automation_->AddPropertyChangedEventHandlerNativeArray(element, TreeScope_Element, nullptr,
                                                                             propertyHandler_.Get(), watched, 1);
    watch.registered = SUCCEEDED(hr);
    return hr;
}

void ProbeWorker::RemovePropertyWatch(Watch& watch)
{
    if (watch.registered) {
        automation_->RemovePropertyChangedEventHandler(watch.element.Get(), propertyHandler_.Get());
    }
    watch.registered = false;
}

// The change notification of the Explorer advanced key (TaskbarAl and TaskbarDa). The event is auto-reset and the
// notification is one-shot, so the caller registers again after each signal. The object closes both handles when it
// goes out of scope on the probe thread.
class RegistryWatch {
public:
    RegistryWatch() = default;
    ~RegistryWatch()
    {
        if (key_ != nullptr) {
            RegCloseKey(key_);
        }
        if (event_ != nullptr) {
            CloseHandle(event_);
        }
    }
    RegistryWatch(const RegistryWatch&) = delete;
    RegistryWatch& operator=(const RegistryWatch&) = delete;

    // Opens the key and creates the event. Returns ERROR_SUCCESS, or the Win32 error of the failed step.
    DWORD Open()
    {
        HKEY key = nullptr;
        const LONG opened =
            RegOpenKeyExW(HKEY_CURRENT_USER, vitalis::kExplorerAdvancedKey, 0, KEY_NOTIFY | KEY_QUERY_VALUE, &key);
        if (opened != ERROR_SUCCESS) {
            return static_cast<DWORD>(opened);
        }
        key_ = key;
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return event_ != nullptr ? ERROR_SUCCESS : GetLastError();
    }
    // Registers for the next value change; it signals the event once. Returns ERROR_SUCCESS or the Win32 error.
    DWORD Register()
    {
        return static_cast<DWORD>(RegNotifyChangeKeyValue(key_, FALSE, REG_NOTIFY_CHANGE_LAST_SET, event_, TRUE));
    }
    HANDLE Event() const
    {
        return event_;
    }

private:
    HKEY key_ = nullptr;
    HANDLE event_ = nullptr;
};

// The body of the probe thread: the apartment, the worker, one reading at once, then the wait loop until Stop.
void RunProbe(std::shared_ptr<detail::ProbeSignal> signal, HWND notifyWindow, UINT snapshotMessage, vitalis::Log* log)
{
    // Declared first, so the apartment is undone after the worker has released its objects.
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const ComScope com(comResult);
    ProbeWorker worker(signal, notifyWindow, snapshotMessage, log);
    if (FAILED(comResult)) {
        LogFailure(log, vitalis::LogLevel::Notice, "the COM apartment cannot be entered", comResult);
        worker.PostFailure(vitalis::ProbeStatus::ComError);
        return;
    }
    if (!worker.Create()) {
        worker.PostFailure(vitalis::ProbeStatus::ComError);
        return;
    }
    // Registered before the values are read, so a change between the two is not lost. A failed step is logged once;
    // the probe then goes on without the notification and nothing retries.
    RegistryWatch registry;
    DWORD registryStatus = registry.Open();
    if (registryStatus == ERROR_SUCCESS) {
        registryStatus = registry.Register();
    }
    bool watching = registryStatus == ERROR_SUCCESS;
    if (!watching) {
        LogFailure(log, vitalis::LogLevel::Notice, "the registry notification cannot be set up",
                   HRESULT_FROM_WIN32(registryStatus));
    }
    vitalis::TaskbarRegistryValues last = vitalis::ReadTaskbarRegistryValues();

    // Each reading that an event or a request caused starts a settle run: the Windows 11 taskbar keeps moving its elements for
    // about 300 ms after its last StructureChanged event and raises no event for that motion (ADR 0022, amendment of
    // 2026-12-21). The first reading starts one too. settleDueMs is 0 while no settle reading is due.
    vitalis::ProbeSettle settle;
    settle.Begin();
    ULONGLONG settleDueMs = settle.After(worker.Snapshot()) ? GetTickCount64() + vitalis::kProbeSettleIntervalMs : 0;

    for (;;) {
        // Idle: no timeout, so the thread sleeps until an event, RequestProbe or Stop. A pending event waits for the
        // remainder of its debounce, and a settle run waits for its next reading.
        const DWORD timeout = vitalis::ProbeWaitMs(GetTickCount64(), signal->pending.load(),
                                                   signal->lastEventMs.load() + kDebounceMs, settleDueMs);
        const HANDLE handles[3] = {signal->stop, signal->wake, registry.Event()};
        const DWORD count = watching ? 3UL : 2UL;
        const DWORD waited = WaitForMultipleObjects(count, handles, FALSE, timeout);
        if (waited == WAIT_OBJECT_0 || waited == WAIT_FAILED) {
            return;
        }
        if (watching && waited == WAIT_OBJECT_0 + 2) {
            // Registered again before the read, so a change during the read is not lost.
            const DWORD again = registry.Register();
            if (again != ERROR_SUCCESS) {
                LogFailure(log, vitalis::LogLevel::Notice, "the registry notification cannot be registered again",
                           HRESULT_FROM_WIN32(again));
                watching = false;
            }
            // Only a changed value is an event; it then takes the debounce and settle path of the other events.
            const vitalis::TaskbarRegistryValues values = vitalis::ReadTaskbarRegistryValues();
            if (values != last) {
                last = values;
                signal->lastEventMs.store(GetTickCount64());
                signal->pending.store(true);
            }
        }

        const bool requested = signal->requested.exchange(false);
        const bool debounced = signal->pending.load() && GetTickCount64() >= signal->lastEventMs.load() + kDebounceMs;
        if (requested || debounced) {
            // The flags are cleared before the reads. An event that fires during the reads sets them again for the next
            // reading. This reading starts a new settle run.
            signal->pending.store(false);
            settle.Begin();
            settleDueMs = settle.After(worker.Snapshot()) ? GetTickCount64() + vitalis::kProbeSettleIntervalMs : 0;
            continue;
        }
        // A settle reading of the current run, once its pause has passed.
        if (settleDueMs != 0 && GetTickCount64() >= settleDueMs) {
            settleDueMs = settle.After(worker.Snapshot()) ? GetTickCount64() + vitalis::kProbeSettleIntervalMs : 0;
        }
    }
}

}  // namespace

TaskbarProbe::TaskbarProbe(HWND notifyWindow, UINT snapshotMessage, vitalis::Log* log)
    : notifyWindow_(notifyWindow)
    , snapshotMessage_(snapshotMessage)
    , log_(log)
{
}

TaskbarProbe::~TaskbarProbe()
{
    Stop();
}

bool TaskbarProbe::Start()
{
    if (thread_.joinable() && Alive()) {
        return true;
    }
    return StartThread();
}

bool TaskbarProbe::StartThread()
{
    auto signal = std::make_shared<detail::ProbeSignal>();
    if (signal->wake == nullptr || signal->stop == nullptr) {
        return false;
    }
    signal->running.store(true);
    const HWND window = notifyWindow_;
    const UINT message = snapshotMessage_;
    vitalis::Log* log = log_;
    try {
        // The thread holds its state through this copy of the pointer, so the state outlives this object.
        std::thread probe([signal, window, message, log] {
            RunProbe(signal, window, message, log);
            signal->running.store(false);
        });
        if (thread_.joinable()) {
            thread_.detach();
        }
        thread_ = std::move(probe);
    } catch (const std::exception&) {
        return false;
    }
    signal_ = std::move(signal);
    return true;
}

void TaskbarProbe::Stop()
{
    if (!thread_.joinable()) {
        return;
    }
    if (signal_ != nullptr) {
        SetEvent(signal_->stop);
    }
    // The UI thread does not wait. The thread removes its handlers and releases COM on its own, then exits; its state
    // stays alive until then, through the pointer the thread holds.
    thread_.detach();
    signal_.reset();
}

void TaskbarProbe::RequestProbe()
{
    if (!thread_.joinable()) {
        return;
    }
    if (!Alive()) {
        // The thread ended after a setup failure. A fresh thread takes its first reading at once, so nothing else is
        // requested. The restarts are bounded until a good snapshot is taken.
        if (restarts_ >= kMaxRestarts) {
            return;
        }
        ++restarts_;
        StartThread();
        return;
    }
    signal_->requested.store(true);
    SetEvent(signal_->wake);
}

std::unique_ptr<ProbeSnapshot> TaskbarProbe::Take()
{
    if (signal_ == nullptr) {
        return nullptr;
    }
    std::unique_ptr<ProbeSnapshot> snapshot = signal_->TakeMailbox();
    if (snapshot != nullptr && snapshot->status != vitalis::ProbeStatus::ComError) {
        restarts_ = 0;
    }
    return snapshot;
}

bool TaskbarProbe::Alive() const
{
    return signal_ != nullptr && signal_->running.load();
}

}  // namespace vitalis::host
