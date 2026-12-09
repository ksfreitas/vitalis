#include "ElevatedMode.h"

#include "ElevatedTask.h"
#include "SettingsLauncher.h"

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <sddl.h>
#include <shellapi.h>
#include <taskschd.h>

// GetUserNameExW is declared in secext.h, which expects SECURITY_WIN32 and security.h to come first.
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <security.h>
#include <secext.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "OleAut32.lib")
#pragma comment(lib, "Secur32.lib")
#pragma comment(lib, "taskschd.lib")  // CLSID_TaskScheduler and the IIDs of the Task Scheduler 2.0 interfaces

namespace vitalis::elevated {
namespace {

constexpr wchar_t kResidentFileName[] = L"Vitalis.exe";
constexpr wchar_t kQuitMessageName[] = L"Vitalis.Quit";
constexpr wchar_t kRootFolder[] = L"\\";
constexpr wchar_t kRunAsVerb[] = L"runas";
// Upper bound of an executable path (the extended-length path limit).
constexpr std::size_t kMaxPathChars = 32768;

// Releases a COM interface when the holder goes out of scope.
template <typename Interface>
class ComPtr {
public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : pointer_(std::exchange(other.pointer_, nullptr)) {}
    ComPtr& operator=(ComPtr&& other) noexcept
    {
        if (this != &other) {
            Reset();
            pointer_ = std::exchange(other.pointer_, nullptr);
        }
        return *this;
    }
    ~ComPtr() { Reset(); }

    Interface* get() const { return pointer_; }
    Interface* operator->() const { return pointer_; }
    explicit operator bool() const { return pointer_ != nullptr; }

    // Receives a new interface pointer from a COM call. Any held pointer is released first.
    Interface** receive()
    {
        Reset();
        return &pointer_;
    }

private:
    void Reset()
    {
        if (pointer_ != nullptr) {
            pointer_->Release();
            pointer_ = nullptr;
        }
    }

    Interface* pointer_ = nullptr;
};

// A BSTR freed when the holder goes out of scope.
class ScopedBstr {
public:
    explicit ScopedBstr(const wchar_t* text) : value_(SysAllocString(text)) {}
    ~ScopedBstr() { SysFreeString(value_); }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;

    BSTR get() const { return value_; }

private:
    BSTR value_;
};

// COM is initialized on this thread for the scope of one operation. A thread that already uses another apartment
// mode keeps it, and nothing is uninitialized that this scope did not start.
class ComApartment {
public:
    ComApartment() : initialized_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {}
    ~ComApartment()
    {
        if (initialized_) {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    bool initialized_;
};

// Text of an HRESULT or Win32 error for the one-line error messages. The messages hold no path and no user name.
std::wstring DescribeHresult(HRESULT hr)
{
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                            FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, static_cast<DWORD>(hr), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring text;
    if (length != 0 && buffer != nullptr) {
        text.assign(buffer, length);
        LocalFree(buffer);
    }
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
        text.pop_back();
    }
    std::wstring message = L"error " + std::to_wstring(static_cast<unsigned long>(hr));
    if (!text.empty()) {
        message += L": " + text;
    }
    return message;
}

// "Task not found" and "folder not found" are the HRESULTs the task service gives for an absent task or folder.
bool IsAbsent(HRESULT hr)
{
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

// The folder name relative to the root: "\Vitalis" gives "Vitalis".
std::wstring RelativeFolder(const std::wstring& folder)
{
    if (!folder.empty() && (folder.front() == L'\\' || folder.front() == L'/')) {
        return folder.substr(1);
    }
    return folder;
}

// Connects to the task service of the local machine as the current user. Empty, with hr set, on failure.
ComPtr<ITaskService> ConnectService(HRESULT& hr)
{
    ComPtr<ITaskService> service;
    hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
                          reinterpret_cast<void**>(service.receive()));
    if (FAILED(hr)) {
        return {};
    }
    // Four empty variants: the local machine, as the current user.
    VARIANT empty;
    VariantInit(&empty);
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) {
        return {};
    }
    return service;
}

// The folder at a full path such as \Vitalis, or the root for "\".
HRESULT GetFolderAt(ITaskService* service, const std::wstring& path, ComPtr<ITaskFolder>& folder)
{
    ScopedBstr name(path.c_str());
    return service->GetFolder(name.get(), folder.receive());
}

// The current executable, for the path of Vitalis.exe beside it.
std::wstring CurrentModulePath()
{
    std::wstring path(MAX_PATH, L'\0');
    while (true) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        if (path.size() >= kMaxPathChars) {
            return {};
        }
        path.resize(std::min(path.size() * 2, kMaxPathChars), L'\0');
    }
}

// Account names and SIDs are compared ignoring case, as Windows compares them. The caller rules out empty identities.
bool IsSameIdentity(const std::wstring& owner, const std::wstring& identity)
{
    return CompareStringOrdinal(owner.c_str(), static_cast<int>(owner.size()), identity.c_str(),
                                static_cast<int>(identity.size()), TRUE) == CSTR_EQUAL;
}

}  // namespace

