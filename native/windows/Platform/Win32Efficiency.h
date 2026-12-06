#pragma once
// Real OS calls behind IEfficiency. The Win32 headers stay in Win32Efficiency.cpp.
#include "IEfficiency.h"

namespace vitalis {

class Win32Efficiency final : public IEfficiency {
public:
    ProcessEfficiencyReading currentProcessState() override;
    bool setProcessEcoQoS(bool enabled) override;
    bool setBelowNormalPriority() override;
    bool setThreadEcoQoS(EfficiencyThreadId thread, bool exempt) override;

    // True when this process has EcoQoS execution-speed throttling explicitly
    // on (ControlMask and StateMask both set). Read-only; used to verify SC-005.
    bool IsThrottled() const;
};

}  // namespace vitalis
