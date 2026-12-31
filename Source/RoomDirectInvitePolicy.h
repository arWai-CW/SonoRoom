// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cstddef>

namespace RoomDirectInvitePolicy
{

enum class DummyInviteDecision {
    AcceptKnownPeer,
    CreateDirectPeer,
    RejectBlocked,
    RejectBlindInviteDisabled,
    RejectUnknownGroupPeer,
    RejectPeerLimitReached,
};

struct DummyInviteRequest {
    bool addressBlocked = false;
    bool knownPeer = false;
    bool connectedOrRetryingServer = false;
    bool allowDirectBlindInvites = false;
    std::size_t currentPeerCount = 0;
    std::size_t maxPeers = 32;
};

[[nodiscard]] constexpr bool shouldDispatchDummySourcePacket(bool addressBlocked) noexcept
{
    return !addressBlocked;
}

[[nodiscard]] constexpr bool canAddRemotePeer(std::size_t currentPeerCount, std::size_t maxPeers) noexcept
{
    return currentPeerCount < maxPeers;
}

[[nodiscard]] constexpr DummyInviteDecision evaluateDummySourceInvite(const DummyInviteRequest& req) noexcept
{
    if (req.addressBlocked)
        return DummyInviteDecision::RejectBlocked;

    if (req.knownPeer)
        return DummyInviteDecision::AcceptKnownPeer;

    if (req.connectedOrRetryingServer)
        return DummyInviteDecision::RejectUnknownGroupPeer;

    if (!req.allowDirectBlindInvites)
        return DummyInviteDecision::RejectBlindInviteDisabled;

    if (!canAddRemotePeer(req.currentPeerCount, req.maxPeers))
        return DummyInviteDecision::RejectPeerLimitReached;

    return DummyInviteDecision::CreateDirectPeer;
}

[[nodiscard]] constexpr bool isAccepted(DummyInviteDecision decision) noexcept
{
    return decision == DummyInviteDecision::AcceptKnownPeer || decision == DummyInviteDecision::CreateDirectPeer;
}

} // namespace RoomDirectInvitePolicy
