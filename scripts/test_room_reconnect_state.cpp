// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: unit tests for RoomReconnectState helpers.
#include "../Source/RoomReconnectState.h"

#include <cstdio>
#include <memory>
#include <string>

static int gFailures = 0;

static void check(bool condition, const char* label)
{
    if (!condition)
    {
        std::fprintf(stderr, "FAIL: %s\n", label);
        ++gFailures;
    }
}

static void testFreshPeerIdAllocation()
{
    using namespace RoomReconnectState;

    int32_t nextId = 1;
    auto noActive = [](int32_t) { return false; };
    check(allocateFreshPeerId(nextId, 0, noActive) == 1, "first allocation starts at 1");
    check(nextId == 2, "next id advances to 2");
    check(allocateFreshPeerId(nextId, 0, noActive) == 2, "monotonic allocation");
    check(nextId == 3, "next id advances to 3");

    // Avoid the id already used by this peer.
    nextId = 5;
    check(allocateFreshPeerId(nextId, 5, noActive) == 6, "skips avoidId");
    check(nextId == 7, "advances past avoided id");

    // Skip active peers.
    nextId = 10;
    auto active = [](int32_t id) { return id == 10 || id == 11 || id == 13; };
    check(allocateFreshPeerId(nextId, 0, active) == 12, "skips active ids");
    check(nextId == 13, "next candidate is immediately after returned id");

    // Wrapping at 19999 -> 1.
    nextId = kMaxPeerId;
    check(allocateFreshPeerId(nextId, 0, noActive) == 19999, "allocates max id");
    check(nextId == 1, "wraps next id to 1");
    check(allocateFreshPeerId(nextId, 1, noActive) == 2, "skips avoided id after wrap");

    nextId = kMaxPeerId - 1;
    auto activeMax = [](int32_t id) { return id == 19999; };
    check(allocateFreshPeerId(nextId, 0, activeMax) == 19998, "allocates before active max");
    check(nextId == 19999, "advances to active candidate");
    check(allocateFreshPeerId(nextId, 0, activeMax) == 1, "wraps past active id 19999 to 1");

    // Out-of-range nextPeerId is normalized.
    nextId = 0;
    check(allocateFreshPeerId(nextId, 0, noActive) == 1, "normalizes zero next id");
    nextId = 30000;
    check(allocateFreshPeerId(nextId, 0, noActive) == 1, "normalizes out of range next id");

    // Never returns the avoided id even if it is the only candidate in a tiny scan.
    nextId = 19999;
    check(allocateFreshPeerId(nextId, 19999, noActive) == 1, "avoids id at wrap boundary");

    // Exhaustion returns invalid id.
    int32_t exhausted = 1;
    auto allActive = [](int32_t) { return true; };
    check(allocateFreshPeerId(exhausted, 0, allActive) == kInvalidPeerId, "returns invalid id when all active");
}

static void testRoomRebuildPreserver()
{
    using namespace RoomReconnectState;

    using Ptr = std::shared_ptr<int>;
    RoomRebuildPreserver<Ptr> preserver;
    check(preserver.empty(), "preserver starts empty");
    check(preserver.activeRoom().empty(), "preserver starts with empty room");

    preserver.begin("roomA");
    check(preserver.activeRoom() == "roomA", "begin records room");

    PeerRebuildSnapshot<Ptr> snap;
    snap.receiveInsert = std::make_shared<int>(42);
    snap.recvAllow = false;
    snap.soloed = true;
    snap.sharedReverbTapMode = 2;
    snap.autosizeBufferMode = 3;
    snap.fixedBufferTimeMs = 25.0f;
    preserver.save("alice", snap);
    preserver.save("", PeerRebuildSnapshot<Ptr> {});
    check(!preserver.empty(), "save stores entry");

    // Wrong room rejects.
    check(!preserver.take("roomB", "alice").has_value(), "take rejects wrong room");
    check(!preserver.empty(), "failed take keeps entry");

    // Unknown user rejects.
    check(!preserver.take("roomA", "bob").has_value(), "take rejects unknown user");

    // Matching take consumes once.
    auto taken = preserver.take("roomA", "alice");
    check(taken.has_value(), "take returns snapshot for matching room");
    check(taken && taken->receiveInsert && *taken->receiveInsert == 42, "snapshot preserves insert");
    check(taken && !taken->recvAllow && taken->soloed, "snapshot preserves allow/solo");
    check(taken && taken->sharedReverbTapMode == 2, "snapshot preserves shared reverb tap mode");
    check(taken && taken->autosizeBufferMode == 3, "snapshot preserves autosize mode");
    check(taken && taken->fixedBufferTimeMs == 25.0f, "snapshot preserves buffer time");
    check(!preserver.take("roomA", "alice").has_value(), "second take returns nullopt");
    check(preserver.empty(), "preserver empty after consuming saved entry");

    // Empty username is ignored.
    preserver.save("", PeerRebuildSnapshot<Ptr> {});
    check(preserver.empty(), "empty username is not stored");

    // Save into a new room clears prior entries; clearIfDifferentRoom on mismatch.
    preserver.begin("roomA");
    preserver.save("alice", PeerRebuildSnapshot<Ptr> {});
    preserver.begin("roomB");
    check(preserver.empty(), "begin clears old entries");
    check(!preserver.take("roomA", "alice").has_value(), "old room entries removed by begin");
    preserver.save("carol", PeerRebuildSnapshot<Ptr> {});
    preserver.clearIfDifferentRoom("roomB");
    check(!preserver.empty(), "clearIfDifferentRoom keeps entries for same room");
    preserver.clearIfDifferentRoom("roomC");
    check(preserver.empty(), "clearIfDifferentRoom clears entries for different room");
    check(preserver.activeRoom().empty(), "clearIfDifferentRoom clears room name");

    // Cancel / clear.
    preserver.begin("roomA");
    preserver.save("alice", PeerRebuildSnapshot<Ptr> {});
    preserver.clear();
    check(preserver.empty(), "clear removes entries");
    check(preserver.activeRoom().empty(), "clear removes room name");
    check(!preserver.take("roomA", "alice").has_value(), "take after clear returns nullopt");

    // Extraction returns entries so they can be destroyed outside the core lock.
    preserver.begin("roomA");
    preserver.save("dave", PeerRebuildSnapshot<Ptr> {});
    auto extracted = preserver.extractAll();
    check(extracted.size() == 1 && extracted.count("dave") == 1, "extractAll returns entries");
    check(preserver.empty(), "extractAll clears entries");
    check(preserver.activeRoom().empty(), "extractAll clears room name");
    preserver.begin("roomB");
    preserver.save("erin", PeerRebuildSnapshot<Ptr> {});
    auto kept = preserver.clearIfDifferentRoomAndExtract("roomB");
    check(kept.empty(), "clearIfDifferentRoomAndExtract keeps same-room entries");
    check(!preserver.empty(), "same-room entries remain after extract check");
    auto discarded = preserver.clearIfDifferentRoomAndExtract("roomC");
    check(discarded.size() == 1 && discarded.count("erin") == 1, "clearIfDifferentRoomAndExtract returns discarded entries");
    check(preserver.empty(), "clearIfDifferentRoomAndExtract clears on room change");
}

