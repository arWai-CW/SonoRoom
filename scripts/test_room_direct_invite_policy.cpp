// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomDirectInvitePolicy.h"

#include <iostream>

namespace
{

bool require(bool condition, const char* label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        return false;
    }
    return true;
}

} // namespace

int main()
{
    using namespace RoomDirectInvitePolicy;
    bool ok = true;

    // 1. Dummy source packet dispatch gate must reject blocked addresses.
    ok &= require(shouldDispatchDummySourcePacket(false), "unblocked packet dispatches to dummy source");
    ok &= require(!shouldDispatchDummySourcePacket(true), "blocked packet is dropped before dummy source");

    // 2. Peer limit helper enforces strict upper bound.
    ok &= require(canAddRemotePeer(0, 32), "0 < 32 can add peer");
    ok &= require(canAddRemotePeer(31, 32), "31 < 32 can add peer");
    ok &= require(!canAddRemotePeer(32, 32), "32 == 32 refuses peer");
    ok &= require(!canAddRemotePeer(64, 32), "64 > 32 refuses peer");
    ok &= require(!canAddRemotePeer(0, 0), "0 == 0 refuses peer");

    // 3. Default disconnected state rejects unknown blind invites (secure by default).
    {
        DummyInviteRequest req;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::RejectBlindInviteDisabled,
                      "default request rejects unknown blind invite");
        ok &= require(!isAccepted(evaluateDummySourceInvite(req)), "default decision is not accepted");
    }

    // 4. Blocked address is always rejected, even if blind invites are enabled or peer is known.
    {
        DummyInviteRequest req;
        req.addressBlocked = true;
        req.allowDirectBlindInvites = true;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::RejectBlocked,
                      "blocked unknown peer rejected even with direct invites enabled");

        req.knownPeer = true;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::RejectBlocked,
                      "blocked known peer rejected");
    }

    // 5. Active Direct Connect (known endpoint) succeeds even when passive blind invites are disabled.
    {
        DummyInviteRequest req;
        req.knownPeer = true;
        req.connectedOrRetryingServer = false;
        req.allowDirectBlindInvites = false;
        req.currentPeerCount = 32; // already counted in mRemotePeers
        req.maxPeers = 32;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::AcceptKnownPeer,
                      "known active direct-connect peer accepted when blind invites disabled");
        ok &= require(isAccepted(evaluateDummySourceInvite(req)), "known peer decision is accepted");
    }

    // 6. Connected/retrying room server accepts known group peers and rejects unknown peers even if blind invites on.
    {
        DummyInviteRequest unknownGroup;
        unknownGroup.connectedOrRetryingServer = true;
        unknownGroup.allowDirectBlindInvites = true;
        ok &= require(evaluateDummySourceInvite(unknownGroup) == DummyInviteDecision::RejectUnknownGroupPeer,
                      "connected server rejects unknown peer even if direct invites enabled");

        DummyInviteRequest knownGroup = unknownGroup;
        knownGroup.knownPeer = true;
        ok &= require(evaluateDummySourceInvite(knownGroup) == DummyInviteDecision::AcceptKnownPeer,
                      "connected server accepts known group peer");
    }

    // 7. Explicit opt-in allows unblocked unknown direct invites when below MAX_PEERS.
    {
        DummyInviteRequest req;
        req.allowDirectBlindInvites = true;
        req.currentPeerCount = 0;
        req.maxPeers = 32;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::CreateDirectPeer,
                      "opt-in direct invite creates peer below limit");
        ok &= require(isAccepted(evaluateDummySourceInvite(req)), "CreateDirectPeer is accepted");

        req.currentPeerCount = 31;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::CreateDirectPeer,
                      "opt-in direct invite creates final allowed peer");
    }

    // 8. Reaching MAX_PEERS blocks additional blind invites even when opt-in is enabled.
    {
        DummyInviteRequest req;
        req.allowDirectBlindInvites = true;
        req.currentPeerCount = 32;
        req.maxPeers = 32;
        ok &= require(evaluateDummySourceInvite(req) == DummyInviteDecision::RejectPeerLimitReached,
                      "opt-in direct invite rejected when peer limit reached");
        ok &= require(!isAccepted(evaluateDummySourceInvite(req)), "limit-reached decision is not accepted");
    }

    if (!ok)
        return 1;
    std::cout << "PASS: test_room_direct_invite_policy\n";
    return 0;
}
