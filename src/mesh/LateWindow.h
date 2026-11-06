#pragma once

#include "MeshTypes.h"
#include "Throttle.h"

/// How long a packet may stay in the late-rebroadcast window after its first late deadline.
/// The clamp itself is getTxDelayMsecWeightedWorst(): ~12 s LongFast, ~42 s LongSlow.
/// This grace is the extra allowance after that deadline. It is deliberately far above the
/// contention window and far below the multi-hour hold this bounds.
inline constexpr uint32_t MAX_LATE_GRACE_MS = 5U * 60U * 1000U;

/// True when a packet has been sitting in the late window beyond its deadline plus the grace.
/// tx_after == 0 means "not late", so normal packets and store-and-forward replays are untouched.
static inline bool lateWindowExpired(const meshtastic_MeshPacket *p, uint32_t now)
{
    return p->tx_after && Throttle::deadlinePassedAt(now, p->tx_after) && (uint32_t)(now - p->tx_after) > MAX_LATE_GRACE_MS;
}
