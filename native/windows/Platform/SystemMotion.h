#pragma once
// The system's motion setting (ADR 0023): whether Windows animates what is inside windows. The panel fades only while it
// does.

namespace vitalis {

// SPI_GETCLIENTAREAANIMATION, read at each call, so a change applies without a restart. False when the read fails, so
// there is no transition then.
bool ClientAreaAnimationEnabled();

}  // namespace vitalis
