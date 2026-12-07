// Offscreen page renderer of VitalisSettings.exe (RenderPageMode.h). How the picture is made:
//
// - The page is the real shell: a SettingsWindow with its NavigationView, the page selected the way --page selects it
//   (SettingsWindow::SetPage). For "gallery" it is the content of the gallery window (GalleryContent). No copy of a layout.
// - The window is placed at x = -32000 (off every monitor), at the requested size in DIP, and shown with SW_SHOWNOACTIVATE.
//   XAML lays out a window only while it is shown, so the show is needed; the activation is not, so the focus stays where it
//   was, and the window is never drawn on a monitor.
// - The picture is RenderTargetBitmap::RenderAsync of the window's content: XAML renders the app's own visual tree into
//   memory. It reads no screen and no window DC, so it works while the display is off or the session is locked. PrintWindow
//   and screen capture do not: a locked session gives a black picture.
// - Mica is not in the picture (RenderTargetBitmap draws the visual tree, not the system backdrop). The bitmap is composited
//   over the solid base colour of the theme (0x202020 dark, 0xF3F3F3 light), so the PNG has no transparent pixels.
// - The window's minimum size (880 x 640 DIP, SettingsWindow) is lifted for the render only, by a subclass that runs after
//   the window's own. A 640 x 640 request then gives a 640 x 640 picture, so the layout below the product minimum is visible.
// - The data folder: VITALIS_DATA_DIR when it is an absolute path (AppPaths honors it), otherwise an empty folder of this
//   run in the temp folder. The pages read default settings, and %LOCALAPPDATA%\Vitalis is neither read nor written. The
//   folder of this run is removed at the end.
// - The UI language and the number style are fixed before the first string is read (--lang, --locale).
// - Opening the About page starts an update check (AboutPage). In this build UPDATE_REPOSITORY is empty, so the core gives no
//   request URL and no request is made.
// - No single-instance mutex and no message to a running instance: wWinMain calls RunRenderPage before both.
// - A watchdog thread ends the process with the render's exit code if the run has not finished in 18 seconds. It removes the
//   data folder of this run first, because TerminateProcess skips the cleanup at the end of RunRenderPage.
//
// Exit codes (Platform/RenderPageOptions.h): 0 the PNG is written, 1 the page or the file failed, 3 a command line error.
#include "pch.h"

#include "RenderPageMode.h"

#include "App.xaml.h"
#include "GalleryWindow.h"
#include "SettingsWindow.xaml.h"

#include "Platform/NumberFormat.h"
#include "Platform/RenderPageOptions.h"
#include "Platform/SettingsIpc.h"
#include "Platform/Strings.h"
#include "Platform/WindowSizing.h"

#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Storage.Streams.h>

#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

// SetWindowSubclass and DefSubclassProc are in Common Controls 6 (the manifest of VitalisSettings.exe declares it).
#pragma comment(lib, "comctl32.lib")

