// The About page of the settings window. The page is built in code from the factories of SettingsControls.h, and the
// rules (the update status, the button, the card text) come from Platform/OptionalPageModel.h, and the license text of the
// licenses dialog comes from Platform/LicenseText.h.
#include "pch.h"

#include "AboutPage.xaml.h"
#include "IconGeometry.h"
#include "SettingsControls.h"
#include "StringIds.h"
#include "Strings.h"
#include "Platform/LicenseText.h"
#include "Platform/OptionalPageModel.h"
#include "Platform/SettingsLayout.h"
#include "Platform/TaskbarRules.h"
#include "Platform/TaskbarSupport.h"
#include "Platform/UpdateChecker.h"
#include "vitalis_core.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.h>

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
        namespace ui = vitalis::settings::ui;
        namespace xc = winrt::Microsoft::UI::Xaml::Controls;
        namespace xaml = winrt::Microsoft::UI::Xaml;
        using winrt::Microsoft::UI::Xaml::Automation::AutomationProperties;

        // Resource 1 of VitalisSettings.exe is the application icon (VitalisSettings.rc), the same icon as Vitalis.exe. The
        // app card draws it at 40 DIP. The app has no separate logo resource, so the icon is the logo of the card.
        constexpr WORD kAppIconResourceId = 1;
        constexpr int kAppIconDip = 40;
        // The folder beside the executable that holds the third-party license texts.
        constexpr wchar_t kLicensesFolderName[] = L"licenses";
        // The only prefix of a release page that the About page links to.
        constexpr std::string_view kReleasePagePrefix = "https://github.com/";
        // The Windows Settings page that shows the taskbar's other system tray icons.
        constexpr wchar_t kTaskbarSettingsUri[] = L"ms-settings:taskbar";

        winrt::hstring localized(unsigned id)
        {
            return winrt::hstring{ vitalis::settings::Str(id) };
        }

        // A style of SettingsStyles.xaml by key. Its colours are theme resources, so they follow the theme of the element.
        xaml::Style ThemeStyle(std::wstring_view key)
        {
            return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
        }

        // A card's header glyph: a fill-only UI icon of the UiIcon.* key (UiIcons.xaml) in a Viewbox. The Viewbox takes the
        // size that the card gives its icon column, and scales the 16 by 16 units of the icon to it.
        xaml::UIElement UiGlyph(std::wstring_view key)
        {
            xaml::Shapes::Path path;
            // A copy of the geometry: the resource itself cannot be set as Data (IconGeometry.h).
            path.Data(ui::IconGeometryOf(key));
            path.Style(ThemeStyle(L"SettingsIconFillStyle"));
            // The icons are drawn in a 16 by 16 view box (UiIcon.ViewBox); the Viewbox scales it to the card's icon size.
            xc::Canvas canvas;
            canvas.Width(16);
            canvas.Height(16);
            canvas.Children().Append(path);
            xc::Viewbox viewbox;
            viewbox.Child(canvas);
            return viewbox;
        }

        // The text of a status of the update card. The version is filled into the available-update text.
        winrt::hstring UpdateStatusText(vitalis::settings::UpdateStatus status, std::wstring const& latestVersion)
        {
            using vitalis::settings::UpdateStatus;
            switch (status) {
            case UpdateStatus::Checking:
                return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_CHECKING);
            case UpdateStatus::NotConfigured:
                return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_NOTCONFIGURED);
            case UpdateStatus::UpdateAvailable:
                return winrt::hstring{ vitalis::settings::FillPlaceholder(
                    vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_AVAILABLE), latestVersion) };
            case UpdateStatus::UpToDate:
                return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_UPTODATE);
            case UpdateStatus::NotFound:
                return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_NOTFOUND);
            case UpdateStatus::RateLimited:
                return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_RATELIMITED);
            case UpdateStatus::Failed:
                break;
            }
            return localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_FAILED);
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

        // Opens the taskbar page of Settings. Launcher is the first choice; an unpackaged app may be refused, and then the
        // same URI goes to ShellExecute.
        winrt::fire_and_forget OpenTaskbarSettings()
        {
            const winrt::Windows::Foundation::Uri uri{ kTaskbarSettingsUri };
            bool launched = false;
            try {
                launched = co_await winrt::Windows::System::Launcher::LaunchUriAsync(uri);
            }
            catch (const winrt::hresult_error&) {
                launched = false;
            }
            if (!launched) {
                ShellExecuteW(nullptr, L"open", kTaskbarSettingsUri, nullptr, nullptr, SW_SHOWNORMAL);
            }
        }

        // The body of the licenses dialog: the MIT line, then the notices in a read-only text box that scrolls, or the
        // fallback line when there is no text (the file is missing, empty or not UTF-8).
        xc::StackPanel LicenseDialogBody(std::wstring const& notices)
        {
            xc::TextBlock mit;
            mit.Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_MIT));
            mit.TextWrapping(xaml::TextWrapping::Wrap);

            xc::StackPanel body;
            body.Spacing(vitalis::kCardGapDip);
            body.Children().Append(mit);
            if (notices.empty()) {
                xc::TextBlock missing;
                missing.Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_MISSING));
                missing.TextWrapping(xaml::TextWrapping::Wrap);
                body.Children().Append(missing);
                return body;
            }

            // The notices keep their lines and are not wrapped, so the box scrolls both ways. The text is selectable and
            // read-only.
            xc::TextBox text;
            text.IsReadOnly(true);
            text.AcceptsReturn(true);
            text.TextWrapping(xaml::TextWrapping::NoWrap);
            text.FontFamily(xaml::Media::FontFamily{ L"Consolas" });
            text.IsSpellCheckEnabled(false);
            text.Text(winrt::hstring{ notices });

            xc::ScrollViewer scroll;
            scroll.MaxHeight(360);
            scroll.VerticalScrollBarVisibility(xc::ScrollBarVisibility::Auto);
            scroll.HorizontalScrollBarVisibility(xc::ScrollBarVisibility::Auto);
            scroll.Content(text);
            body.Children().Append(scroll);
            return body;
        }

        // Shows the third-party license text in a dialog with a Close button. The notices are read when the dialog opens and
        // are not kept after it closes: the text lives only in the dialog's own text box.
        winrt::fire_and_forget ShowLicensesDialog(xaml::XamlRoot root)
        {
            // The whole body is inside the try. No caller waits for this coroutine, so an exception that escapes would end
            // the process.
            try {
                xc::StackPanel body = LicenseDialogBody(
                    vitalis::settings::ReadLicenseText(vitalis::settings::LicenseFileIn(licensesFolder())));

                xc::ContentDialog dialog;
                dialog.XamlRoot(root);
                dialog.Title(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_TITLE)));
                dialog.Content(body);
                dialog.CloseButtonText(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_CLOSE));
                dialog.DefaultButton(xc::ContentDialogButton::Close);
                // Wide enough for the notices; the default width is narrower than the text area needs.
                dialog.MaxWidth(640);
                co_await dialog.ShowAsync();
            }
            catch (const winrt::hresult_error&) {
                // The dialog could not be shown: nothing else is done.
            }
            catch (...) {
                // The license text or the dialog failed for another reason (a file or memory error): the dialog is not shown.
            }
        }

        // The application icon drawn into a WriteableBitmap. Nullptr when the icon cannot be read; the card then shows no
        // icon. The GDI bitmap is straight-alpha, and the WriteableBitmap is premultiplied, so the colors are scaled.
        winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap appIconBitmap()
        {
            const HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kAppIconResourceId),
                                                             IMAGE_ICON, kAppIconDip, kAppIconDip, LR_DEFAULTCOLOR));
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
        if (core_) {
            const std::optional<std::string> url = core_->UpdateRequestUrl();
            configured_ = url.has_value() && !url->empty();
        }
        // Before the first check: "checking" when a repository is configured, "not configured" when it is not.
        status_ = vitalis::settings::UpdateStatusOf(configured_, false, false, "");

        // The app card: the application icon at 40 DIP, the name, and the version and author lines.
        ui::SettingsCardSpec app;
        if (const auto icon = appIconBitmap(); icon) {
            xc::Image image;
            image.Source(icon);
            app.headerIcon = image;
        }
        app.headerIconDip = kAppIconDip;
        app.header = localized(vitalis::strings::IDS_APP_NAME);
        const std::wstring version = vitalis::settings::FillPlaceholder(
            vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_ABOUT_VERSION), widen(coreVersion()));
        app.description = winrt::hstring{ vitalis::settings::ComposeAboutDescription(
            version, vitalis::settings::Str(vitalis::strings::IDS_SETTINGS_ABOUT_AUTHOR)) };

        // The taskbar hint: an informational bar that cannot be closed, with the action that opens the taskbar settings.
        taskbarHint_ = xc::InfoBar();
        taskbarHint_.Severity(xc::InfoBarSeverity::Informational);
        taskbarHint_.IsClosable(false);
        taskbarHint_.Title(localized(vitalis::strings::IDS_SETTINGS_ABOUT_TASKBAR_TITLE));
        taskbarHint_.Message(localized(vitalis::strings::IDS_SETTINGS_ABOUT_TASKBAR_BODY));
        xc::Button openTaskbar;
        openTaskbar.Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_TASKBAR_ACTION)));
        openTaskbar.Click([](auto const&, auto const&) { OpenTaskbarSettings(); });
        taskbarHint_.ActionButton(openTaskbar);
        taskbarHint_.IsOpen(false);
        AutomationProperties::SetName(taskbarHint_, localized(vitalis::strings::IDS_SETTINGS_ABOUT_TASKBAR_TITLE));

        // The update card: rebuilt by RenderUpdates from the status. The release link sits under it when an update is
        // offered.
        releaseLink_ = xc::HyperlinkButton();
        releaseLink_.Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_OPEN)));
        updatesHost_ = xc::StackPanel();
        updatesHost_.Spacing(vitalis::kCardGapDip);
        RenderUpdates();

        // The licenses: one line for the MIT license, and a button that shows the third-party license text in a dialog.
        xc::Button licensesButton;
        licensesButton.Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_OPEN)));
        licensesButton.Click([this](auto const&, auto const&) { ShowLicensesDialog(XamlRoot()); });
        xc::TextBlock mit;
        mit.Text(localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_MIT));
        mit.TextWrapping(xaml::TextWrapping::Wrap);
        std::vector<xaml::UIElement> licenseRows{ mit, licensesButton };

        ui::SettingsExpanderSpec licenses;
        licenses.headerIcon = UiGlyph(L"UiIcon.ui.license");
        licenses.header = localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_TITLE);
        licenses.description = localized(vitalis::strings::IDS_SETTINGS_ABOUT_LICENSES_DESCRIPTION);
        licenses.items = licenseRows;
        licenses.expanded = false;

        std::vector<xaml::UIElement> children{
            ui::MakePageTitle(localized(vitalis::strings::IDS_SETTINGS_ABOUT_TITLE)),
            ui::MakeSettingsCard(app),
            taskbarHint_,
            updatesHost_,
            ui::MakeSettingsExpander(licenses),
        };
        Content(ui::MakeSettingsPage(children));

        // The display mode may have changed on the General page since this page was made, so the hint is decided on each
        // load. The check runs each time the page opens, and never on its own otherwise.
        Loaded([this](auto const&, auto const&) {
            UpdateTaskbarHint();
            StartCheck();
        });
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
        status_ = vitalis::settings::UpdateStatusOf(configured_, true, false, "");
        RenderUpdates();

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

    void AboutPage::UpdateTaskbarHint()
    {
        // A newly opened core reads settings.json as it is now.
        bool taskbarMode = false;
        if (std::optional<vitalis::settings::CoreSettings> core = vitalis::settings::CoreSettings::Create()) {
            if (const auto settings = core->Get()) {
                taskbarMode = settings->GetNamedString(L"display_mode", L"") == L"taskbar";
            }
        }
        taskbarHint_.IsOpen(
            vitalis::AboutTrayHintShown(taskbarMode, vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild())));
    }

    void AboutPage::RenderUpdates()
    {
        ui::SettingsCardSpec card;
        card.headerIcon = UiGlyph(L"UiIcon.ui.refresh");
        card.header = localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATES_TITLE);
        card.description = UpdateStatusText(status_, latestVersion_);

        xc::Button check;
        check.Content(winrt::box_value(localized(vitalis::strings::IDS_SETTINGS_ABOUT_UPDATE_CHECK)));
        check.IsEnabled(vitalis::settings::UpdateCheckEnabled(configured_, checking_));
        check.Click([this](auto const&, auto const&) { StartCheck(); });
        card.control = check;

        updatesHost_.Children().Clear();
        updatesHost_.Children().Append(ui::MakeSettingsCard(card));
        if (status_ == vitalis::settings::UpdateStatus::UpdateAvailable && releaseLinkReady_) {
            updatesHost_.Children().Append(releaseLink_);
        }
    }

    void AboutPage::ShowOutcome(std::optional<vitalis::UpdateOutcome> const& outcome)
    {
        checking_ = false;
        releaseLinkReady_ = false;
        latestVersion_.clear();
        // An outcome that is missing, or a failed one, gives an empty word: the status for it is Failed.
        std::string_view word;
        if (outcome) {
            word = outcome->status;
            latestVersion_ = widen(outcome->latest);
            if (word == "update_available" && isReleasePage(outcome->releaseUrl)) {
                try {
                    releaseLink_.NavigateUri(winrt::Windows::Foundation::Uri{ winrt::to_hstring(outcome->releaseUrl) });
                    releaseLinkReady_ = true;
                }
                catch (const winrt::hresult_error&) {
                    // A link that does not parse is left out; the card text still says there is an update.
                }
            }
        }
        status_ = vitalis::settings::UpdateStatusOf(configured_, false, true, word);
        RenderUpdates();
    }
}