ElevationState QueryElevationState(ITaskStore& tasks, IAccountResolver& resolver, bool processElevated,
                                   const std::wstring& userName, const std::wstring& userSid)
{
    ElevationState state;
    state.processElevated = processElevated;
    std::wstring owner;
    if ((userName.empty() && userSid.empty()) || !tasks.TaskOwner(kTaskFolder, kTaskName, owner)) {
        return state;
    }
    // The task service may report the owner as a SID, an account name (DOMAIN\user) or a bare user name. The owner is
    // resolved to a SID first, and the two SIDs are compared. When it does not resolve, the owner is compared with the
    // account name, the SID and, for a bare owner, the user part of the account name. Empty identities never match.
    std::wstring ownerSid;
    if (!userSid.empty() && resolver.SidOf(owner, ownerSid)) {
        state.taskInstalled = IsSameIdentity(ownerSid, userSid);
        return state;
    }
    // The user part of "DOMAIN\user" is the text after its last backslash; a name without one is its own user part.
    const std::size_t slash = userName.rfind(L'\\');
    const std::wstring userPart = slash == std::wstring::npos ? userName : userName.substr(slash + 1);
    const bool bareOwner = owner.find(L'\\') == std::wstring::npos;
    state.taskInstalled = (!userName.empty() && IsSameIdentity(owner, userName)) ||
                          (!userSid.empty() && IsSameIdentity(owner, userSid)) ||
                          (bareOwner && !userPart.empty() && IsSameIdentity(owner, userPart));
    return state;
}

ElevationState QueryElevationState()
{
    TaskSchedulerStore store;
    LookupAccountResolver resolver;
    return QueryElevationState(store, resolver, IsProcessElevated(), CurrentUserSamName(), CurrentUserSidString());
}

bool IsProcessElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok != FALSE && elevation.TokenIsElevated != 0;
}

std::wstring CurrentUserSamName()
{
    ULONG size = 0;
    if (!GetUserNameExW(NameSamCompatible, nullptr, &size) && GetLastError() != ERROR_MORE_DATA) {
        return {};
    }
    if (size == 0) {
        return {};
    }
    std::wstring name(size, L'\0');
    if (!GetUserNameExW(NameSamCompatible, name.data(), &size)) {
        return {};
    }
    // The size counts the terminating NUL; it is not part of the name.
    while (!name.empty() && name.back() == L'\0') {
        name.pop_back();
    }
    return name;
}

std::wstring CurrentUserSidString()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return {};
    }
    std::wstring sid;
    DWORD size = 0;
    // Fails by design: the call only returns the size of the TOKEN_USER structure.
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size != 0) {
        // operator new aligns the buffer for TOKEN_USER and the pointer to its SID.
        std::vector<unsigned char> buffer(size);
        if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
            const TOKEN_USER* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
            LPWSTR text = nullptr;
            if (ConvertSidToStringSidW(user->User.Sid, &text)) {
                sid = text;
                LocalFree(text);
            }
        }
    }
    CloseHandle(token);
    return sid;
}