namespace vitalis::settings::render {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace dispatching = winrt::Microsoft::UI::Dispatching;
namespace imaging = winrt::Windows::Graphics::Imaging;
namespace streams = winrt::Windows::Storage::Streams;

using vitalis::render::kRenderPageExitFailed;
using vitalis::render::kRenderPageExitOk;
using vitalis::render::kRenderPageExitUsage;
using vitalis::render::RenderPageName;
using vitalis::render::RenderPageOptions;
using vitalis::render::RenderPageRequest;

// The window's left edge: off every monitor, so nothing is drawn on the screen.
constexpr int kOffscreenX = -32000;
constexpr int kOffscreenY = 0;
// Polling of the Loaded event of the page, and the most polls before the render goes on without it (5 seconds).
constexpr int kLoadedPollMs = 50;
constexpr int kLoadedPollLimit = 100;
// The wait after Loaded for the page's own async reads (disk usage and the like). A page with no ready hint gets this wait.
constexpr int kSettleMs = 800;
// The whole run must end within the 20 seconds of the requirement; the watchdog ends it earlier.
constexpr int kWatchdogMs = 18000;
// Subclass id of the render's minimum-size override ('VR').
constexpr UINT_PTR kRenderSubclassId = 0x5652;
// The solid base colours the picture is composited over: the Mica base of the theme (0xRRGGBB).
constexpr std::uint32_t kBaseDark = 0x202020;
constexpr std::uint32_t kBaseLight = 0xF3F3F3;

// The state of one run. Every step runs on the UI thread, except the watchdog, which reads only the atomics.
struct RenderState {
    bool active = false;                                             // the mode runs (set before the framework starts)
    RenderPageOptions options;                                       // the command line of the run
    std::optional<vitalis::ScopedNumberStyleOverride> numbers;       // alive for the run when --locale is given
    std::filesystem::path dataFolder;                                // the folder this run created; empty when none
    xaml::Window window{ nullptr };                                  // held until the window is closed (App holds its window the same way)
};

RenderState gState;
std::atomic<bool> gFinished{ false };
std::atomic<int> gExitCode{ kRenderPageExitFailed };

// One log line on the standard error handle, when the caller redirected it. Nothing goes to a window.
void LogLine(const std::string& text)
{
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::string line = "render-page: " + text + "\r\n";
    DWORD written = 0;
    WriteFile(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

// The UTF-8 form of a wide text, for the log line.
std::string Utf8(std::wstring_view text)
{
    if (text.empty()) {
        return std::string();
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// An HRESULT as hexadecimal text, for the log line.
std::string Hex(std::int32_t hr)
{
    char text[16] = {};
    std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(static_cast<std::uint32_t>(hr)));
    return text;
}

// The arguments of the command line, without the program name.
std::vector<std::wstring> CommandLineArguments()
{
    std::vector<std::wstring> arguments;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return arguments;
    }
    for (int i = 1; i < argc; ++i) {
        arguments.emplace_back(argv[i]);
    }
    LocalFree(argv);
    return arguments;
}

// VITALIS_DATA_DIR is honored when it is an absolute path, as AppPaths reads it. Any other case gets an empty folder of this
// run in the temp folder, so the pages read default settings and %LOCALAPPDATA%\Vitalis is never the data folder of a render.
// False when that folder cannot be made.
bool PrepareDataFolder()
{
    constexpr wchar_t kVariable[] = L"VITALIS_DATA_DIR";
    std::wstring value(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(kVariable, value.data(), static_cast<DWORD>(value.size()));
    if (length > 0 && length < value.size()) {
        value.resize(length);
        if (std::filesystem::path(value).is_absolute()) {
            return true;
        }
    }

    std::error_code ec;
    std::filesystem::path folder = std::filesystem::temp_directory_path(ec);
    if (ec || folder.empty()) {
        return false;
    }
    folder /= L"vitalis-render-" + std::to_wstring(GetCurrentProcessId());
    // A folder that an earlier run with the same process id left behind is removed, so this run starts from an empty folder.
    std::filesystem::remove_all(folder, ec);
    ec.clear();
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return false;
    }
    if (!SetEnvironmentVariableW(kVariable, folder.c_str())) {
        std::filesystem::remove_all(folder, ec);
        return false;
    }
    gState.dataFolder = folder;
    return true;
}

// Removes the folder that PrepareDataFolder made. A folder the user gave through VITALIS_DATA_DIR is never touched.
void RemoveDataFolder()
{
    if (gState.dataFolder.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove_all(gState.dataFolder, ec);
    gState.dataFolder.clear();
}

// The watchdog: a thread that ends the process if the run has not finished in time. The exit code is the one the run has
// set (1 until it succeeds), so a late end is never reported as a success that did not happen.
void StartWatchdog()
{
    // The watchdog keeps its own copy of the folder path: it reads no state that the UI thread changes.
    const std::filesystem::path folder = gState.dataFolder;
    std::thread([folder] {
        std::this_thread::sleep_for(std::chrono::milliseconds(kWatchdogMs));
        if (!gFinished.load()) {
            LogLine("timed out after 18 seconds");
        }
        // TerminateProcess skips the cleanup of RunRenderPage, so the folder of this run is removed here first.
        if (!folder.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(folder, ec);
        }
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(gExitCode.load()));
    }).detach();
}

// Resumes the coroutine on the UI thread after the delay. The waits of the render are Loaded polling and the settle time.
struct Delay {
    std::chrono::milliseconds delay;

    bool await_ready() const noexcept { return delay.count() <= 0; }

    void await_suspend(std::coroutine_handle<> resume) const
    {
        const dispatching::DispatcherQueueTimer timer = dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
        timer.Interval(std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(delay));
        timer.IsRepeating(false);
        // The handler removes itself after the first tick, so the timer and the handler do not keep each other alive.
        auto token = std::make_shared<winrt::event_token>();
        *token = timer.Tick([timer, token, resume](auto const&, auto const&) {
            timer.Stop();
            timer.Tick(*token);
            resume();
        });
        timer.Start();
    }

    void await_resume() const noexcept {}
};

// Resumes the coroutine on the next round of the UI dispatcher: the layout and the input of the page go on first.
struct NextRound {
    bool await_ready() const noexcept { return false; }

    void await_suspend(std::coroutine_handle<> resume) const
    {
        dispatching::DispatcherQueue::GetForCurrentThread().TryEnqueue([resume] { resume(); });
    }

    void await_resume() const noexcept {}
};

// Lifts the window's minimum size for the render. It runs after the window's own procedure (installed earlier, so it is
// further down the chain): DefSubclassProc first lets the window set its minimum, and then this procedure replaces it.
LRESULT CALLBACK RenderSubclassProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR /*subclassId*/,
                                    DWORD_PTR /*refData*/)
{
    const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_GETMINMAXINFO && lParam != 0) {
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = POINT{ 1, 1 };
    }
    return result;
}

HWND WindowHandleOf(xaml::Window const& window)
{
    HWND hwnd{};
    window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
    return hwnd;
}

// Places the window at (x, y) with its client area, the page, at clientWidth x clientHeight pixels. AppWindow sizes the whole
// frame, which adds the caption and the borders to the client area, so the frame is sized first, the difference the frame
// adds is measured, and the frame is then grown by that difference.
void PlaceClientArea(xaml::Window const& window, HWND hwnd, int x, int y, int clientWidth, int clientHeight)
{
    window.AppWindow().MoveAndResize(winrt::Windows::Graphics::RectInt32{ x, y, clientWidth, clientHeight });
    RECT client{};
    GetClientRect(hwnd, &client);
    const winrt::Windows::Graphics::SizeInt32 frame = window.AppWindow().Size();
    const int extraWidth = frame.Width - (client.right - client.left);
    const int extraHeight = frame.Height - (client.bottom - client.top);
    window.AppWindow().MoveAndResize(
        winrt::Windows::Graphics::RectInt32{ x, y, clientWidth + extraWidth, clientHeight + extraHeight });
}

// The sizes of the window and of its page, for the log line: the AppWindow size, the client area of the HWND and the
// layout size of the page in DIP. A render whose page is not the requested size shows the difference here.
std::string SizeReport(xaml::Window const& window, xaml::FrameworkElement const& root, HWND hwnd)
{
    RECT client{};
    GetClientRect(hwnd, &client);
    const winrt::Windows::Graphics::SizeInt32 size = window.AppWindow().Size();
    return "window " + std::to_string(size.Width) + "x" + std::to_string(size.Height) + " px, client " +
           std::to_string(client.right - client.left) + "x" + std::to_string(client.bottom - client.top) + " px, page " +
           std::to_string(static_cast<int>(root.ActualWidth())) + "x" + std::to_string(static_cast<int>(root.ActualHeight())) +
           " DIP";
}

vitalis::ipc::SettingsPage SettingsPageOf(RenderPageName page)
{
    switch (page) {
    case RenderPageName::Indicators: return vitalis::ipc::SettingsPage::Indicators;
    case RenderPageName::Disks: return vitalis::ipc::SettingsPage::Disks;
    case RenderPageName::Optional: return vitalis::ipc::SettingsPage::Optional;
    case RenderPageName::About: return vitalis::ipc::SettingsPage::About;
    case RenderPageName::General:
    case RenderPageName::Gallery:
        break;
    }
    return vitalis::ipc::SettingsPage::General;
}

// Composites premultiplied BGRA pixels over an opaque colour and makes them opaque: out = src + base * (255 - alpha) / 255.
// The result is never above 255, because src <= alpha.
void CompositeOverBase(std::vector<std::uint8_t>& pixels, std::uint32_t base)
{
    const std::uint32_t baseRed = (base >> 16) & 0xFFu;
    const std::uint32_t baseGreen = (base >> 8) & 0xFFu;
    const std::uint32_t baseBlue = base & 0xFFu;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const std::uint32_t inverse = 255u - pixels[i + 3];
        pixels[i + 0] = static_cast<std::uint8_t>(pixels[i + 0] + (baseBlue * inverse + 127u) / 255u);
        pixels[i + 1] = static_cast<std::uint8_t>(pixels[i + 1] + (baseGreen * inverse + 127u) / 255u);
        pixels[i + 2] = static_cast<std::uint8_t>(pixels[i + 2] + (baseRed * inverse + 127u) / 255u);
        pixels[i + 3] = 255;
    }
}

