<#
.SYNOPSIS
Throwaway diagnostic spike of the taskbar-widget feature (tasks T002 to T006 of specs/archived/taskbar-widget/plan.md).

.DESCRIPTION
Runs one of five diagnostic sections against the taskbar of the current Windows session and writes the results as JSON, or prints them when -Out is omitted. The spike is read-only, with two exceptions: the autohide and fullscreen sections register a callback-only appbar (ABM_NEW and ABM_REMOVE, no position is ever set or queried), and the zorder section creates and destroys a 160 by 40 pixel test window. With -ToggleAutoHide the autohide section also sets the taskbar state (ABM_SETSTATE) and restores it at the end. Nothing else is changed. This script is a measurement aid for the spike only: it ships nowhere and is not part of the product.

By default the output holds no personal text: each UI Automation element name in the uia section and each window title in the fullscreen section is replaced by <redacted, N chars>, where N is the original length. Class names, automation ids, control types, rectangles and counts are kept, but automation ids starting with `Appid:` are redacted too, as `Appid: <redacted>`. Use -KeepNames only for a local run and never commit its output.

Sections:
basics      OS build, taskbar rectangle, edge and state, DPI, theme and accent registry values, monitors.
autohide    Taskbar move events, callback-only appbar messages and work-area check, for -Seconds. With -ToggleAutoHide also the taskbar state before, after and restored.
uia         UI Automation tree of the taskbar to depth 6, and timing of three calls: a cached FindAll of the TaskbarFrame children, GetUpdatedCache of the tray start element and GetUpdatedCache of the Start button.
fullscreen  Foreground events and ABN_FULLSCREENAPP messages with the user notification state, for -Seconds.
zorder      Z-order of a topmost test window against the taskbar across foreground events, for -Seconds.

Windows PowerShell 5.1, no elevation, System.Windows.Automation for the UI Automation section, and one C# helper compiled with Add-Type. A section that fails records its error in the JSON and the script still exits 0. The exit code is 1 only when the helper cannot compile, the OS header cannot be read or the output cannot be written.

.PARAMETER Section
The section to run: basics, autohide, uia, fullscreen or zorder.

.PARAMETER Out
Path of the JSON file to write (UTF-8 without BOM; the parent folder is created when missing). When omitted, the JSON is printed to the console.

.PARAMETER Seconds
Length of the message-loop run in seconds for autohide, fullscreen and zorder. Default 30.

.PARAMETER Owned
zorder only. Creates the test window with Shell_TrayWnd as its owner. Information only.

.PARAMETER ToggleAutoHide
autohide only. Sets the taskbar state during the run with ABM_SETSTATE: always on top (flags 2) at about one third of -Seconds and auto-hide (flags 1) at about two thirds. The original state is restored at the end, also after an error.

.PARAMETER KeepNames
Keeps the UI Automation element names and the fullscreen window titles in the output. It also keeps the automation ids starting with `Appid:`, which are otherwise redacted. For a local run only; never commit its output.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\taskbar-spike.ps1 -Section basics -Out C:\Temp\taskbar-spike\basics.json

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File tools\windows\validate\taskbar-spike.ps1 -Section zorder -Seconds 20 -Owned
#>
param(
    [Parameter(Mandatory = $true)][ValidateSet('basics', 'autohide', 'uia', 'fullscreen', 'zorder')][string]$Section,
    [string]$Out,
    [int]$Seconds = 30,
    [switch]$Owned,
    [switch]$ToggleAutoHide,
    [switch]$KeepNames
)

$ErrorActionPreference = 'Stop'

# Version of this script, written to the header of every section.
$script:scriptVersion = '2026-12-10.3'

# One C# class with the native calls, the event callbacks and the message loop. C# 5 only.
$csharp = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

[StructLayout(LayoutKind.Sequential)]
public struct SpikeRect
{
    public int Left;
    public int Top;
    public int Right;
    public int Bottom;
}

[StructLayout(LayoutKind.Sequential)]
public struct SpikePoint
{
    public int X;
    public int Y;
}

[StructLayout(LayoutKind.Sequential)]
public struct SpikeMsg
{
    public IntPtr Hwnd;
    public uint Message;
    public IntPtr WParam;
    public IntPtr LParam;
    public uint Time;
    public SpikePoint Pt;
}

[StructLayout(LayoutKind.Sequential)]
public struct SpikeMonitorInfo
{
    public uint Size;
    public SpikeRect Monitor;
    public SpikeRect Work;
    public uint Flags;
}

[StructLayout(LayoutKind.Sequential)]
public struct SpikeAppBarData
{
    public uint Size;
    public IntPtr Hwnd;
    public uint CallbackMessage;
    public uint Edge;
    public SpikeRect Rect;
    public IntPtr LParam;
}