bool LookupAccountResolver::SidOf(const std::wstring& account, std::wstring& sidString)
{
    // An identity that already is a SID needs no lookup.
    if (account.starts_with(L"S-1-")) {
        sidString = account;
        return true;
    }
    if (account.empty()) {
        return false;
    }
    DWORD sidSize = 0;
    DWORD domainSize = 0;
    SID_NAME_USE use = SidTypeUnknown;
    // The first call only reports the sizes; it fails with ERROR_INSUFFICIENT_BUFFER by design.
    LookupAccountNameW(nullptr, account.c_str(), nullptr, &sidSize, nullptr, &domainSize, &use);
    if (sidSize == 0) {
        return false;
    }
    std::vector<BYTE> sid(sidSize);
    std::wstring domain(domainSize, L'\0');
    if (!LookupAccountNameW(nullptr, account.c_str(), sid.data(), &sidSize, domain.data(), &domainSize, &use)) {
        return false;
    }
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid.data(), &text)) {
        return false;
    }
    sidString = text;
    LocalFree(text);
    return true;
}

std::optional<ElevatedTaskVerb> ParseElevatedTaskVerb(std::wstring_view text)
{
    if (text == L"enable") {
        return ElevatedTaskVerb::Enable;
    }
    if (text == L"disable") {
        return ElevatedTaskVerb::Disable;
    }
    return std::nullopt;
}

ElevatedTaskRequest FindElevatedTaskRequest(const std::vector<std::wstring>& arguments)
{
    ElevatedTaskRequest request;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] == L"--elevated-task") {
            request.present = true;
            if (i + 1 < arguments.size()) {
                request.verb = ParseElevatedTaskVerb(arguments[i + 1]);
            }
            break;
        }
    }
    return request;
}

std::wstring ResidentPathBeside(const std::wstring& moduleExecutablePath)
{
    const std::wstring folder = SettingsFolder(moduleExecutablePath);
    if (folder.empty()) {
        return {};
    }
    return folder + kResidentFileName;
}

UINT ResidentQuitMessage()
{
    static const UINT message = RegisterWindowMessageW(kQuitMessageName);
    return message;
}

bool TaskSchedulerStore::TaskOwner(const std::wstring& folder, const std::wstring& name, std::wstring& userId)
{
    ComApartment apartment;
    HRESULT hr = S_OK;
    ComPtr<ITaskService> service = ConnectService(hr);
    if (!service) {
        return false;
    }
    ComPtr<ITaskFolder> dir;
    if (FAILED(GetFolderAt(service.get(), folder, dir))) {
        return false;
    }
    ScopedBstr taskName(name.c_str());
    ComPtr<IRegisteredTask> task;
    if (FAILED(dir->GetTask(taskName.get(), task.receive()))) {
        return false;
    }
    ComPtr<ITaskDefinition> definition;
    if (FAILED(task->get_Definition(definition.receive()))) {
        return false;
    }
    ComPtr<IPrincipal> principal;
    if (FAILED(definition->get_Principal(principal.receive()))) {
        return false;
    }
    BSTR owner = nullptr;
    const bool read = SUCCEEDED(principal->get_UserId(&owner)) && owner != nullptr;
    if (read) {
        userId.assign(owner, SysStringLen(owner));
    }
    SysFreeString(owner);  // SysFreeString accepts null
    return read;
}

