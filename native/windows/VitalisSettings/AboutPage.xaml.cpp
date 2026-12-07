#include "pch.h"

#include "AboutPage.xaml.h"
#include "StringIds.h"
#include "Strings.h"
#include "Platform/Strings.h"
#include "Platform/UpdateChecker.h"
#include "vitalis_core.h"

#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <robuffer.h>
#include <shellapi.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if __has_include("AboutPage.g.cpp")
#include "AboutPage.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace {
        // Resource 1 of VitalisSettings.exe is the application icon (VitalisSettings.rc), the same icon as Vitalis.exe.
        constexpr WORD kAppIconResourceId = 1;
        constexpr int kIconPixels = 64;
        // The folder beside the executable that holds the third-party license texts.
        constexpr wchar_t kLicensesFolderName[] = L"licenses";
        // The only prefix of a release page that the About page links to.
        constexpr std::string_view kReleasePagePrefix = "https://github.com/";

        winrt::hstring localized(unsigned id)
        {
            return winrt::hstring{ vitalis::settings::Str(id) };
        }

        // Replaces the first {0} of a localized text.
        std::wstring withArgument(std::wstring text, std::wstring const& value)
        {
            const std::wstring placeholder = L"{0}";
            const std::size_t at = text.find(placeholder);
            if (at != std::wstring::npos) {
                text.replace(at, placeholder.size(), value);
            }
            return text;
        }

        // The core version, e.g. "0.1.0". The C ABI returns a static string that the caller must not free.
        std::string coreVersion()
        {
            return std::string(vt_core_version());
        }

        std::wstring widen(std::string const& text)
        {
            // The version and the release tags are ASCII, so each byte widens exactly.
            std::wstring out;
            out.reserve(text.size());
            for (const char character : text) {
                out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(character)));
            }
            return out;
        }

        std::int64_t nowMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        // The licenses folder beside VitalisSettings.exe.
        std::filesystem::path licensesFolder()
        {
            std::wstring path(32768, L'\0');
            const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            path.resize(length);
            return std::filesystem::path(path).parent_path() / kLicensesFolderName;
        }

        bool isReleasePage(std::string const& url)
        {
            return url.rfind(kReleasePagePrefix, 0) == 0;
        }

        // The application icon drawn into a WriteableBitmap. Nullptr when the icon cannot be read; the page then shows
        // no image. The GDI bitmap is straight-alpha, and the WriteableBitmap is premultiplied, so the colors are scaled.
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap appIconBitmap()
        {
            const HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kAppIconResourceId),
                                                             IMAGE_ICON, kIconPixels, kIconPixels, LR_DEFAULTCOLOR));
            if (icon == nullptr) {
                return nullptr;
            }

            ICONINFO info{};
            std::vector<std::uint8_t> pixels;
            int width = 0;
            int height = 0;
            if (GetIconInfo(icon, &info) != FALSE && info.hbmColor != nullptr) {
                BITMAP bitmap{};
                if (GetObjectW(info.hbmColor, sizeof(bitmap), &bitmap) != 0 && bitmap.bmWidth > 0 && bitmap.bmHeight > 0) {
                    width = bitmap.bmWidth;
                    height = bitmap.bmHeight;
                    BITMAPINFO format{};
                    format.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    format.bmiHeader.biWidth = width;
                    format.bmiHeader.biHeight = -height;  // top-down rows
                    format.bmiHeader.biPlanes = 1;
                    format.bmiHeader.biBitCount = 32;
                    format.bmiHeader.biCompression = BI_RGB;
                    pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
                    HDC screen = GetDC(nullptr);
                    if (GetDIBits(screen, info.hbmColor, 0, static_cast<UINT>(height), pixels.data(), &format,
                                  DIB_RGB_COLORS) == 0) {
                        pixels.clear();
                    }
                    ReleaseDC(nullptr, screen);
                }
            }
            if (info.hbmColor != nullptr) {
                DeleteObject(info.hbmColor);
            }
            if (info.hbmMask != nullptr) {
                DeleteObject(info.hbmMask);
            }
            DestroyIcon(icon);
            if (pixels.empty()) {
                return nullptr;
            }

            // An icon without any alpha values is opaque.
            bool hasAlpha = false;
            for (std::size_t i = 3; i < pixels.size(); i += 4) {
                if (pixels[i] != 0) {
                    hasAlpha = true;
                    break;
                }
            }

            winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap target(width, height);
            auto buffer = target.PixelBuffer();
            if (static_cast<std::size_t>(buffer.Length()) != pixels.size()) {
                return nullptr;
            }
            auto access = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
            std::uint8_t* out = nullptr;
            if (FAILED(access->Buffer(&out)) || out == nullptr) {
                return nullptr;
            }
            for (std::size_t i = 0; i < pixels.size(); i += 4) {
                const std::uint32_t alpha = hasAlpha ? pixels[i + 3] : 255u;
                out[i] = static_cast<std::uint8_t>(pixels[i] * alpha / 255u);
                out[i + 1] = static_cast<std::uint8_t>(pixels[i + 1] * alpha / 255u);
                out[i + 2] = static_cast<std::uint8_t>(pixels[i + 2] * alpha / 255u);
                out[i + 3] = static_cast<std::uint8_t>(alpha);
            }
            target.Invalidate();
            return target;
        }

        // The IUpdateCore of the About page. The core handle belongs to the UI thread, so each call runs there, and the
        // worker thread that runs the check waits for the answer. The UI thread never waits, so this cannot deadlock.
        // When the page is gone, the calls answer as "nothing", which the checker reports as not configured or failed.
        class UiThreadUpdateCore final : public vitalis::IUpdateCore {
        public:
            UiThreadUpdateCore(vitalis::settings::CoreSettings& core, winrt::Microsoft::UI::Dispatching::DispatcherQueue ui,
                               std::shared_ptr<bool> alive)
                : core_(core), ui_(std::move(ui)), alive_(std::move(alive))
            {
            }

            std::optional<std::string> RequestUrl() override
            {
                // An empty URL is the core's "not configured": nullopt makes the checker make no request.
                const std::optional<std::string> url = runOnUi([this] { return core_.UpdateRequestUrl(); });
                if (!url || url->empty()) {
                    return std::nullopt;
                }
                return url;
            }

            std::optional<std::string> Evaluate(std::uint16_t httpStatus, std::string_view body, std::int64_t nowMs) override
            {
                const std::string text(body);
                return runOnUi([this, httpStatus, text, nowMs] { return core_.UpdateEvaluate(httpStatus, text, nowMs); });
            }

        private:
            // Runs work on the UI thread and returns its result, or a default result when the page is gone or the queue
            // refuses. Must not be called from the UI thread itself.
            template <typename Work>
            auto runOnUi(Work work) -> decltype(work())
            {
                using Result = decltype(work());
                std::promise<Result> answer;
                std::future<Result> result = answer.get_future();
                const std::shared_ptr<bool> alive = alive_;
                const bool queued = ui_.TryEnqueue([&answer, &work, alive] {
                    try {
                        answer.set_value(*alive ? work() : Result{});
                    }
                    catch (...) {
                        answer.set_value(Result{});
                    }
                });
                if (!queued) {
                    return Result{};
                }
                return result.get();
            }

            vitalis::settings::CoreSettings& core_;
            winrt::Microsoft::UI::Dispatching::DispatcherQueue ui_;
            std::shared_ptr<bool> alive_;
        };
    }

    AboutPage::AboutPage()
    {
        InitializeComponent();
        core_ = vitalis::settings::CoreSettings::Create();

        AppNameText().Text(L"Vitalis");
        VersionText().Text(winrt::hstring{ withArgument(vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_ABOUT_VERSION),
                                                        widen(coreVersion())) });
        CopyrightText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_COPYRIGHT));
        if (const auto icon = appIconBitmap(); icon) {
            AppIconImage().Source(icon);
        }

        UpdatesTitleText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATES_TITLE));
        CheckUpdatesButton().Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_CHECK)));
        CheckUpdatesButton().Click([this](auto const&, auto const&) { StartCheck(); });
        ReleaseLink().Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_OPEN)));

        LicensesTitleText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_TITLE));
        LicenseVitalisText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_VITALIS));
        LicenseSdkText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_SDK));
        LicensesFolderButton().Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_FOLDER)));
        LicensesFolderButton().Click([this](auto const&, auto const&) { OpenLicensesFolder(); });
        ShowLicensesFolderState();

        // The same instructions as the first-run hint of the tray (Resources.resw, hint.first_run.*).
        PinTitleText().Text(localized(vitalis::strings::IDS_HINT_FIRST_RUN_TITLE));
        PinBodyText().Text(localized(vitalis::strings::IDS_HINT_FIRST_RUN_BODY));

        // The check runs each time the page opens, and never on its own otherwise.
        Loaded([this](auto const&, auto const&) { StartCheck(); });
    }

    AboutPage::~AboutPage()
    {
        // A check still running finds its callbacks stopped.
        *alive_ = false;
    }

    void AboutPage::OnCapabilitiesChanged()
    {
        // The page shows no capability data.
    }

    void AboutPage::StartCheck()
    {
        if (checking_) {
            return;
        }
        if (!core_) {
            ShowOutcome(std::nullopt);
            return;
        }
        checking_ = true;
        ShowChecking();

        const std::shared_ptr<bool> alive = alive_;
        const winrt::Microsoft::UI::Dispatching::DispatcherQueue ui =
            winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        vitalis::settings::CoreSettings* core = &*core_;
        AboutPage* self = this;
        const std::string version = coreVersion();
        try {
            std::thread([alive, ui, core, self, version] {
                std::optional<vitalis::UpdateOutcome> outcome;
                try {
                    // The HTTP GET blocks here, on the worker thread. The core calls are marshaled to the UI thread.
                    vitalis::WinHttpUpdateHttp http;
                    UiThreadUpdateCore updateCore(*core, ui, alive);
                    vitalis::UpdateChecker checker(updateCore, http, version);
                    outcome = checker.Check(nowMs());
                }
                catch (...) {
                    outcome.reset();
                }
                ui.TryEnqueue([alive, self, outcome] {
                    if (*alive) {
                        self->ShowOutcome(outcome);
                    }
                });
            }).detach();
        }
        catch (const std::system_error&) {
            ShowOutcome(std::nullopt);
        }
    }

    void AboutPage::ShowChecking()
    {
        CheckUpdatesButton().IsEnabled(false);
        ReleaseLink().Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
        UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_CHECKING));
    }

    void AboutPage::ShowOutcome(std::optional<vitalis::UpdateOutcome> const& outcome)
    {
        checking_ = false;
        CheckUpdatesButton().IsEnabled(true);
        ReleaseLink().Visibility(winrt::Microsoft::UI::Xaml::Visibility::Collapsed);

        if (!outcome) {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_FAILED));
            return;
        }
        const std::string& status = outcome->status;
        if (status == "update_available") {
            UpdateStatusText().Text(winrt::hstring{ withArgument(
                vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_AVAILABLE), widen(outcome->latest)) });
            if (isReleasePage(outcome->releaseUrl)) {
                try {
                    ReleaseLink().NavigateUri(winrt::Windows::Foundation::Uri{ winrt::to_hstring(outcome->releaseUrl) });
                    ReleaseLink().Visibility(winrt::Microsoft::UI::Xaml::Visibility::Visible);
                }
                catch (const winrt::hresult_error&) {
                    // A link that does not parse is left out; the status text still says there is an update.
                }
            }
        }
        else if (status == "up_to_date") {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_UPTODATE));
        }
        else if (status == "not_configured") {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_NOTCONFIGURED));
        }
        else if (status == "not_found") {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_NOTFOUND));
        }
        else if (status == "rate_limited") {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_RATELIMITED));
        }
        else {
            UpdateStatusText().Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_FAILED));
        }
    }

    void AboutPage::ShowLicensesFolderState()
    {
        std::error_code error;
        const bool present = std::filesystem::is_directory(licensesFolder(), error) && !error;
        // Without the folder the button is collapsed: no space is left, and it is out of the UI Automation tree and the tab order.
        LicensesFolderButton().Visibility(present ? winrt::Microsoft::UI::Xaml::Visibility::Visible
                                                  : winrt::Microsoft::UI::Xaml::Visibility::Collapsed);
        LicensesFolderButton().IsEnabled(present);
    }

    void AboutPage::OpenLicensesFolder()
    {
        const std::filesystem::path folder = licensesFolder();
        std::error_code error;
        if (std::filesystem::is_directory(folder, error) && !error) {
            ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ShowLicensesFolderState();
    }
}