[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
public struct SpikeOsVersion
{
    public uint Size;
    public uint Major;
    public uint Minor;
    public uint Build;
    public uint PlatformId;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
    public string Csd;
    public ushort SpMajor;
    public ushort SpMinor;
    public ushort SuiteMask;
    public byte ProductType;
    public byte Reserved;
}

[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
public struct SpikeWndClass
{
    public uint Size;
    public uint Style;
    public IntPtr WndProc;
    public int ClsExtra;
    public int WndExtra;
    public IntPtr Instance;
    public IntPtr Icon;
    public IntPtr Cursor;
    public IntPtr Background;
    public string MenuName;
    public string ClassName;
    public IntPtr IconSmall;
}

[StructLayout(LayoutKind.Sequential)]
public struct SpikePaintStruct
{
    public IntPtr Hdc;
    public int Erase;
    public SpikeRect Paint;
    public int Restore;
    public int IncUpdate;
    [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)]
    public byte[] Reserved;
}

public delegate void SpikeWinEventProc(IntPtr hook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint thread, uint time);
public delegate IntPtr SpikeWndProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
public delegate bool SpikeEnumProc(IntPtr hwnd, IntPtr lParam);

public static class VitalisSpike
{
    const uint WINEVENT_OUTOFCONTEXT = 0x0000;
    const uint WINEVENT_SKIPOWNPROCESS = 0x0002;
    const uint EVENT_SYSTEM_FOREGROUND = 0x0003;
    const uint EVENT_OBJECT_REORDER = 0x8004;
    const uint EVENT_OBJECT_LOCATIONCHANGE = 0x800B;
    const uint ABM_NEW = 0;
    const uint ABM_REMOVE = 1;
    const uint ABM_GETSTATE = 4;
    const uint ABM_GETTASKBARPOS = 5;
    const uint ABM_SETSTATE = 0xA;
    const uint ABS_AUTOHIDE = 0x1;
    const uint ABS_ALWAYSONTOP = 0x2;
    const uint SPI_GETWORKAREA = 0x0030;
    const uint GW_HWNDPREV = 3;
    const uint WM_PAINT = 0x000F;
    const uint QS_ALLINPUT = 0x04FF;
    const uint PM_REMOVE = 0x0001;
    const uint MONITOR_DEFAULTTOPRIMARY = 1;
    const uint MONITOR_DEFAULTTONEAREST = 2;
    const uint SWP_NOSIZE = 0x0001;
    const uint SWP_NOMOVE = 0x0002;
    const uint SWP_NOACTIVATE = 0x0010;
    const uint WS_POPUP = 0x80000000;
    const uint WS_EX_TOPMOST = 0x00000008;
    const uint WS_EX_TOOLWINDOW = 0x00000080;
    const uint WS_EX_LAYERED = 0x00080000;
    const uint WS_EX_NOACTIVATE = 0x08000000;
    const uint LWA_ALPHA = 0x2;
    const int SW_SHOWNOACTIVATE = 4;
    const int SM_CXSCREEN = 0;
    const int SM_CYSCREEN = 1;
    const int LogCap = 2000;
    const string DefaultState = "QUNS_ACCEPTS_NOTIFICATIONS";

    static readonly IntPtr HwndTopmost = new IntPtr(-1);
    static readonly IntPtr DpiPerMonitorAwareV2 = new IntPtr(-4);
    static IntPtr trayHwnd = IntPtr.Zero;
    static IntPtr testHwnd = IntPtr.Zero;
    static ushort testClassAtom = 0;
    static readonly List<IntPtr> hooks = new List<IntPtr>();
    static readonly List<string> childClassList = new List<string>();
    // Taskbar state steps queued for Pump (autohide -ToggleAutoHide). Times are ms since StartClock.
    static readonly List<long> stateStepMs = new List<long>();
    static readonly List<uint> stateStepFlags = new List<uint>();
    static IntPtr stateStepTray = IntPtr.Zero;
    static int stateStepNext = 0;

    // Delegates are kept in static fields so that the garbage collector never frees them while native code holds them.
    static readonly SpikeWinEventProc trayProc = new SpikeWinEventProc(OnTrayEvent);
    static readonly SpikeWinEventProc fullscreenProc = new SpikeWinEventProc(OnFullscreenForeground);
    static readonly SpikeWinEventProc zorderProc = new SpikeWinEventProc(OnZOrderForeground);
    static readonly SpikeWndProc testWndProc = new SpikeWndProc(TestWndProc);
    static readonly SpikeEnumProc childProc = new SpikeEnumProc(CollectChild);

    public static Stopwatch Clock = new Stopwatch();
    public static readonly List<Dictionary<string, object>> EventLog = new List<Dictionary<string, object>>();
    public static readonly List<Dictionary<string, object>> AbnLog = new List<Dictionary<string, object>>();
    public static readonly Dictionary<string, int> EventCounts = new Dictionary<string, int>();
    public static readonly Dictionary<string, bool> TrayRects = new Dictionary<string, bool>();
    public static int EventTotal;
    public static int TrayEventTotal;
    public static int AbnTotal;
    public static int CallbackErrors;
    public static bool TrayHaveRect;
    public static SpikeRect TrayMin;
    public static SpikeRect TrayMax;
    public static long TrayMinArea;
    public static long TrayMaxArea;
    public static int FsForeground;
    public static int FsAbn;
    public static int FsNonDefault;
    public static int ZSamples;
    public static int ZBeforeFalse;
    public static int ZAfterFalse;
    public static bool KeepNames;

    [DllImport("ntdll.dll")]
    static extern int RtlGetVersion(ref SpikeOsVersion info);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindow(string lpClassName, string lpWindowName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

    [DllImport("user32.dll")]
    static extern bool GetWindowRect(IntPtr hWnd, out SpikeRect lpRect);

    [DllImport("user32.dll")]
    static extern bool IsChild(IntPtr hWndParent, IntPtr hWnd);

    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("user32.dll")]
    static extern uint GetDpiForWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    static extern IntPtr MonitorFromWindow(IntPtr hWnd, uint dwFlags);

    [DllImport("user32.dll")]
    static extern IntPtr MonitorFromPoint(SpikePoint pt, uint dwFlags);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool GetMonitorInfo(IntPtr hMonitor, ref SpikeMonitorInfo lpmi);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool SystemParametersInfo(uint uiAction, uint uiParam, ref SpikeRect pvParam, uint fWinIni);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern uint RegisterWindowMessage(string lpString);

    [DllImport("user32.dll")]
    static extern bool EnumChildWindows(IntPtr hWndParent, SpikeEnumProc lpEnumFunc, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr SetWinEventHook(uint eventMin, uint eventMax, IntPtr hmodWinEventProc, SpikeWinEventProc lpfnWinEventProc, uint idProcess, uint idThread, uint dwFlags);

    [DllImport("user32.dll")]
    static extern bool UnhookWinEvent(IntPtr hWinEventHook);

    [DllImport("user32.dll")]
    static extern uint MsgWaitForMultipleObjects(uint nCount, IntPtr pHandles, bool fWaitAll, uint dwMilliseconds, uint dwWakeMask);

    [DllImport("user32.dll")]
    static extern bool PeekMessage(out SpikeMsg lpMsg, IntPtr hWnd, uint wMsgFilterMin, uint wMsgFilterMax, uint wRemoveMsg);

    [DllImport("user32.dll")]
    static extern bool TranslateMessage(ref SpikeMsg lpMsg);

    [DllImport("user32.dll")]
    static extern IntPtr DispatchMessage(ref SpikeMsg lpMsg);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern ushort RegisterClassEx(ref SpikeWndClass lpwcx);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateWindowEx(uint dwExStyle, string lpClassName, string lpWindowName, uint dwStyle, int x, int y, int nWidth, int nHeight, IntPtr hWndParent, IntPtr hMenu, IntPtr hInstance, IntPtr lpParam);

    [DllImport("user32.dll")]
    static extern bool DestroyWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    static extern bool SetLayeredWindowAttributes(IntPtr hwnd, uint crKey, byte bAlpha, uint dwFlags);

    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int x, int y, int cx, int cy, uint uFlags);

    [DllImport("user32.dll")]
    static extern IntPtr GetWindow(IntPtr hWnd, uint uCmd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr DefWindowProc(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    static extern IntPtr BeginPaint(IntPtr hWnd, out SpikePaintStruct lpPaint);

    [DllImport("user32.dll")]
    static extern bool EndPaint(IntPtr hWnd, ref SpikePaintStruct lpPaint);

    [DllImport("gdi32.dll")]
    static extern IntPtr CreateSolidBrush(uint crColor);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr GetModuleHandle(string lpModuleName);

    [DllImport("shell32.dll")]
    static extern IntPtr SHAppBarMessage(uint dwMessage, ref SpikeAppBarData pData);

    [DllImport("shell32.dll")]
    static extern int SHQueryUserNotificationState(out int pquns);

    [DllImport("user32.dll")]
    static extern bool SetProcessDpiAwarenessContext(IntPtr value);

    [DllImport("user32.dll")]
    static extern int GetSystemMetrics(int nIndex);

    // ---- basic queries (section basics and the setup of the others) ----

    // Returns false when the call fails (also when awareness was already set) or when the API is missing (before Windows 10 1607).
    public static bool EnableDpiAwareness()
    {
        try
        {
            return SetProcessDpiAwarenessContext(DpiPerMonitorAwareV2);
        }
        catch (EntryPointNotFoundException)
        {
            return false;
        }
    }

    public static Dictionary<string, object> OsInfo()
    {
        SpikeOsVersion v = new SpikeOsVersion();
        v.Size = (uint)Marshal.SizeOf(typeof(SpikeOsVersion));
        v.Csd = "";
        int status = RtlGetVersion(ref v);
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["status"] = status;
        d["major"] = v.Major;
        d["minor"] = v.Minor;
        d["build"] = v.Build;
        d["platformId"] = v.PlatformId;
        d["csd"] = v.Csd;
        d["text"] = string.Format("{0}.{1}.{2}", v.Major, v.Minor, v.Build);
        return d;
    }

    public static IntPtr FindTray()
    {
        trayHwnd = FindWindow("Shell_TrayWnd", null);
        return trayHwnd;
    }

    public static uint ProcessIdOf(IntPtr hwnd)
    {
        uint pid;
        GetWindowThreadProcessId(hwnd, out pid);
        return pid;
    }

    public static Dictionary<string, object> WindowRect(IntPtr hwnd)
    {
        SpikeRect rc;
        GetWindowRect(hwnd, out rc);
        return RectDict(rc);
    }

    public static uint DpiOf(IntPtr hwnd)
    {
        return GetDpiForWindow(hwnd);
    }

    public static Dictionary<string, object> AppBarPosition(IntPtr hwnd)
    {
        SpikeAppBarData d = new SpikeAppBarData();
        d.Size = (uint)Marshal.SizeOf(typeof(SpikeAppBarData));
        d.Hwnd = hwnd;
        IntPtr ok = SHAppBarMessage(ABM_GETTASKBARPOS, ref d);
        Dictionary<string, object> r = new Dictionary<string, object>();
        r["ok"] = ok != IntPtr.Zero;
        r["edge"] = EdgeName(d.Edge);
        r["rect"] = RectDict(d.Rect);
        return r;
    }

    public static Dictionary<string, object> AppBarState(IntPtr hwnd)
    {
        SpikeAppBarData d = new SpikeAppBarData();
        d.Size = (uint)Marshal.SizeOf(typeof(SpikeAppBarData));
        d.Hwnd = hwnd;
        long flags = SHAppBarMessage(ABM_GETSTATE, ref d).ToInt64();
        Dictionary<string, object> r = new Dictionary<string, object>();
        r["raw"] = flags;
        r["autoHide"] = (flags & ABS_AUTOHIDE) != 0;
        r["alwaysOnTop"] = (flags & ABS_ALWAYSONTOP) != 0;
        return r;
    }

    public static Dictionary<string, object> PrimaryMonitor()
    {
        SpikePoint p = new SpikePoint();
        p.X = 0;
        p.Y = 0;
        IntPtr mon = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
        SpikeMonitorInfo mi = MonitorInfoOf(mon);
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["monitor"] = RectDict(mi.Monitor);
        d["work"] = RectDict(mi.Work);
        d["flags"] = mi.Flags;
        return d;
    }

    public static Dictionary<string, object> WorkArea()
    {
        SpikeRect r = new SpikeRect();
        SystemParametersInfo(SPI_GETWORKAREA, 0, ref r, 0);
        return RectDict(r);
    }

    // Screen size in physical pixels, as the process sees it after EnableDpiAwareness.
    public static Dictionary<string, object> RawScreenSize()
    {
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["width"] = GetSystemMetrics(SM_CXSCREEN);
        d["height"] = GetSystemMetrics(SM_CYSCREEN);
        return d;
    }

    public static string[] ChildClasses(IntPtr parent)
    {
        childClassList.Clear();
        EnumChildWindows(parent, childProc, IntPtr.Zero);
        return childClassList.ToArray();
    }

    public static string NotificationState()
    {
        int state;
        int hr = SHQueryUserNotificationState(out state);
        if (hr != 0) return "error 0x" + hr.ToString("X8");
        switch (state)
        {
            case 1: return "QUNS_NOT_PRESENT";
            case 2: return "QUNS_BUSY";
            case 3: return "QUNS_RUNNING_D3D_FULL_SCREEN";
            case 4: return "QUNS_PRESENTATION_MODE";
            case 5: return "QUNS_ACCEPTS_NOTIFICATIONS";
            case 6: return "QUNS_QUIET_TIME";
            case 7: return "QUNS_APP";
        }
        return "unknown " + state;
    }

    public static Dictionary<string, object>[] Head(List<Dictionary<string, object>> src, int n)
    {
        int k = Math.Min(n, src.Count);
        Dictionary<string, object>[] r = new Dictionary<string, object>[k];
        for (int i = 0; i < k; i++) r[i] = src[i];
        return r;
    }

    public static Dictionary<string, object>[] Tail(List<Dictionary<string, object>> src, int n)
    {
        int k = Math.Min(n, src.Count);
        Dictionary<string, object>[] r = new Dictionary<string, object>[k];
        for (int i = 0; i < k; i++) r[i] = src[src.Count - k + i];
        return r;
    }

    // ---- clock, hooks and message loop ----

    public static void StartClock()
    {
        Clock = Stopwatch.StartNew();
    }

    // mode 0: taskbar events (autohide); mode 1: foreground events for fullscreen; mode 2: foreground events for zorder.
    public static IntPtr AddHook(uint eventMin, uint eventMax, uint pid, int mode)
    {
        SpikeWinEventProc proc = trayProc;
        if (mode == 1) proc = fullscreenProc;
        if (mode == 2) proc = zorderProc;
        IntPtr h = SetWinEventHook(eventMin, eventMax, IntPtr.Zero, proc, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (h == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
        hooks.Add(h);
        return h;
    }

    public static void UnhookAll()
    {
        foreach (IntPtr h in hooks) UnhookWinEvent(h);
        hooks.Clear();
    }

    // Queues an ABM_SETSTATE call for the taskbar at the given time in ms since StartClock. Pump runs the queued steps in order.
    public static void QueueTaskbarState(IntPtr tray, long atMs, uint flags)
    {
        stateStepTray = tray;
        stateStepMs.Add(atMs);
        stateStepFlags.Add(flags);
    }

    // Sends ABM_SETSTATE with the flags (ABS_AUTOHIDE 1, ABS_ALWAYSONTOP 2) for the taskbar window.
    public static void SetTaskbarState(IntPtr tray, uint flags)
    {
        SpikeAppBarData d = new SpikeAppBarData();
        d.Size = (uint)Marshal.SizeOf(typeof(SpikeAppBarData));
        d.Hwnd = tray;
        d.LParam = new IntPtr((int)flags);
        SHAppBarMessage(ABM_SETSTATE, ref d);
    }

    // Runs every queued step whose time has come. Returns the time of the next step, or -1 when none is left.
    static long RunDueStateSteps()
    {
        long now = Clock.ElapsedMilliseconds;
        while (stateStepNext < stateStepMs.Count && stateStepMs[stateStepNext] <= now)
        {
            SetTaskbarState(stateStepTray, stateStepFlags[stateStepNext]);
            stateStepNext++;
        }
        return stateStepNext < stateStepMs.Count ? stateStepMs[stateStepNext] : -1;
    }

    // Runs the message loop until the given number of seconds since StartClock has passed.
    // Queued taskbar steps run from this loop at their own times; each wait ends at the next step.
    public static void Pump(int seconds)
    {
        long limit = (long)seconds * 1000L;
        while (Clock.ElapsedMilliseconds < limit)
        {
            long next = RunDueStateSteps();
            long now = Clock.ElapsedMilliseconds;
            if (now >= limit) break;
            long wait = limit - now;
            if (next >= 0 && next - now < wait) wait = next - now;
            if (wait < 1) wait = 1;
            MsgWaitForMultipleObjects(0, IntPtr.Zero, false, (uint)wait, QS_ALLINPUT);
            SpikeMsg m;
            while (PeekMessage(out m, IntPtr.Zero, 0, 0, PM_REMOVE))
            {
                TranslateMessage(ref m);
                DispatchMessage(ref m);
                if (Clock.ElapsedMilliseconds >= limit) break;
            }
        }
    }

    // ---- event callbacks (run on the thread that pumps the messages; exceptions are counted, never thrown) ----

    static void OnTrayEvent(IntPtr hook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint thread, uint time)
    {
        try
        {
            if (idObject != 0) return;
            string name = EventName(eventType);
            EventTotal++;
            int prev = 0;
            if (EventCounts.ContainsKey(name)) prev = EventCounts[name];
            EventCounts[name] = prev + 1;
            string cls = ClassOf(hwnd);
            bool inTray = (hwnd == trayHwnd) || (trayHwnd != IntPtr.Zero && IsChild(trayHwnd, hwnd));
            SpikeRect rc;
            GetWindowRect(hwnd, out rc);
            if (cls == "Shell_TrayWnd")
            {
                TrayEventTotal++;
                RecordTrayRect(rc);
            }
            Dictionary<string, object> e = new Dictionary<string, object>();
            e["ms"] = Clock.ElapsedMilliseconds;
            e["event"] = name;
            e["className"] = cls;
            e["inTrayTree"] = inTray;
            e["processName"] = ProcessNameOf(hwnd);
            e["rect"] = RectText(rc);
            AddCapped(EventLog, e);
        }
        catch (Exception)
        {
            CallbackErrors++;
        }
    }

    static void OnFullscreenForeground(IntPtr hook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint thread, uint time)
    {
        try
        {
            if (idObject != 0) return;
            FsForeground++;
            string cls = ClassOf(hwnd);
            string title = RedactText(TitleOf(hwnd));
            if (title.Length > 60) title = title.Substring(0, 60);
            SpikeRect rc;
            GetWindowRect(hwnd, out rc);
            IntPtr mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            SpikeMonitorInfo mi = MonitorInfoOf(mon);
            bool covers = rc.Left <= mi.Monitor.Left && rc.Top <= mi.Monitor.Top && rc.Right >= mi.Monitor.Right && rc.Bottom >= mi.Monitor.Bottom;
            string state = NotificationState();
            if (state != DefaultState) FsNonDefault++;
            Dictionary<string, object> e = new Dictionary<string, object>();
            e["ms"] = Clock.ElapsedMilliseconds;
            e["source"] = "foreground";
            e["className"] = cls;
            e["title"] = title;
            e["process"] = ProcessNameOf(hwnd);
            e["rect"] = RectText(rc);
            e["monitorRect"] = RectText(mi.Monitor);
            e["coversMonitor"] = covers;
            e["notificationState"] = state;
            AddCapped(EventLog, e);
        }
        catch (Exception)
        {
            CallbackErrors++;
        }
    }

    static void OnZOrderForeground(IntPtr hook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint thread, uint time)
    {
        try
        {
            if (idObject != 0) return;
            ZSamples++;
            string cls = ClassOf(hwnd);
            bool before = IsAboveTaskbar();
            if (!before) ZBeforeFalse++;
            if (testHwnd != IntPtr.Zero)
            {
                SetWindowPos(testHwnd, HwndTopmost, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            bool after = IsAboveTaskbar();
            if (!after) ZAfterFalse++;
            Dictionary<string, object> e = new Dictionary<string, object>();
            e["ms"] = Clock.ElapsedMilliseconds;
            e["source"] = "foreground";
            e["foregroundClass"] = cls;
            e["aboveTaskbarBefore"] = before;
            e["aboveTaskbarAfter"] = after;
            AddCapped(EventLog, e);
        }
        catch (Exception)
        {
            CallbackErrors++;
        }
    }

    public static void OnAppBarCallback(int code, long lp, bool readState)
    {
        try
        {
            AbnTotal++;
            Dictionary<string, object> e = new Dictionary<string, object>();
            e["ms"] = Clock.ElapsedMilliseconds;
            e["notification"] = AbnName(code);
            e["lParam"] = lp;
            if (code == 2)
            {
                FsAbn++;
                if (readState)
                {
                    string st = NotificationState();
                    e["notificationState"] = st;
                    if (st != DefaultState) FsNonDefault++;
                }
            }
            AddCapped(AbnLog, e);
        }
        catch (Exception)
        {
            CallbackErrors++;
        }
    }

    // ---- callback-only appbar: ABM_NEW and ABM_REMOVE only, never ABM_SETPOS or ABM_QUERYPOS ----

    public static SpikeAppBarWindow RegisterAppBar(bool readState)
    {
        SpikeAppBarWindow w = new SpikeAppBarWindow();
        w.CreateHandle(new CreateParams());
        try
        {
            uint msg = RegisterWindowMessage("VitalisSpikeAppBar");
            w.CallbackMessage = msg;
            w.ReadState = readState;
            SpikeAppBarData d = new SpikeAppBarData();
            d.Size = (uint)Marshal.SizeOf(typeof(SpikeAppBarData));
            d.Hwnd = w.Handle;
            d.CallbackMessage = msg;
            IntPtr ok = SHAppBarMessage(ABM_NEW, ref d);
            w.Registered = ok != IntPtr.Zero;
            return w;
        }
        catch (Exception)
        {
            w.DestroyHandle();
            throw;
        }
    }

    public static void UnregisterAppBar(SpikeAppBarWindow w)
    {
        if (w == null) return;
        try
        {
            SpikeAppBarData d = new SpikeAppBarData();
            d.Size = (uint)Marshal.SizeOf(typeof(SpikeAppBarData));
            d.Hwnd = w.Handle;
            d.CallbackMessage = w.CallbackMessage;
            SHAppBarMessage(ABM_REMOVE, ref d);
        }
        finally
        {
            w.DestroyHandle();
        }
    }

    // ---- test window for zorder: topmost, layered, tool window, no activation, solid color ----

    public static IntPtr CreateTestWindow(IntPtr owner, int x, int y, int w, int h)
    {
        if (testClassAtom == 0)
        {
            SpikeWndClass wc = new SpikeWndClass();
            wc.Size = (uint)Marshal.SizeOf(typeof(SpikeWndClass));
            wc.WndProc = Marshal.GetFunctionPointerForDelegate(testWndProc);
            wc.Instance = GetModuleHandle(null);
            wc.Background = CreateSolidBrush(0x0000A5FF);
            wc.ClassName = "VitalisSpikeZOrder";
            testClassAtom = RegisterClassEx(ref wc);
            if (testClassAtom == 0) throw new Win32Exception(Marshal.GetLastWin32Error());
        }
        testHwnd = CreateWindowEx(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "VitalisSpikeZOrder", "VitalisSpike", WS_POPUP, x, y, w, h, owner, IntPtr.Zero, GetModuleHandle(null), IntPtr.Zero);
        if (testHwnd == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error());
        SetLayeredWindowAttributes(testHwnd, 0, (byte)200, LWA_ALPHA);
        ShowWindow(testHwnd, SW_SHOWNOACTIVATE);
        return testHwnd;
    }

    public static void DestroyTestWindow()
    {
        if (testHwnd != IntPtr.Zero)
        {
            DestroyWindow(testHwnd);
            testHwnd = IntPtr.Zero;
        }
    }

    // WM_PAINT is validated with BeginPaint and EndPaint, so the window never keeps an unvalidated paint region.
    static IntPtr TestWndProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        if (msg == WM_PAINT)
        {
            SpikePaintStruct ps;
            BeginPaint(hwnd, out ps);
            EndPaint(hwnd, ref ps);
            return IntPtr.Zero;
        }
        return DefWindowProc(hwnd, msg, wParam, lParam);
    }

    // True when the test window is found by walking GW_HWNDPREV from the taskbar up to the top of the z-order.
    static bool IsAboveTaskbar()
    {
        if (testHwnd == IntPtr.Zero || trayHwnd == IntPtr.Zero) return false;
        IntPtr w = trayHwnd;
        for (int i = 0; i < 100000; i++)
        {
            w = GetWindow(w, GW_HWNDPREV);
            if (w == IntPtr.Zero) return false;
            if (w == testHwnd) return true;
        }
        return false;
    }

    static bool CollectChild(IntPtr hwnd, IntPtr lParam)
    {
        childClassList.Add(ClassOf(hwnd));
        return true;
    }

    // ---- statistics read by the sections ----

    public static Dictionary<string, object> AutoHideStats()
    {
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["eventsTotal"] = EventTotal;
        d["shellTrayWndEvents"] = TrayEventTotal;
        Dictionary<string, object> counts = new Dictionary<string, object>();
        foreach (KeyValuePair<string, int> kv in EventCounts) counts[kv.Key] = kv.Value;
        d["countsPerEvent"] = counts;
        d["distinctTrayRects"] = TrayRects.Count;
        d["trayWndRectsDistinct"] = TrayRects.Count;
        d["trayWndRectsDistinctAtLeast3"] = TrayRects.Count >= 3;
        if (TrayHaveRect)
        {
            d["minRectByArea"] = RectDict(TrayMin);
            d["maxRectByArea"] = RectDict(TrayMax);
        }
        else
        {
            d["minRectByArea"] = null;
            d["maxRectByArea"] = null;
        }
        d["abnTotal"] = AbnTotal;
        d["callbackErrors"] = CallbackErrors;
        return d;
    }

    public static Dictionary<string, object> FullscreenStats()
    {
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["defaultState"] = DefaultState;
        d["foregroundEvents"] = FsForeground;
        d["abnFullscreenAppMessages"] = FsAbn;
        d["nonDefaultNotificationStates"] = FsNonDefault;
        Dictionary<string, object> fired = new Dictionary<string, object>();
        fired["foregroundEvent"] = FsForeground > 0;
        fired["abnFullscreenApp"] = FsAbn > 0;
        fired["nonDefaultNotificationState"] = FsNonDefault > 0;
        d["sourcesFired"] = fired;
        d["callbackErrors"] = CallbackErrors;
        return d;
    }

    public static Dictionary<string, object> ZOrderStats()
    {
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["samples"] = ZSamples;
        d["aboveTaskbarFalseBeforeReassert"] = ZBeforeFalse;
        d["aboveTaskbarFalseAfterReassert"] = ZAfterFalse;
        d["callbackErrors"] = CallbackErrors;
        return d;
    }

    // ---- helpers ----

    static void AddCapped(List<Dictionary<string, object>> list, Dictionary<string, object> e)
    {
        if (list.Count < LogCap) list.Add(e);
    }

    static void RecordTrayRect(SpikeRect rc)
    {
        string key = RectText(rc);
        if (!TrayRects.ContainsKey(key)) TrayRects[key] = true;
        long area = (long)(rc.Right - rc.Left) * (rc.Bottom - rc.Top);
        if (!TrayHaveRect)
        {
            TrayHaveRect = true;
            TrayMin = rc;
            TrayMax = rc;
            TrayMinArea = area;
            TrayMaxArea = area;
            return;
        }
        if (area < TrayMinArea) { TrayMinArea = area; TrayMin = rc; }
        if (area > TrayMaxArea) { TrayMaxArea = area; TrayMax = rc; }
    }

    static SpikeMonitorInfo MonitorInfoOf(IntPtr mon)
    {
        SpikeMonitorInfo mi = new SpikeMonitorInfo();
        mi.Size = (uint)Marshal.SizeOf(typeof(SpikeMonitorInfo));
        GetMonitorInfo(mon, ref mi);
        return mi;
    }

    static string ClassOf(IntPtr hwnd)
    {
        if (hwnd == IntPtr.Zero) return "";
        StringBuilder sb = new StringBuilder(256);
        int n = GetClassName(hwnd, sb, sb.Capacity);
        if (n <= 0) return "";
        return sb.ToString();
    }

    static string TitleOf(IntPtr hwnd)
    {
        if (hwnd == IntPtr.Zero) return "";
        StringBuilder sb = new StringBuilder(512);
        int n = GetWindowText(hwnd, sb, sb.Capacity);
        if (n <= 0) return "";
        return sb.ToString();
    }

    static string ProcessNameOf(IntPtr hwnd)
    {
        uint pid;
        GetWindowThreadProcessId(hwnd, out pid);
        if (pid == 0) return "";
        Process p = null;
        try
        {
            p = Process.GetProcessById((int)pid);
            return p.ProcessName;
        }
        catch (Exception)
        {
            return "pid " + pid;
        }
        finally
        {
            if (p != null) p.Dispose();
        }
    }

    // Element names and window titles are personal text. Without -KeepNames the output keeps only their length.
    public static string RedactText(string text)
    {
        if (KeepNames || string.IsNullOrEmpty(text)) return text;
        return "<redacted, " + text.Length + " chars>";
    }

    public static string RectText(SpikeRect r)
    {
        return string.Format("{0},{1},{2},{3}", r.Left, r.Top, r.Right, r.Bottom);
    }

    public static Dictionary<string, object> RectDict(SpikeRect r)
    {
        Dictionary<string, object> d = new Dictionary<string, object>();
        d["left"] = r.Left;
        d["top"] = r.Top;
        d["right"] = r.Right;
        d["bottom"] = r.Bottom;
        d["width"] = r.Right - r.Left;
        d["height"] = r.Bottom - r.Top;
        return d;
    }

    static string EventName(uint t)
    {
        if (t == EVENT_SYSTEM_FOREGROUND) return "EVENT_SYSTEM_FOREGROUND";
        if (t == EVENT_OBJECT_REORDER) return "EVENT_OBJECT_REORDER";
        if (t == EVENT_OBJECT_LOCATIONCHANGE) return "EVENT_OBJECT_LOCATIONCHANGE";
        return "EVENT_0x" + t.ToString("X4");
    }

    static string AbnName(int code)
    {
        switch (code)
        {
            case 0: return "ABN_STATECHANGE";
            case 1: return "ABN_POSCHANGED";
            case 2: return "ABN_FULLSCREENAPP";
            case 3: return "ABN_WINDOWARRANGE";
        }
        return "ABN_UNKNOWN_" + code;
    }

    static string EdgeName(uint edge)
    {
        switch (edge)
        {
            case 0: return "left";
            case 1: return "top";
            case 2: return "right";
            case 3: return "bottom";
        }
        return "unknown";
    }
}

// Hidden window that receives the callback messages of the callback-only appbar.
public sealed class SpikeAppBarWindow : NativeWindow
{
    public uint CallbackMessage;
    public bool ReadState;
    public bool Registered;

    protected override void WndProc(ref Message m)
    {
        if (CallbackMessage != 0 && (uint)m.Msg == CallbackMessage)
        {
            try
            {
                VitalisSpike.OnAppBarCallback(m.WParam.ToInt32(), m.LParam.ToInt64(), ReadState);
            }
            catch (Exception)
            {
                VitalisSpike.CallbackErrors++;
            }
            m.Result = IntPtr.Zero;
            return;
        }
        base.WndProc(ref m);
    }
}
'@

function Initialize-Native {
    if ($null -ne ('VitalisSpike' -as [type])) { return }
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -TypeDefinition $csharp -ReferencedAssemblies @('System.Windows.Forms', 'System.Drawing') -Language CSharp
}

# The auto-hide and always-on-top flags of a state read by AppBarState, as written to the JSON.
function Get-TaskbarFlags($State) {
    $flags = [ordered]@{}
    $flags['autoHide'] = $State['autoHide']
    $flags['alwaysOnTop'] = $State['alwaysOnTop']
    return $flags
}

function New-Header([string]$Name) {
    $os = [VitalisSpike]::OsInfo()
    $tray = [VitalisSpike]::FindTray()
    $header = [ordered]@{}
    $header['section'] = $Name
    $header['timestampUtc'] = [DateTime]::UtcNow.ToString('o')
    $header['machine'] = $env:COMPUTERNAME
    $header['dpiAware'] = $script:dpiAware
    $header['taskbarState'] = $null
    if ($tray -ne [IntPtr]::Zero) { $header['taskbarState'] = Get-TaskbarFlags ([VitalisSpike]::AppBarState($tray)) }
    $header['scriptVersion'] = $script:scriptVersion
    $header['osBuild'] = $os['text']
    $header['error'] = $null
    return $header
}

function Get-RegValue([string]$Path, [string]$Name) {
    try {
        return (Get-ItemProperty -LiteralPath $Path -Name $Name -ErrorAction Stop).$Name
    }
    catch {
        return $null
    }
}

# The accent value is a DWORD in ABGR order; this converts it to #RRGGBB.
function Convert-AbgrToHex($Value) {
    if ($null -eq $Value) { return $null }
    $x = [long]$Value
    if ($x -lt 0) { $x = $x + 4294967296 }
    $r = $x -band 0xFF
    $g = ($x -shr 8) -band 0xFF
    $b = ($x -shr 16) -band 0xFF
    return ('#{0:X2}{1:X2}{2:X2}' -f $r, $g, $b)
}

function Format-Rect($Rect) {
    if ($null -eq $Rect) { return 'n/a' }
    return ('{0},{1} {2}x{3}' -f $Rect['left'], $Rect['top'], $Rect['width'], $Rect['height'])
}

function Test-SameRect($A, $B) {
    return ($A['left'] -eq $B['left']) -and ($A['top'] -eq $B['top']) -and ($A['right'] -eq $B['right']) -and ($A['bottom'] -eq $B['bottom'])
}

function Invoke-Basics($Report) {
    $tray = [VitalisSpike]::FindTray()
    $Report['trayFound'] = ($tray -ne [IntPtr]::Zero)
    $Report['trayWindowRect'] = $null
    $Report['appBarPosition'] = $null
    $Report['appBarState'] = $null
    if ($tray -ne [IntPtr]::Zero) {
        $Report['trayWindowRect'] = [VitalisSpike]::WindowRect($tray)
        $Report['trayDpi'] = [VitalisSpike]::DpiOf($tray)
        $Report['appBarPosition'] = [VitalisSpike]::AppBarPosition($tray)
        $Report['appBarState'] = [VitalisSpike]::AppBarState($tray)
    }
    else {
        $Report['error'] = 'Shell_TrayWnd not found'
    }
    $Report['os'] = [VitalisSpike]::OsInfo()
    $Report['primaryMonitor'] = [VitalisSpike]::PrimaryMonitor()
    $Report['rawScreenPixels'] = [VitalisSpike]::RawScreenSize()

    $reg = [ordered]@{}
    $reg['taskbarAl'] = Get-RegValue 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced' 'TaskbarAl'
    $themes = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
    $reg['systemUsesLightTheme'] = Get-RegValue $themes 'SystemUsesLightTheme'
    $reg['appsUseLightTheme'] = Get-RegValue $themes 'AppsUseLightTheme'
    $reg['personalizeColorPrevalence'] = Get-RegValue $themes 'ColorPrevalence'
    $reg['enableTransparency'] = Get-RegValue $themes 'EnableTransparency'
    $reg['dwmColorPrevalence'] = Get-RegValue 'HKCU:\Software\Microsoft\Windows\DWM' 'ColorPrevalence'
    $reg['dwmAccentColor'] = Get-RegValue 'HKCU:\Software\Microsoft\Windows\DWM' 'AccentColor'
    $menu = Get-RegValue 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent' 'AccentColorMenu'
    $reg['accentColorMenu'] = $menu
    $reg['accentColorMenuHex'] = Convert-AbgrToHex $menu
    $Report['registry'] = $reg

    $pos = $Report['appBarPosition']
    $state = $Report['appBarState']
    $edge = 'n/a'
    $auto = 'n/a'
    $onTop = 'n/a'
    if ($null -ne $pos) { $edge = $pos['edge'] }
    if ($null -ne $state) {
        $auto = $state['autoHide']
        $onTop = $state['alwaysOnTop']
    }
    Write-Output ('basics: OS {0}, tray {1}, DPI {2}, edge {3}, autoHide {4}, alwaysOnTop {5}, accent {6}' -f $Report['os']['text'], (Format-Rect $Report['trayWindowRect']), $Report['trayDpi'], $edge, $auto, $onTop, $reg['accentColorMenuHex'])
}

function Invoke-AutoHide($Report) {
    $tray = [VitalisSpike]::FindTray()
    if ($tray -eq [IntPtr]::Zero) { throw 'Shell_TrayWnd not found' }
    $trayPid = [VitalisSpike]::ProcessIdOf($tray)
    $Report['seconds'] = $Seconds
    $Report['trayProcessId'] = $trayPid
    $wa0 = [VitalisSpike]::WorkArea()
    $stateBefore = [VitalisSpike]::AppBarState($tray)
    $rawBefore = [uint32]$stateBefore['raw']
    $app = $null
    [VitalisSpike]::StartClock()
    try {
        [void][VitalisSpike]::AddHook(0x800B, 0x800B, $trayPid, 0)
        [void][VitalisSpike]::AddHook(0x8004, 0x8004, $trayPid, 0)
        $app = [VitalisSpike]::RegisterAppBar($false)
        $Report['appBarRegistered'] = $app.Registered
        if ($ToggleAutoHide) {
            # Always on top (flags 2) at one third of the run, auto-hide (flags 1) at two thirds. Pump runs both steps on time.
            [VitalisSpike]::QueueTaskbarState($tray, [long][math]::Round($Seconds * 1000 / 3), [uint32]2)
            [VitalisSpike]::QueueTaskbarState($tray, [long][math]::Round($Seconds * 2000 / 3), [uint32]1)
        }
        Write-Output "now trigger the taskbar hide/show (move the mouse to the edge) during the next $Seconds seconds"
        [VitalisSpike]::Pump($Seconds)
    }
    finally {
        if ($ToggleAutoHide) { [VitalisSpike]::SetTaskbarState($tray, $rawBefore) }
        [VitalisSpike]::UnregisterAppBar($app)
        [VitalisSpike]::UnhookAll()
    }
    $stateAfter = [VitalisSpike]::AppBarState($tray)
    $Report['taskbarStateBefore'] = Get-TaskbarFlags $stateBefore
    $Report['taskbarStateAfter'] = Get-TaskbarFlags $stateAfter
    $Report['taskbarStateRestored'] = (($stateBefore['autoHide'] -eq $stateAfter['autoHide']) -and ($stateBefore['alwaysOnTop'] -eq $stateAfter['alwaysOnTop']))
    $wa1 = [VitalisSpike]::WorkArea()
    $wa2 = [VitalisSpike]::WorkArea()
    $changed = -not ((Test-SameRect $wa0 $wa1) -and (Test-SameRect $wa0 $wa2))
    $stats = [VitalisSpike]::AutoHideStats()
    $log = [VitalisSpike]::EventLog
    $abn = [VitalisSpike]::AbnLog
    $Report['events'] = $stats
    $Report['loggedEntries'] = $log.Count
    $Report['firstEntries'] = [VitalisSpike]::Head($log, 20)
    $Report['lastEntries'] = [VitalisSpike]::Tail($log, 20)
    $Report['abnLog'] = [VitalisSpike]::Head($abn, $abn.Count)
    $Report['workArea'] = [ordered]@{ beforeAppBar = $wa0; afterRemove = $wa1; atEnd = $wa2; workAreaChanged = $changed }
    $Report['trayWndRectsDistinct'] = $stats['trayWndRectsDistinct']
    $Report['trayWndRectsDistinctAtLeast3'] = $stats['trayWndRectsDistinctAtLeast3']
    Write-Output ('autohide: {0} events, {1} on Shell_TrayWnd, distinct tray rectangles {2}, ABN messages {3}, work area changed {4}' -f $stats['eventsTotal'], $stats['shellTrayWndEvents'], $stats['trayWndRectsDistinct'], $stats['abnTotal'], $changed)
}

function Invoke-Fullscreen($Report) {
    $Report['seconds'] = $Seconds
    $app = $null
    [VitalisSpike]::StartClock()
    try {
        [void][VitalisSpike]::AddHook(0x0003, 0x0003, 0, 1)
        $app = [VitalisSpike]::RegisterAppBar($true)
        $Report['appBarRegistered'] = $app.Registered
        Write-Output "now switch between fullscreen cases during the next $Seconds seconds"
        [VitalisSpike]::Pump($Seconds)
    }
    finally {
        [VitalisSpike]::UnregisterAppBar($app)
        [VitalisSpike]::UnhookAll()
    }
    $log = [VitalisSpike]::EventLog
    $abn = [VitalisSpike]::AbnLog
    $stats = [VitalisSpike]::FullscreenStats()
    $Report['sources'] = $stats
    $Report['log'] = [VitalisSpike]::Head($log, $log.Count)
    $Report['abnLog'] = [VitalisSpike]::Head($abn, $abn.Count)
    Write-Output ('fullscreen: {0} foreground events, {1} ABN_FULLSCREENAPP, {2} non-default notification states' -f $stats['foregroundEvents'], $stats['abnFullscreenAppMessages'], $stats['nonDefaultNotificationStates'])
}

function Invoke-ZOrder($Report) {
    $tray = [VitalisSpike]::FindTray()
    if ($tray -eq [IntPtr]::Zero) { throw 'Shell_TrayWnd not found' }
    $trayRect = [VitalisSpike]::WindowRect($tray)
    $pos = [VitalisSpike]::AppBarPosition($tray)
    $edge = $pos['edge']
    $horizontal = $true
    if ($edge -eq 'left' -or $edge -eq 'right') { $horizontal = $false }
    if ($edge -eq 'unknown') { $horizontal = ($trayRect['width'] -ge $trayRect['height']) }
    $w = 160
    $h = 40
    if ($horizontal) {
        $x = $trayRect['left'] + 8
        $y = $trayRect['top'] + [int](($trayRect['height'] - $h) / 2)
    }
    else {
        $x = $trayRect['left'] + [int](($trayRect['width'] - $w) / 2)
        $y = $trayRect['top'] + 8
    }
    $owner = [IntPtr]::Zero
    if ($Owned) {
        $owner = $tray
        $Report['note'] = 'variant: owned (information only)'
    }
    else {
        $Report['note'] = 'variant: topmost, no owner'
    }
    $Report['seconds'] = $Seconds
    $Report['edge'] = $edge
    $Report['testWindow'] = [ordered]@{ x = $x; y = $y; width = $w; height = $h }
    [VitalisSpike]::StartClock()
    try {
        [void][VitalisSpike]::CreateTestWindow($owner, $x, $y, $w, $h)
        [void][VitalisSpike]::AddHook(0x0003, 0x0003, 0, 2)
        Write-Output "now click Start, the taskbar and the clock during the next $Seconds seconds"
        [VitalisSpike]::Pump($Seconds)
    }
    finally {
        [VitalisSpike]::UnhookAll()
        [VitalisSpike]::DestroyTestWindow()
    }
    $log = [VitalisSpike]::EventLog
    $stats = [VitalisSpike]::ZOrderStats()
    $Report['stats'] = $stats
    $Report['log'] = [VitalisSpike]::Head($log, $log.Count)
    Write-Output ('zorder: {0} samples, aboveTaskbar false before re-assert {1}, after re-assert {2}' -f $stats['samples'], $stats['aboveTaskbarFalseBeforeReassert'], $stats['aboveTaskbarFalseAfterReassert'])
}

# ---- uia section ----

$script:uiaNodes = New-Object System.Collections.ArrayList
$script:uiaLines = New-Object System.Collections.ArrayList
$script:uiaTruncated = $false
$script:uiaWalker = $null
$script:uiaCacheRequest = $null

function Get-IntSafe($Value) {
    $d = [double]$Value
    if ([double]::IsNaN($d) -or [double]::IsInfinity($d)) { return $null }
    if ($d -gt 2000000000) { return 2000000000 }
    if ($d -lt -2000000000) { return -2000000000 }
    return [int][math]::Round($d)
}

# Automation ids of pinned and running apps start with "Appid:" and name the app. Without -KeepNames such an id is written as "Appid: <redacted>".
# The matching rules do not read these ids: task buttons are matched by class name.
function Get-UiaAutomationId($Value) {
    if ((-not $KeepNames) -and ([string]$Value).StartsWith('Appid:', [System.StringComparison]::Ordinal)) { return 'Appid: <redacted>' }
    return $Value
}

# Walks the control view down to depth 6 and at most 600 elements. Each node keeps its element for the timing.
function Add-UiaNode($Element, [int]$Depth, [int]$ParentIndex) {
    if ($script:uiaNodes.Count -ge 600) {
        $script:uiaTruncated = $true
        return
    }
    $c = $Element.Current
    $rect = $c.BoundingRectangle
    $type = ([string]$c.ControlType.ProgrammaticName) -replace '^ControlType\.', ''
    $name = [VitalisSpike]::RedactText([string]$c.Name)
    $automationId = Get-UiaAutomationId $c.AutomationId
    $bx = Get-IntSafe $rect.X
    $by = Get-IntSafe $rect.Y
    $bw = Get-IntSafe $rect.Width
    $bh = Get-IntSafe $rect.Height
    $index = $script:uiaNodes.Count
    $info = [ordered]@{
        depth = $Depth
        name = $name
        className = $c.ClassName
        automationId = $automationId
        controlType = $type
        boundingRectangle = [ordered]@{ x = $bx; y = $by; width = $bw; height = $bh }
        isOffscreen = $c.IsOffscreen
    }
    [void]$script:uiaNodes.Add([pscustomobject]@{ info = $info; element = $Element; parent = $ParentIndex })
    [void]$script:uiaLines.Add(('{0}{1} | {2} | {3},{4} {5}x{6} | offscreen={7}' -f ('  ' * $Depth), $type, $name, $bx, $by, $bw, $bh, $c.IsOffscreen))
    $walker = $script:uiaWalker
    if ($Depth -ge 6) {
        if ($null -ne $walker.GetFirstChild($Element)) { $script:uiaTruncated = $true }
        return
    }
    $child = $walker.GetFirstChild($Element)
    while ($null -ne $child) {
        if ($script:uiaNodes.Count -ge 600) {
            $script:uiaTruncated = $true
            break
        }
        Add-UiaNode $child ($Depth + 1) $index
        $child = $walker.GetNextSibling($child)
    }
}

# Index in the dump of the first node whose automation id equals $Value, or -1.
function Find-UiaByAutomationId([string]$Value) {
    for ($i = 0; $i -lt $script:uiaNodes.Count; $i++) {
        if ([string]$script:uiaNodes[$i].info['automationId'] -eq $Value) { return $i }
    }
    return -1
}

# Index in the dump of the first node whose automation id is ClockButton, whose class name contains Clock or whose class name is SystemTray.OmniButton, or -1.
function Find-UiaClock {
    for ($i = 0; $i -lt $script:uiaNodes.Count; $i++) {
        $info = $script:uiaNodes[$i].info
        if ([string]$info['automationId'] -eq 'ClockButton') { return $i }
        if (([string]$info['className']).Contains('Clock')) { return $i }
        if ([string]$info['className'] -eq 'SystemTray.OmniButton') { return $i }
    }
    return -1
}

# The six fields of an element that the containers report.
function New-ElementSummary($Info) {
    return [ordered]@{
        depth = $Info['depth']
        name = $Info['name']
        className = $Info['className']
        automationId = $Info['automationId']
        controlType = $Info['controlType']
        boundingRectangle = $Info['boundingRectangle']
    }
}

# Reason for a missing element. The dump stops at 600 elements, so a miss in a cut dump may be caused by the cut.
function Get-UiaMissReason {
    if ($script:uiaTruncated) { return 'notFoundInTruncatedDump' }
    return 'notFound'
}

# Report entry of the element at dump index $Index, or a miss when $Index is -1.
function New-SingleEntry([int]$Index, [string]$Rule) {
    if ($Index -lt 0) {
        return [ordered]@{ found = $false; matchRule = $Rule; element = $null; reason = (Get-UiaMissReason) }
    }
    $node = $script:uiaNodes[$Index]
    return [ordered]@{ found = $true; matchRule = $Rule; element = (New-ElementSummary $node.info) }
}

# Task buttons are the direct children of the taskbar frame with the task button class.
# Reports their count, the left edge of the leftmost, the right edge of the rightmost and the union of their rectangles.
# A button with a null rectangle value (UI Automation gave NaN or infinity) is left out of the edges and the union.
# The element is the first task button in dump order.
function New-TaskButtonsEntry([int]$FrameIndex) {
    $rule = 'className Taskbar.TaskListButtonAutomationPeer, direct children of taskbarFrame'
    if ($FrameIndex -lt 0) {
        return [ordered]@{ found = $false; matchRule = $rule; element = $null; count = 0; reason = 'taskbarFrameNotFound' }
    }
    $buttons = New-Object System.Collections.ArrayList
    for ($i = 0; $i -lt $script:uiaNodes.Count; $i++) {
        $node = $script:uiaNodes[$i]
        if ($node.parent -ne $FrameIndex) { continue }
        if ([string]$node.info['className'] -ne 'Taskbar.TaskListButtonAutomationPeer') { continue }
        [void]$buttons.Add($i)
    }
    if ($buttons.Count -eq 0) {
        return [ordered]@{ found = $false; matchRule = $rule; element = $null; count = 0; reason = (Get-UiaMissReason) }
    }
    $left = [int]::MaxValue
    $top = [int]::MaxValue
    $right = [int]::MinValue
    $bottom = [int]::MinValue
    $measured = 0
    foreach ($i in $buttons) {
        $rc = $script:uiaNodes[$i].info['boundingRectangle']
        if ($null -eq $rc['x'] -or $null -eq $rc['y'] -or $null -eq $rc['width'] -or $null -eq $rc['height']) { continue }
        $measured++
        $x = [int]$rc['x']
        $y = [int]$rc['y']
        $ex = $x + [int]$rc['width']
        $ey = $y + [int]$rc['height']
        if ($x -lt $left) { $left = $x }
        if ($y -lt $top) { $top = $y }
        if ($ex -gt $right) { $right = $ex }
        if ($ey -gt $bottom) { $bottom = $ey }
    }
    $first = $script:uiaNodes[$buttons[0]]
    if ($measured -eq 0) {
        return [ordered]@{
            found = $true
            matchRule = $rule
            element = (New-ElementSummary $first.info)
            count = $buttons.Count
            firstLeft = $null
            lastRight = $null
            boundingRectangle = $null
        }
    }
    return [ordered]@{
        found = $true
        matchRule = $rule
        element = (New-ElementSummary $first.info)
        count = $buttons.Count
        firstLeft = $left
        lastRight = $right
        boundingRectangle = [ordered]@{ x = $left; y = $top; width = ($right - $left); height = ($bottom - $top) }
    }
}

# Runs one warm-up call, which is not timed, and then 20 timed calls of one kind. Reports the calls, the median and the maximum in milliseconds.
# findAll: taskbarFrame.FindAll(TreeScope.Children, ControlViewCondition) inside an activation of the cache request; only the FindAll is timed.
# childCount is the number of children the last FindAll returned. For getUpdatedCache it stays null.
# getUpdatedCache: Element.GetUpdatedCache(cache request). A missing element is reported with calls 0 and not timed.
function Measure-UiaTiming([string]$Kind, $Element) {
    if ($null -eq $Element) { return [ordered]@{ calls = 0; medianMs = $null; maxMs = $null; reason = 'elementNotFound' } }
    try {
        $times = New-Object System.Collections.ArrayList
        $childCount = $null
        $controlView = [System.Windows.Automation.Automation]::ControlViewCondition
        for ($k = 0; $k -lt 21; $k++) {
            if ($Kind -eq 'findAll') {
                $activation = $script:uiaCacheRequest.Activate()
                try {
                    $sw = [System.Diagnostics.Stopwatch]::StartNew()
                    $found = $Element.FindAll([System.Windows.Automation.TreeScope]::Children, $controlView)
                    $sw.Stop()
                    $childCount = $found.Count
                }
                finally {
                    $activation.Dispose()
                }
            }
            else {
                $sw = [System.Diagnostics.Stopwatch]::StartNew()
                $null = $Element.GetUpdatedCache($script:uiaCacheRequest)
                $sw.Stop()
            }
            # Call 0 is the warm-up and its time is dropped.
            if ($k -gt 0) { [void]$times.Add($sw.Elapsed.TotalMilliseconds) }
        }
        $sorted = @($times | Sort-Object)
        $median = ($sorted[9] + $sorted[10]) / 2
        $max = $sorted[$sorted.Count - 1]
        return [ordered]@{ calls = $times.Count; warmupDiscarded = 1; childCount = $childCount; medianMs = [math]::Round($median, 3); maxMs = [math]::Round($max, 3) }
    }
    catch {
        return [ordered]@{ calls = 0; medianMs = $null; maxMs = $null; error = $_.Exception.Message }
    }
}

function Invoke-Uia($Report) {
    Add-Type -AssemblyName UIAutomationClient
    Add-Type -AssemblyName UIAutomationTypes
    $tray = [VitalisSpike]::FindTray()
    if ($tray -eq [IntPtr]::Zero) { throw 'Shell_TrayWnd not found' }
    $script:uiaWalker = [System.Windows.Automation.TreeWalker]::ControlViewWalker
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($tray)
    Add-UiaNode $root 0 -1

    $cr = New-Object System.Windows.Automation.CacheRequest
    [void]$cr.Add([System.Windows.Automation.AutomationElement]::BoundingRectangleProperty)
    [void]$cr.Add([System.Windows.Automation.AutomationElement]::ClassNameProperty)
    [void]$cr.Add([System.Windows.Automation.AutomationElement]::AutomationIdProperty)
    [void]$cr.Add([System.Windows.Automation.AutomationElement]::NameProperty)
    $cr.TreeScope = [System.Windows.Automation.TreeScope]::Element
    $script:uiaCacheRequest = $cr

    $infos = New-Object System.Collections.ArrayList
    foreach ($n in $script:uiaNodes) { [void]$infos.Add($n.info) }
    $Report['truncated'] = $script:uiaTruncated
    $Report['elementCount'] = $script:uiaNodes.Count
    $Report['maxDepth'] = 6
    $Report['elements'] = $infos.ToArray()

    # Element table: dump index of each element, -1 when not found. Matching follows dump order (depth first).
    $frameIndex = Find-UiaByAutomationId 'TaskbarFrame'
    $startIndex = Find-UiaByAutomationId 'StartButton'
    $widgetsIndex = Find-UiaByAutomationId 'WidgetsButton'
    $trayIndex = Find-UiaByAutomationId 'SystemTrayIcon'
    $clockIndex = Find-UiaClock
    $containers = [ordered]@{}
    $containers['taskbarFrame'] = New-SingleEntry $frameIndex 'automationId TaskbarFrame, first in dump order'
    $containers['start'] = New-SingleEntry $startIndex 'automationId StartButton, first in dump order'
    $containers['widgets'] = New-SingleEntry $widgetsIndex 'automationId WidgetsButton, first in dump order'
    $containers['taskButtons'] = New-TaskButtonsEntry $frameIndex
    $containers['trayStart'] = New-SingleEntry $trayIndex 'automationId SystemTrayIcon, first in dump order; its left edge is the tray start'
    $containers['clock'] = New-SingleEntry $clockIndex 'automationId ClockButton, or className containing Clock or equal to SystemTray.OmniButton, first in dump order'
    $Report['containers'] = $containers

    # Timings run on the live elements of the table. A missing element is reported with calls 0 and no timing.
    $frameElement = $null
    if ($frameIndex -ge 0) { $frameElement = $script:uiaNodes[$frameIndex].element }
    $startElement = $null
    if ($startIndex -ge 0) { $startElement = $script:uiaNodes[$startIndex].element }
    $trayElement = $null
    if ($trayIndex -ge 0) { $trayElement = $script:uiaNodes[$trayIndex].element }
    $timings = [ordered]@{}
    $timings['findAllTaskbarFrameChildrenCached'] = Measure-UiaTiming 'findAll' $frameElement
    $timings['getUpdatedCacheTrayStart'] = Measure-UiaTiming 'getUpdatedCache' $trayElement
    $timings['getUpdatedCacheStart'] = Measure-UiaTiming 'getUpdatedCache' $startElement
    $Report['timings'] = $timings

    $childClasses = @([VitalisSpike]::ChildClasses($tray))
    $Report['win32Children'] = [ordered]@{ count = $childClasses.Count; classes = $childClasses }

    foreach ($line in $script:uiaLines) { Write-Output $line }
    $taskButtons = $containers['taskButtons']
    $lastRight = 'n/a'
    if ($taskButtons['found']) { $lastRight = $taskButtons['lastRight'] }
    $trayLeft = 'n/a'
    if ($containers['trayStart']['found']) { $trayLeft = $containers['trayStart']['element']['boundingRectangle']['x'] }
    Write-Output ('uia: {0} elements (truncated {1}), taskbarFrame found {2}, {3} task buttons, last task button right edge {4}, trayStart left edge {5}, Win32 children of Shell_TrayWnd: {6}' -f $script:uiaNodes.Count, $script:uiaTruncated, $containers['taskbarFrame']['found'], $taskButtons['count'], $lastRight, $trayLeft, $childClasses.Count)
}

# ---- entry point ----

try {
    Initialize-Native
}
catch {
    Write-Output ('FAIL cannot compile the native helper: {0}' -f $_.Exception.Message)
    exit 1
}

# Redaction switch read by the C# helper when it logs window titles.
[VitalisSpike]::KeepNames = [bool]$KeepNames

# Per-monitor DPI awareness, set before any window, UI Automation or native call, so that coordinates are physical pixels and not virtualized.
$script:dpiAware = [VitalisSpike]::EnableDpiAwareness()

try {
    $report = New-Header $Section
}
catch {
    Write-Output ('FAIL cannot read the OS header: {0}' -f $_.Exception.Message)
    exit 1
}

try {
    switch ($Section) {
        'basics' { Invoke-Basics $report }
        'autohide' { Invoke-AutoHide $report }
        'uia' { Invoke-Uia $report }
        'fullscreen' { Invoke-Fullscreen $report }
        'zorder' { Invoke-ZOrder $report }
    }
}
catch {
    $report['error'] = $_.Exception.Message
    Write-Output ('section {0} error: {1}' -f $Section, $_.Exception.Message)
}

$json = $report | ConvertTo-Json -Depth 8
if ([string]::IsNullOrEmpty($Out)) {
    Write-Output $json
}
else {
    try {
        $full = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
        $dir = Split-Path -Parent $full
        if (-not (Test-Path -LiteralPath $dir)) {
            New-Item -ItemType Directory -Path $dir -Force | Out-Null
        }
        $utf8 = New-Object System.Text.UTF8Encoding($false)
        [System.IO.File]::WriteAllText($full, $json, $utf8)
        Write-Output ('wrote {0}' -f $full)
    }
    catch {
        Write-Output ('FAIL cannot write the JSON: {0}' -f $_.Exception.Message)
        exit 1
    }
}
exit 0