static void testBufferTimeAfterRebuild()
{
    using namespace RoomReconnectState;

    check(bufferTimeAfterRebuild(8.0f, true, 25.0f) == 25.0f, "fixed mode uses fixed buffer when larger");
    check(bufferTimeAfterRebuild(8.0f, true, 5.0f) == 8.0f, "fixed mode respects minimum buffer");
    check(bufferTimeAfterRebuild(8.0f, true, 8.0f) == 8.0f, "fixed mode equal to minimum");

    // All auto modes reset to the minimum baseline.
    check(bufferTimeAfterRebuild(8.0f, false, 180.0f) == 8.0f, "auto mode resets elevated buffer to minimum");
    check(bufferTimeAfterRebuild(12.0f, false, 12.0f) == 12.0f, "auto mode returns minimum baseline");
    check(bufferTimeAfterRebuild(0.0f, false, 50.0f) == 0.0f, "auto mode returns zero minimum when configured");
}

static void testRoomRebuildRetryState()
{
    using namespace RoomReconnectState;

    RoomRebuildRetryState st;
    check(!st.active, "retry state starts inactive");
    check(st.generation == 0, "retry state generation starts at 0");

    const auto gen1 = st.begin();
    check(gen1 == 1, "begin increments generation");
    check(st.active, "begin activates state");
    check(st.isCurrent(gen1), "begin generation is current");
    check(!st.isCurrent(gen1 + 1), "other generation is not current");
    check(st.canRetryAccessDenied(gen1), "first access denied retry allowed");
    check(st.consumeAccessDeniedRetryDelayMs() == 400, "first retry delay is 400 ms");
    check(st.nicknameRetryCount == 1, "retry count increments");
    check(st.canRetryAccessDenied(gen1), "second access denied retry allowed");
    check(st.consumeAccessDeniedRetryDelayMs() == 800, "second retry delay is 800 ms");
    check(st.nicknameRetryCount == 2, "retry count reaches 2");
    check(!st.canRetryAccessDenied(gen1), "retry cap blocks third retry");

    st.complete();
    check(!st.active, "complete deactivates state");
    check(st.nicknameRetryCount == 0, "complete resets retry count");
    check(st.generation == 1, "complete keeps generation");
    check(!st.isCurrent(gen1), "completed generation is not current");
    check(!st.canRetryAccessDenied(gen1), "cannot retry after complete");

    const auto gen2 = st.begin();
    check(gen2 == 2, "second begin increments generation again");
    check(st.isCurrent(gen2) && !st.isCurrent(gen1), "old generation invalid after begin");
    check(st.nicknameRetryCount == 0, "begin resets retry count");
    check(st.consumeAccessDeniedRetryDelayMs() == 400, "retry delay starts at 400 ms after new begin");

    st.cancel();
    check(!st.active, "cancel deactivates state");
    check(st.nicknameRetryCount == 0, "cancel resets retry count");
    check(st.generation == 3, "cancel increments generation");
    check(!st.isCurrent(gen2), "cancelled generation is invalid");
    check(st.generation != gen2, "generation invalidation on cancel");
    check(!st.canRetryAccessDenied(gen1), "cancelled state cannot retry");
}

int main()
{
    testFreshPeerIdAllocation();
    testRoomRebuildPreserver();
    testBufferTimeAfterRebuild();
    testRoomRebuildRetryState();

    if (gFailures > 0)
    {
        std::fprintf(stderr, "%d check(s) failed\n", gFailures);
        return 1;
    }
    std::printf("RoomReconnectState tests passed\n");
    return 0;
}
