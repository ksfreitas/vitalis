#include "Win32Efficiency.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace vitalis {
namespace {

// EcoQoS for a process is execution-speed throttling plus timer-resolution ignoring.
constexpr DWORD kEcoQoSMask = static_cast<DWORD>(PROCESS_POWER_THROTTLING_EXECUTION_SPEED) |
                              static_cast<DWORD>(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION);

}  // namespace

// These APIs exist from Windows 8 (the calls) and Windows 10 1709 (the throttling
// classes). The target is Windows 10 22H2, so no GetProcAddress guard is needed.
// On an older build the call returns FALSE, which the policy treats as unsupported.

ProcessEfficiencyReading Win32Efficiency::currentProcessState()
{
    ProcessEfficiencyReading reading;
    const HANDLE process = GetCurrentProcess();

    PROCESS_POWER_THROTTLING_STATE throttling{};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (GetProcessInformation(process, ProcessPowerThrottling, &throttling, sizeof throttling) == FALSE) {
        return reading;
    }

    const DWORD priority = GetPriorityClass(process);
    if (priority == 0) {
        return reading;
    }

    reading.readable = true;
    reading.idlePriority = priority == IDLE_PRIORITY_CLASS;
    reading.throttleControlled = (throttling.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
    reading.throttleOn = (throttling.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
    return reading;
}

bool Win32Efficiency::setProcessEcoQoS(bool enabled)
{
    // Control bits set with state bits set means "EcoQoS on"; control bits set
    // with state bits clear means "explicitly off". Clearing the control bits
    // would hand the choice back to the system, which is not what the policy wants.
    PROCESS_POWER_THROTTLING_STATE throttling{};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = kEcoQoSMask;
    throttling.StateMask = enabled ? kEcoQoSMask : DWORD{0};
    return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof throttling) !=
           FALSE;
}

bool Win32Efficiency::setBelowNormalPriority()
{
    // BELOW_NORMAL only. IDLE_PRIORITY_CLASS would freeze the readings under load.
    return SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS) != FALSE;
}

bool Win32Efficiency::setThreadEcoQoS(EfficiencyThreadId thread, bool exempt)
{
    // Thread ids need their own handle, since the caller may not be that thread.
    const HANDLE handle = OpenThread(THREAD_SET_INFORMATION, FALSE, static_cast<DWORD>(thread));
    if (handle == nullptr) {
        return false;
    }

    // Exempt: ControlMask set and StateMask clear means "normal quality".
    // Not exempt: clear ControlMask so the thread follows the process again.
    THREAD_POWER_THROTTLING_STATE throttling{};
    throttling.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = exempt ? THREAD_POWER_THROTTLING_EXECUTION_SPEED : 0;
    throttling.StateMask = 0;
    const BOOL ok = SetThreadInformation(handle, ThreadPowerThrottling, &throttling, sizeof throttling);
    CloseHandle(handle);
    return ok != FALSE;
}

bool Win32Efficiency::IsThrottled() const
{
    PROCESS_POWER_THROTTLING_STATE throttling{};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    if (GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof throttling) ==
        FALSE) {
        return false;
    }
    return (throttling.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0 &&
           (throttling.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0;
}

}  // namespace vitalis