// The page's window and content, rendered to the PNG of the options. The failure text is set when the render fails.
// The coroutine runs on the UI thread; each co_await resumes there.
winrt::Windows::Foundation::IAsyncAction RenderPage(std::string& failure)
{
    const RenderPageOptions options = gState.options;
    const UINT dpi = GetDpiForSystem();
    const int widthPx = vitalis::ScaleDip(static_cast<int>(options.width), dpi);
    const int heightPx = vitalis::ScaleDip(static_cast<int>(options.height), dpi);

    // The content: the settings window of the page, or the content of the gallery window.
    xaml::Window window{ nullptr };
    xaml::FrameworkElement root{ nullptr };
    if (options.page == RenderPageName::Gallery) {
        window = xaml::Window{};
        window.Title(L"Vitalis settings gallery (developer)");
        root = vitalis::settings::ui::GalleryContent().as<xaml::FrameworkElement>();
        window.Content(root);
    } else {
        const auto settings = winrt::make<winrt::VitalisSettings::implementation::SettingsWindow>();
        winrt::get_self<winrt::VitalisSettings::implementation::SettingsWindow>(settings)->SetPage(SettingsPageOf(options.page));
        window = settings;
        root = window.Content().as<xaml::FrameworkElement>();
    }
    gState.window = window;
    root.RequestedTheme(options.light ? xaml::ElementTheme::Light : xaml::ElementTheme::Dark);

    auto loaded = std::make_shared<bool>(false);
    root.Loaded([loaded](auto const&, auto const&) { *loaded = true; });

    // Off screen, at the requested size (AppWindow sizes are physical pixels). Shown without activation.
    const HWND hwnd = WindowHandleOf(window);
    PlaceClientArea(window, hwnd, kOffscreenX, kOffscreenY, widthPx, heightPx);
    SetWindowSubclass(hwnd, &RenderSubclassProc, kRenderSubclassId, 0);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    // The page is loaded and laid out: Loaded, two rounds of the dispatcher, then the settle time for the page's reads.
    for (int poll = 0; poll < kLoadedPollLimit && !*loaded; ++poll) {
        co_await Delay{ std::chrono::milliseconds(kLoadedPollMs) };
    }
    if (!*loaded) {
        LogLine("the page did not report Loaded; rendering after the wait");
    }
    co_await NextRound{};
    co_await NextRound{};
    // WinUI may size a window that was shown without a size of its own at its first layout, so the requested size is
    // applied again once the page is loaded.
    PlaceClientArea(window, hwnd, kOffscreenX, kOffscreenY, widthPx, heightPx);
    co_await NextRound{};
    co_await NextRound{};
    co_await Delay{ std::chrono::milliseconds(kSettleMs) };
    LogLine(SizeReport(window, root, hwnd) + " (requested " + std::to_string(options.width) + "x" +
            std::to_string(options.height) + " DIP at " + std::to_string(dpi) + " DPI)");

    // The pixels of the window's content, read from XAML's own visual tree.
    xaml::Media::Imaging::RenderTargetBitmap bitmap;
    co_await bitmap.RenderAsync(root);
    const std::uint32_t pixelWidth = static_cast<std::uint32_t>(bitmap.PixelWidth());
    const std::uint32_t pixelHeight = static_cast<std::uint32_t>(bitmap.PixelHeight());
    const streams::IBuffer buffer = co_await bitmap.GetPixelsAsync();
    std::vector<std::uint8_t> pixels(buffer.Length());
    streams::DataReader::FromBuffer(buffer).ReadBytes(pixels);
    if (pixelWidth == 0 || pixelHeight == 0 ||
        pixels.size() != static_cast<std::size_t>(pixelWidth) * pixelHeight * 4u) {
        failure = "the page has no pixels to write";
        co_return;
    }
    CompositeOverBase(pixels, options.light ? kBaseLight : kBaseDark);

    // The PNG, encoded by BitmapEncoder into memory, then written to the file.
    streams::InMemoryRandomAccessStream stream;
    imaging::BitmapEncoder encoder =
        co_await imaging::BitmapEncoder::CreateAsync(imaging::BitmapEncoder::PngEncoderId(), stream);
    encoder.SetPixelData(imaging::BitmapPixelFormat::Bgra8, imaging::BitmapAlphaMode::Premultiplied, pixelWidth, pixelHeight,
                         96.0, 96.0, pixels);
    co_await encoder.FlushAsync();

    const std::uint64_t size = stream.Size();
    streams::DataReader reader{ stream.GetInputStreamAt(0) };
    co_await reader.LoadAsync(static_cast<std::uint32_t>(size));
    std::vector<std::uint8_t> png(static_cast<std::size_t>(size));
    reader.ReadBytes(png);

    // The PNG is written under a temporary name and renamed when it is complete, so a failed or killed run leaves no partial
    // file under the requested name.
    const std::filesystem::path file(options.outPath);
    std::filesystem::path partial = file;
    partial += L".part";
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    if (out) {
        out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        out.close();
    }
    if (!out) {
        std::filesystem::remove(partial, ec);
        failure = "the PNG cannot be written to " + Utf8(options.outPath);
        co_return;
    }
    std::filesystem::rename(partial, file, ec);
    if (ec) {
        std::filesystem::remove(partial, ec);
        failure = "the PNG cannot be written to " + Utf8(options.outPath);
        co_return;
    }
    LogLine("wrote " + Utf8(options.outPath) + " (" + std::to_string(pixelWidth) + "x" + std::to_string(pixelHeight) +
            " px, " + (options.light ? "light" : "dark") + ")");
}