bool TaskSchedulerStore::RegisterTask(const std::wstring& folder, const std::wstring& name, const std::wstring& xml,
                                      std::wstring& error)
{
    ComApartment apartment;
    HRESULT hr = S_OK;
    ComPtr<ITaskService> service = ConnectService(hr);
    if (!service) {
        error = DescribeHresult(hr);
        return false;
    }
    ComPtr<ITaskFolder> dir;
    hr = GetFolderAt(service.get(), folder, dir);
    if (FAILED(hr)) {
        // The folder is created under the root when it does not exist yet.
        ComPtr<ITaskFolder> root;
        hr = GetFolderAt(service.get(), kRootFolder, root);
        if (FAILED(hr)) {
            error = DescribeHresult(hr);
            return false;
        }
        VARIANT noSddl;
        VariantInit(&noSddl);
        ScopedBstr subName(RelativeFolder(folder).c_str());
        hr = root->CreateFolder(subName.get(), noSddl, dir.receive());
        if (FAILED(hr)) {
            error = DescribeHresult(hr);
            return false;
        }
    }

    // The principal, the logon type and the run level come from the XML. The default security descriptor is kept.
    VARIANT noUser;
    VariantInit(&noUser);
    VARIANT noPassword;
    VariantInit(&noPassword);
    VARIANT sddl;
    VariantInit(&sddl);
    sddl.vt = VT_BSTR;
    sddl.bstrVal = SysAllocString(L"");
    ScopedBstr taskName(name.c_str());
    ScopedBstr xmlText(xml.c_str());
    ComPtr<IRegisteredTask> task;
    hr = dir->RegisterTask(taskName.get(), xmlText.get(), TASK_CREATE_OR_UPDATE, noUser, noPassword,
                           TASK_LOGON_INTERACTIVE_TOKEN, sddl, task.receive());
    VariantClear(&sddl);
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    return true;
}

bool TaskSchedulerStore::DeleteTask(const std::wstring& folder, const std::wstring& name, std::wstring& error)
{
    ComApartment apartment;
    HRESULT hr = S_OK;
    ComPtr<ITaskService> service = ConnectService(hr);
    if (!service) {
        error = DescribeHresult(hr);
        return false;
    }
    ComPtr<ITaskFolder> dir;
    hr = GetFolderAt(service.get(), folder, dir);
    if (IsAbsent(hr)) {
        return true;
    }
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    ScopedBstr taskName(name.c_str());
    hr = dir->DeleteTask(taskName.get(), 0);
    if (SUCCEEDED(hr) || IsAbsent(hr)) {
        return true;
    }
    error = DescribeHresult(hr);
    return false;
}

bool TaskSchedulerStore::DeleteFolderIfEmpty(const std::wstring& folder, std::wstring& error)
{
    ComApartment apartment;
    HRESULT hr = S_OK;
    ComPtr<ITaskService> service = ConnectService(hr);
    if (!service) {
        error = DescribeHresult(hr);
        return false;
    }
    ComPtr<ITaskFolder> root;
    hr = GetFolderAt(service.get(), kRootFolder, root);
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    ScopedBstr subName(RelativeFolder(folder).c_str());
    hr = root->DeleteFolder(subName.get(), 0);
    // A folder that still holds tasks is kept; the Task Scheduler refuses to delete it, which is not a failure here.
    if (SUCCEEDED(hr) || IsAbsent(hr) || hr == HRESULT_FROM_WIN32(ERROR_DIR_NOT_EMPTY)) {
        return true;
    }
    error = DescribeHresult(hr);
    return false;
}

bool TaskSchedulerStore::RunTask(const std::wstring& folder, const std::wstring& name, std::wstring& error)
{
    ComApartment apartment;
    HRESULT hr = S_OK;
    ComPtr<ITaskService> service = ConnectService(hr);
    if (!service) {
        error = DescribeHresult(hr);
        return false;
    }
    ComPtr<ITaskFolder> dir;
    hr = GetFolderAt(service.get(), folder, dir);
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    ScopedBstr taskName(name.c_str());
    ComPtr<IRegisteredTask> task;
    hr = dir->GetTask(taskName.get(), task.receive());
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    VARIANT noParameters;
    VariantInit(&noParameters);
    ComPtr<IRunningTask> running;
    hr = task->Run(noParameters, running.receive());
    if (FAILED(hr)) {
        error = DescribeHresult(hr);
        return false;
    }
    return true;
}

