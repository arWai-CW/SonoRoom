// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cstdint>

namespace roomaoosinkdispatch
{

// Per-peer sink source descriptor caps: accommodates dummy handshake source (ID 0),
// the active remote peer source ID, and transient detached nodes with pending /uninvite
// during reconnect or direct<->relay endpoint switches while keeping memory & RT scan bounded.
inline constexpr int32_t kPeerSinkMaxSources = 4;
inline constexpr int32_t kSharedWetSinkMaxSources = 4;

// Returns true iff an incoming AOO_TYPE_SINK packet from packetEndpoint targeting packetSinkId
// is allowed to be dispatched to a peer bound to peerEndpoint with sink ID peerSinkId.
// Compact data messages (packetSinkId == idNone) are allowed only for matching endpoints and
// are matched by active salt inside aoo::sink. Wildcard fan-out (idWildcard) is always rejected.
inline bool shouldDeliverSinkMessage(const void* peerEndpoint, const void* packetEndpoint, int32_t peerSinkId,
                                     int32_t packetSinkId, int32_t idNone, int32_t idWildcard) noexcept
{
    if (peerEndpoint == nullptr || peerEndpoint != packetEndpoint)
        return false;
    if (packetSinkId == idNone)
        return true;
    if (packetSinkId == idWildcard)
        return false;
    return packetSinkId == peerSinkId;
}

} // namespace roomaoosinkdispatch