// Runs the render and then leaves the framework: the window is closed and released on the dispatcher, before the exit, as
// App::OnLaunched does for the settings window.
winrt::fire_and_forget RenderJob()
{
    const auto dispatcher = dispatching::DispatcherQueue::GetForCurrentThread();
    std::string failure;
    try {
        co_await RenderPage(failure);
    } catch (const winrt::hresult_error& error) {
        failure = "the page cannot be rendered: " + Hex(error.code());
    } catch (const std::exception& error) {
        failure = std::string("the page cannot be rendered: ") + error.what();
    } catch (...) {
        failure = "the page cannot be rendered";
    }

    if (!failure.empty()) {
        LogLine(failure);
        gExitCode = kRenderPageExitFailed;
    } else {
        gExitCode = kRenderPageExitOk;
    }
    gFinished = true;

    if (gState.window) {
        gState.window.Close();
    }
    dispatcher.TryEnqueue([] { gState.window = nullptr; });
    dispatcher.TryEnqueue([] { xaml::Application::Current().Exit(); });
}

}  // namespace

bool RenderPageRequested()
{
    for (const std::wstring& argument : CommandLineArguments()) {
        if (argument == L"--render-page") {
            return true;
        }
    }
    return false;
}

int RunRenderPage()
{
    const RenderPageRequest request = vitalis::render::ParseRenderPageArguments(CommandLineArguments());
    if (!request.options) {
        LogLine(request.error.empty() ? std::string("the command line is not valid") : request.error);
        return kRenderPageExitUsage;
    }
    gState.options = *request.options;

    // The language and the number style are fixed before the first string of the process is read (Str caches the language).
    if (!gState.options.language.empty()) {
        SetSystemLanguageOverride(gState.options.language == "en-US" ? kLangEnUs : kLangPtBr);
    }
    if (!gState.options.locale.empty()) {
        gState.numbers.emplace(gState.options.locale == "en-US" ? vitalis::EnglishUnitedStatesStyle()
                                                                : vitalis::PortugueseBrazilStyle());
    }
    if (!PrepareDataFolder()) {
        LogLine("the data folder of the render cannot be made");
        return kRenderPageExitFailed;
    }

    gState.active = true;
    StartWatchdog();
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        winrt::Microsoft::UI::Xaml::Application::Start([](auto&&) {
            winrt::make<winrt::VitalisSettings::implementation::App>(vitalis::ipc::SettingsPage::General);
        });
    }
    catch (const winrt::hresult_error& error) {
        LogLine("the framework cannot be started: " + Hex(error.code()));
        gExitCode = kRenderPageExitFailed;
    }
    catch (...) {
        LogLine("the framework cannot be started");
        gExitCode = kRenderPageExitFailed;
    }
    // Start returns when the framework has left, after RenderJob closed the window (or at once after a failed start).
    RemoveDataFolder();
    return gExitCode.load();
}

bool RenderPageActive()
{
    return gState.active;
}

void StartRenderPage()
{
    // The job runs on the UI thread until it leaves the framework; App::OnLaunched returns at once.
    RenderJob();
}

}  // namespace vitalis::settings::render