bool QuitResidentProcess(ipc::IIpcTransport& transport, DWORD timeoutMs)
{
    const HWND window = ipc::FindResidentWindow(transport);
    if (window == nullptr) {
        return true;
    }
    const UINT message = ResidentQuitMessage();
    if (message == 0) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    // Opened before the message is posted, so the exit can be waited for.
    HANDLE process = pid != 0 ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (!transport.Post(window, message, 0, 0)) {
        if (process != nullptr) {
            CloseHandle(process);
        }
        return false;
    }
    if (process == nullptr) {
        return false;
    }
    const DWORD waited = WaitForSingleObject(process, timeoutMs);
    CloseHandle(process);
    return waited == WAIT_OBJECT_0;
}

bool ShellElevatedLauncher::FileExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

IElevatedLauncher::Outcome ShellElevatedLauncher::RunElevated(const std::wstring& exePath,
                                                              const std::wstring& arguments, DWORD timeoutMs)
{
    Outcome outcome;
    outcome.kind = IElevatedLauncher::Kind::NotStarted;
    const std::wstring folder = SettingsFolder(exePath);

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    // NOCLOSEPROCESS returns the process handle; NOASYNC makes the call return only after the process has started.
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = kRunAsVerb;
    info.lpFile = exePath.c_str();
    info.lpParameters = arguments.c_str();
    info.lpDirectory = folder.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        // ERROR_CANCELLED is the declined UAC prompt. Read the code before anything else can overwrite it.
        if (GetLastError() == ERROR_CANCELLED) {
            outcome.kind = IElevatedLauncher::Kind::Cancelled;
        }
        return outcome;
    }
    if (info.hProcess == nullptr) {
        return outcome;
    }
    const DWORD waited = WaitForSingleObject(info.hProcess, timeoutMs);
    if (waited == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (GetExitCodeProcess(info.hProcess, &code)) {
            outcome.kind = IElevatedLauncher::Kind::Finished;
            outcome.exitCode = code;
        }
    } else if (waited == WAIT_TIMEOUT) {
        outcome.kind = IElevatedLauncher::Kind::TimedOut;
    }
    CloseHandle(info.hProcess);
    return outcome;
}

ElevatedResult RequestElevatedTask(IElevatedLauncher& launcher, const std::wstring& residentPath, ElevatedTaskVerb verb)
{
    ElevatedResult result;
    if (residentPath.empty() || !launcher.FileExists(residentPath)) {
        result.status = ElevatedResult::Status::Failed;
        result.exitCode = kExitNotStarted;
        return result;
    }
    const std::wstring arguments =
        verb == ElevatedTaskVerb::Enable ? L"--elevated-task enable" : L"--elevated-task disable";
    const IElevatedLauncher::Outcome outcome = launcher.RunElevated(residentPath, arguments, kHelperTimeoutMs);
    switch (outcome.kind) {
    case IElevatedLauncher::Kind::Cancelled:
        result.status = ElevatedResult::Status::Cancelled;
        break;
    case IElevatedLauncher::Kind::NotStarted:
        result.status = ElevatedResult::Status::Failed;
        result.exitCode = kExitNotStarted;
        break;
    case IElevatedLauncher::Kind::TimedOut:
        result.status = ElevatedResult::Status::Failed;
        result.exitCode = kExitTimedOut;
        break;
    case IElevatedLauncher::Kind::Finished:
        if (outcome.exitCode == kExitOk) {
            result.status = ElevatedResult::Status::Ok;
        } else {
            result.status = ElevatedResult::Status::Failed;
            result.exitCode = outcome.exitCode;
        }
        break;
    }
    return result;
}

ElevatedResult RequestEnableElevatedMode()
{
    ShellElevatedLauncher launcher;
    return RequestElevatedTask(launcher, ResidentPathBeside(CurrentModulePath()), ElevatedTaskVerb::Enable);
}

ElevatedResult RequestDisableElevatedMode()
{
    ShellElevatedLauncher launcher;
    return RequestElevatedTask(launcher, ResidentPathBeside(CurrentModulePath()), ElevatedTaskVerb::Disable);
}

}  // namespace vitalis::elevated
