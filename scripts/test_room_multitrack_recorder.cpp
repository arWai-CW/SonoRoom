// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomMultitrackRecorder.h"

#include <atomic>
#include <cassert>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{

struct CaptureStem {
    int numChannels = 0;
    std::vector<std::vector<float>> channels;
    std::atomic<bool> closed{false};

    explicit CaptureStem(int chans) : numChannels(chans), channels(static_cast<std::size_t>(chans)) {}

    roomrecorder::StemConfig makeConfig(std::size_t ringCapacity = 4096)
    {
        roomrecorder::StemConfig cfg;
        cfg.numChannels = numChannels;
        cfg.ringCapacitySamples = ringCapacity;
        cfg.writeCallback = [this](const float* const* data, int nCh, int nSamples) {
            const int copyCh = std::min(nCh, numChannels);
            for (int c = 0; c < copyCh; ++c) {
                auto& dst = channels[static_cast<std::size_t>(c)];
                dst.insert(dst.end(), data[c], data[c] + nSamples);
            }
            return true;
        };
        cfg.closeCallback = [this]() { closed.store(true, std::memory_order_release); };
        return cfg;
    }

    std::size_t sampleCount() const { return channels.empty() ? 0 : channels[0].size(); }
};

void fillRamp(std::vector<std::vector<float>>& buf, int startSample, int numSamples, float scale, float offset)
{
    for (std::size_t c = 0; c < buf.size(); ++c) {
        buf[c].resize(static_cast<std::size_t>(numSamples));
        for (int i = 0; i < numSamples; ++i)
            buf[c][static_cast<std::size_t>(i)] =
                offset + scale * static_cast<float>(startSample + i) + static_cast<float>(c) * 0.1f;
    }
}

std::vector<const float*> ptrs(const std::vector<std::vector<float>>& buf)
{
    std::vector<const float*> p;
    p.reserve(buf.size());
    for (const auto& ch : buf)
        p.push_back(ch.data());
    return p;
}

bool approxEq(float a, float b)
{
    return std::fabs(a - b) < 1e-6f;
}

void testInitialStemsVaryingBlockSizes()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), self(1), peer1(2), peer2(1), aux1(2), aux2(2);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.registerBusStem(roomrecorder::BusStem::Self, self.makeConfig()));
    assert(engine.registerBusStem(roomrecorder::BusStem::SharedAux1, aux1.makeConfig()));
    assert(engine.registerBusStem(roomrecorder::BusStem::SharedAux2, aux2.makeConfig()));
    assert(engine.registerPeerStem(101, peer1.makeConfig()));
    assert(engine.registerPeerStem(102, peer2.makeConfig()));
    assert(engine.beginSession(1));
    assert(engine.getActiveStemCount() == 6);

    const std::vector<int> blockSizes{64, 128, 256, 512, 128, 64};
    int pos = 0;
    std::vector<std::vector<float>> bMaster(2), bSelf(1), bPeer1(2), bPeer2(1), bAux1(2), bAux2(2);

    for (int n : blockSizes) {
        fillRamp(bMaster, pos, n, 0.001f, 0.0f);
        fillRamp(bSelf, pos, n, 0.001f, 1.0f);
        fillRamp(bPeer1, pos, n, 0.001f, 2.0f);
        fillRamp(bPeer2, pos, n, 0.001f, 3.0f);
        fillRamp(bAux1, pos, n, 0.001f, 4.0f);
        fillRamp(bAux2, pos, n, 0.001f, 5.0f);

        assert(engine.beginBlock());
        auto pm = ptrs(bMaster);
        auto ps = ptrs(bSelf);
        auto p1 = ptrs(bPeer1);
        auto p2 = ptrs(bPeer2);
        auto pa1 = ptrs(bAux1);
        auto pa2 = ptrs(bAux2);
        assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, n));
        assert(engine.writeBus(roomrecorder::BusStem::Self, ps.data(), 1, n));
        assert(engine.writePeer(101, p1.data(), 2, n));
        assert(engine.writePeer(102, p2.data(), 1, n));
        assert(engine.writeBus(roomrecorder::BusStem::SharedAux1, pa1.data(), 2, n));
        assert(engine.writeBus(roomrecorder::BusStem::SharedAux2, pa2.data(), 2, n));
        engine.commitBlock(n);
        pos += n;
    }

    assert(engine.getElapsedSamples() == pos);
    engine.endSession();

    const std::size_t expected = static_cast<std::size_t>(pos);
    assert(master.sampleCount() == expected && master.closed.load());
    assert(self.sampleCount() == expected && self.closed.load());
    assert(peer1.sampleCount() == expected && peer1.closed.load());
    assert(peer2.sampleCount() == expected && peer2.closed.load());
    assert(aux1.sampleCount() == expected && aux1.closed.load());
    assert(aux2.sampleCount() == expected && aux2.closed.load());
    assert(engine.getTotalDroppedSamples() == 0);

    for (std::size_t i = 0; i < expected; ++i) {
        const float fi = static_cast<float>(i);
        assert(approxEq(master.channels[0][i], 0.0f + 0.001f * fi));
        assert(approxEq(master.channels[1][i], 0.1f + 0.001f * fi));
        assert(approxEq(self.channels[0][i], 1.0f + 0.001f * fi));
        assert(approxEq(peer1.channels[0][i], 2.0f + 0.001f * fi));
        assert(approxEq(peer1.channels[1][i], 2.1f + 0.001f * fi));
        assert(approxEq(peer2.channels[0][i], 3.0f + 0.001f * fi));
        assert(approxEq(aux1.channels[0][i], 4.0f + 0.001f * fi));
        assert(approxEq(aux2.channels[1][i], 5.1f + 0.001f * fi));
    }
}

void testSkippedPeerBlockPadsSilence()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), peer(2);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.registerPeerStem(201, peer.makeConfig()));
    assert(engine.beginSession(1));

    std::vector<std::vector<float>> buf(2);
    // Block 0: 128 samples written to both.
    fillRamp(buf, 0, 128, 0.0f, 0.5f);
    auto p = ptrs(buf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, p.data(), 2, 128));
    assert(engine.writePeer(201, p.data(), 2, 128));
    engine.commitBlock(128);

    // Block 1: 256 samples, peer skipped (simulates try-lock failure).
    fillRamp(buf, 128, 256, 0.0f, 0.75f);
    p = ptrs(buf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, p.data(), 2, 256));
    engine.commitBlock(256);

    // Block 2: 128 samples written to both again.
    fillRamp(buf, 384, 128, 0.0f, -0.25f);
    p = ptrs(buf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, p.data(), 2, 128));
    assert(engine.writePeer(201, p.data(), 2, 128));
    engine.commitBlock(128);

    engine.endSession();

    assert(master.sampleCount() == 512);
    assert(peer.sampleCount() == 512);
    for (int i = 0; i < 128; ++i)
        assert(approxEq(peer.channels[0][static_cast<std::size_t>(i)], 0.5f));
    for (int i = 128; i < 384; ++i) {
        assert(approxEq(peer.channels[0][static_cast<std::size_t>(i)], 0.0f));
        assert(approxEq(peer.channels[1][static_cast<std::size_t>(i)], 0.0f));
    }
    for (int i = 384; i < 512; ++i)
        assert(approxEq(peer.channels[0][static_cast<std::size_t>(i)], -0.25f));
}

void testMidSessionPeerJoinAlignsLeadingSilence()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), latePeer(1);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.beginSession(1));

    std::vector<std::vector<float>> mBuf(2), pBuf(1);

    // First 2 blocks (128 + 256 = 384 samples) before latePeer joins.
    fillRamp(mBuf, 0, 128, 0.0f, 0.2f);
    auto pm = ptrs(mBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 128));
    engine.commitBlock(128);

    fillRamp(mBuf, 128, 256, 0.0f, 0.2f);
    pm = ptrs(mBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 256));
    engine.commitBlock(256);

    // Register latePeer mid-session at sample 384.
    assert(engine.registerPeerStem(301, latePeer.makeConfig()));
    assert(engine.hasPeerStem(301));

    // Next 2 blocks (128 + 64 = 192 samples) with latePeer active.
    fillRamp(mBuf, 384, 128, 0.0f, 0.2f);
    fillRamp(pBuf, 384, 128, 0.001f, 0.1f);
    pm = ptrs(mBuf);
    auto pp = ptrs(pBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 128));
    assert(engine.writePeer(301, pp.data(), 1, 128));
    engine.commitBlock(128);

    fillRamp(mBuf, 512, 64, 0.0f, 0.2f);
    fillRamp(pBuf, 512, 64, 0.001f, 0.1f);
    pm = ptrs(mBuf);
    pp = ptrs(pBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 64));
    assert(engine.writePeer(301, pp.data(), 1, 64));
    engine.commitBlock(64);

    engine.endSession();

    assert(master.sampleCount() == 576);
    assert(latePeer.sampleCount() == 576);
    assert(latePeer.closed.load());

    // Exact 384 leading zeros.
    for (std::size_t i = 0; i < 384; ++i)
        assert(approxEq(latePeer.channels[0][i], 0.0f));
    // Exact audio aligned at sample 384.
    for (std::size_t i = 384; i < 576; ++i)
        assert(approxEq(latePeer.channels[0][i], 0.1f + 0.001f * static_cast<float>(i)));
}

void testMidSessionPeerLeaveDrainsCleanly()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), leavingPeer(2);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.registerPeerStem(401, leavingPeer.makeConfig()));
    assert(engine.beginSession(1));

    std::vector<std::vector<float>> mBuf(2), pBuf(2);
    fillRamp(mBuf, 0, 256, 0.0f, 0.3f);
    fillRamp(pBuf, 0, 256, 0.0f, 0.9f);
    auto pm = ptrs(mBuf);
    auto pp = ptrs(pBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 256));
    assert(engine.writePeer(401, pp.data(), 2, 256));
    engine.commitBlock(256);

    assert(engine.unregisterPeerStem(401));
    assert(!engine.hasPeerStem(401));

    // Audio thread continues writing master (and attempts to write peer 401, which must be ignored).
    fillRamp(mBuf, 256, 256, 0.0f, 0.4f);
    pm = ptrs(mBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 256));
    assert(!engine.writePeer(401, pp.data(), 2, 256));
    engine.commitBlock(256);

    engine.endSession();

    assert(master.sampleCount() == 512);
    assert(leavingPeer.sampleCount() == 256);
    assert(leavingPeer.closed.load());
    for (std::size_t i = 0; i < 256; ++i)
        assert(approxEq(leavingPeer.channels[0][i], 0.9f));
}

void testRingBufferOverflowTracksDroppedSamples()
{
    roomrecorder::StemRingBuffer ring;
    ring.prepare(2, 100);

    std::vector<std::vector<float>> input(2);
    fillRamp(input, 0, 120, 0.01f, 0.0f);
    auto p = ptrs(input);

    const int pushed = ring.pushPlanar(p.data(), 2, 120);
    assert(pushed == 100);
    assert(ring.getDroppedSamples() == 20);

    // Push silence when completely full -> all 16 samples dropped.
    const int pushedSilence = ring.pushSilence(16);
    assert(pushedSilence == 0);
    assert(ring.getDroppedSamples() == 36);

    std::vector<std::vector<float>> out(2, std::vector<float>(100, -1.0f));
    float* outPtrs[2]{out[0].data(), out[1].data()};
    const int popped = ring.popPlanar(outPtrs, 2, 100);
    assert(popped == 100);
    assert(ring.availableToRead() == 0);

    for (int i = 0; i < 100; ++i) {
        assert(approxEq(out[0][static_cast<std::size_t>(i)], 0.01f * static_cast<float>(i)));
        assert(approxEq(out[1][static_cast<std::size_t>(i)], 0.01f * static_cast<float>(i) + 0.1f));
    }

    // Wraparound test after popping.
    fillRamp(input, 100, 60, 0.01f, 0.0f);
    p = ptrs(input);
    assert(ring.pushPlanar(p.data(), 2, 60) == 60);
    assert(ring.popPlanar(outPtrs, 2, 60) == 60);
    for (int i = 0; i < 60; ++i)
        assert(approxEq(out[0][static_cast<std::size_t>(i)], 0.01f * static_cast<float>(100 + i)));
}

void testFilenameSanitizeAndDeduplicate()
{
    assert(roomrecorder::sanitizeStemName("Alice/Bob:1*?\"<>|\\") == "Alice_Bob_1");
    assert(roomrecorder::sanitizeStemName("  ..Track Name..  ") == "Track Name");
    assert(roomrecorder::sanitizeStemName("///...") == "Track");
    assert(roomrecorder::sanitizeStemName("", "Peer") == "Peer");
    assert(roomrecorder::sanitizeStemName("A\x01\x02"
                                          "B\x7F") == "AB");

    std::unordered_set<std::string> used;
    assert(roomrecorder::deduplicateStemName("Alice", used) == "Alice");
    assert(roomrecorder::deduplicateStemName("Alice", used) == "Alice_2");
    assert(roomrecorder::deduplicateStemName("alice", used) == "alice_3");
    assert(roomrecorder::deduplicateStemName("Bob", used) == "Bob");
    assert(roomrecorder::deduplicateStemName("Alice_2", used) == "Alice_2_2");
}

void testUnregisterBeforeBeginSessionFreesSlot()
{
    roomrecorder::MultitrackRecorderEngine engine;
    std::vector<std::unique_ptr<CaptureStem>> stems;
    stems.reserve(roomrecorder::kMaxPeerStems + 1);

    // Fill all peer stem slots before beginSession().
    for (int i = 0; i < roomrecorder::kMaxPeerStems; ++i) {
        stems.push_back(std::make_unique<CaptureStem>(1));
        assert(engine.registerPeerStem(static_cast<uint64_t>(1000 + i), stems.back()->makeConfig()));
    }
    assert(engine.getActiveStemCount() == roomrecorder::kMaxPeerStems);

    // Unregister one peer before beginSession() -> must immediately transition to Inactive and invoke closeCallback.
    assert(engine.unregisterPeerStem(1000));
    assert(stems[0]->closed.load(std::memory_order_acquire));
    assert(!engine.hasPeerStem(1000));
    assert(engine.getActiveStemCount() == roomrecorder::kMaxPeerStems - 1);

    // Slot must be immediately reusable before any session starts.
    stems.push_back(std::make_unique<CaptureStem>(1));
    assert(engine.registerPeerStem(2000, stems.back()->makeConfig()));
    assert(engine.hasPeerStem(2000));
    assert(engine.getActiveStemCount() == roomrecorder::kMaxPeerStems);

    // Unregister all peers before beginSession() -> beginSession() sees no registered stems.
    for (int i = 1; i < roomrecorder::kMaxPeerStems; ++i)
        assert(engine.unregisterPeerStem(static_cast<uint64_t>(1000 + i)));
    assert(engine.unregisterPeerStem(2000));
    assert(engine.getActiveStemCount() == 0);
    assert(!engine.beginSession(1));
}

void testEngineDetectsPartialWriteOverflow()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), peer(1);

    // Very small ring capacity (64 samples) with large drain interval to deterministically trigger overflow.
    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig(64)));
    assert(engine.registerPeerStem(501, peer.makeConfig(64)));
    assert(engine.beginSession(500));

    std::vector<std::vector<float>> mBuf(2), pBuf(1);
    fillRamp(mBuf, 0, 128, 0.01f, 0.0f);
    fillRamp(pBuf, 0, 128, 0.01f, 1.0f);
    auto pm = ptrs(mBuf);
    auto pp = ptrs(pBuf);

    assert(engine.beginBlock());
    const bool masterOk = engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 128);
    const bool peerOk = engine.writePeer(501, pp.data(), 1, 128);
    engine.commitBlock(128);

    // One or both writes may partially overflow (if drain thread hasn't popped yet).
    if (!masterOk || !peerOk) {
        assert(engine.getOverflowEvents() > 0);
        assert(engine.getTotalDroppedSamples() > 0);
    }

    // Force guaranteed overflow by pushing far more than capacity in one block.
    fillRamp(mBuf, 128, 1024, 0.01f, 0.0f);
    fillRamp(pBuf, 128, 1024, 0.01f, 1.0f);
    pm = ptrs(mBuf);
    pp = ptrs(pBuf);
    assert(engine.beginBlock());
    assert(!engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 1024));
    assert(!engine.writePeer(501, pp.data(), 1, 1024));
    engine.commitBlock(1024);

    assert(engine.getOverflowEvents() >= 2);
    assert(engine.getTotalDroppedSamples() >= static_cast<uint64_t>(2 * (1024 - 64)));

    engine.endSession();
    assert(engine.getTotalDroppedSamples() >= static_cast<uint64_t>(2 * (1024 - 64)));
    assert(engine.getOverflowEvents() >= 2);
}

void testBlockGuardRaiiAndEarlyExit()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), peer(1);

    // Inactive engine: guard must report inactive and must not advance elapsed or block endSession().
    {
        roomrecorder::MultitrackRecorderEngine::BlockGuard inactiveGuard(engine, 128);
        assert(!inactiveGuard.isActive());
        assert(!static_cast<bool>(inactiveGuard));
        inactiveGuard.commit(); // idempotent no-op
    }
    assert(engine.getElapsedSamples() == 0);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.registerPeerStem(601, peer.makeConfig()));
    assert(engine.beginSession(1));

    std::vector<std::vector<float>> mBuf(2), pBuf(1);
    fillRamp(mBuf, 0, 128, 0.0f, 0.25f);
    fillRamp(pBuf, 0, 128, 0.0f, 0.5f);
    auto pm = ptrs(mBuf);
    auto pp = ptrs(pBuf);

    // Normal scope exit commits exactly once.
    {
        roomrecorder::MultitrackRecorderEngine::BlockGuard guard(engine, 128);
        assert(guard.isActive());
        assert(static_cast<bool>(guard));
        assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 128));
        assert(engine.writePeer(601, pp.data(), 1, 128));
    }
    assert(engine.getElapsedSamples() == 128);

    // Early return commits automatically and pads unwritten peer with silence.
    auto runEarlyReturn = [&]() {
        roomrecorder::MultitrackRecorderEngine::BlockGuard guard(engine, 256);
        assert(guard);
        fillRamp(mBuf, 128, 256, 0.0f, 0.75f);
        auto pmLocal = ptrs(mBuf);
        assert(engine.writeBus(roomrecorder::BusStem::Master, pmLocal.data(), 2, 256));
        return; // skips peer write; destructor must still commitBlock(256)
    };
    runEarlyReturn();
    assert(engine.getElapsedSamples() == 384);

    // Explicit idempotent commit() + setNumSamples().
    {
        roomrecorder::MultitrackRecorderEngine::BlockGuard guard(engine, 512);
        assert(guard.isActive());
        guard.setNumSamples(64);
        fillRamp(mBuf, 384, 64, 0.0f, -0.5f);
        fillRamp(pBuf, 384, 64, 0.0f, -0.25f);
        auto pmLocal = ptrs(mBuf);
        auto ppLocal = ptrs(pBuf);
        assert(engine.writeBus(roomrecorder::BusStem::Master, pmLocal.data(), 2, 64));
        assert(engine.writePeer(601, ppLocal.data(), 1, 64));
        guard.commit();
        assert(!guard.isActive());
        guard.commit(); // second call must be a no-op
    }
    assert(engine.getElapsedSamples() == 448);

    // Must not spin or hang because every beginBlock() was paired with commitBlock().
    engine.endSession();
    assert(master.sampleCount() == 448 && master.closed.load());
    assert(peer.sampleCount() == 448 && peer.closed.load());

    for (std::size_t i = 0; i < 128; ++i)
        assert(approxEq(peer.channels[0][i], 0.5f));
    for (std::size_t i = 128; i < 384; ++i)
        assert(approxEq(peer.channels[0][i], 0.0f));
    for (std::size_t i = 384; i < 448; ++i)
        assert(approxEq(peer.channels[0][i], -0.25f));
}

void testPushSilenceWraparoundAndPartialOverflow()
{
    roomrecorder::StemRingBuffer ring;
    ring.prepare(2, 64);

    // Fill 50 non-zero samples and pop 40 so writePos_ = 50, readPos_ = 40 (54 free, 14 until wrap).
    std::vector<std::vector<float>> input(2);
    fillRamp(input, 0, 50, 0.01f, 1.0f);
    auto p = ptrs(input);
    assert(ring.pushPlanar(p.data(), 2, 50) == 50);

    std::vector<std::vector<float>> out(2, std::vector<float>(64, -1.0f));
    float* outPtrs[2]{out[0].data(), out[1].data()};
    assert(ring.popPlanar(outPtrs, 2, 40) == 40);

    // Push 30 samples of silence across the wraparound boundary (14 tail + 16 head).
    assert(ring.pushSilence(30) == 30);
    assert(ring.getDroppedSamples() == 0);
    assert(ring.availableToRead() == 40);

    // Push 40 more samples of silence when only 24 free -> partial write of 24, 16 dropped.
    assert(ring.pushSilence(40) == 24);
    assert(ring.getDroppedSamples() == 16);
    assert(ring.availableToRead() == 64);

    // Pop all 64 samples: first 10 are non-zero tail from initial push, next 54 are exact zeros.
    assert(ring.popPlanar(outPtrs, 2, 64) == 64);
    for (int i = 0; i < 10; ++i) {
        assert(approxEq(out[0][static_cast<std::size_t>(i)], 1.0f + 0.01f * static_cast<float>(40 + i)));
        assert(approxEq(out[1][static_cast<std::size_t>(i)], 1.1f + 0.01f * static_cast<float>(40 + i)));
    }
    for (int i = 10; i < 64; ++i) {
        assert(approxEq(out[0][static_cast<std::size_t>(i)], 0.0f));
        assert(approxEq(out[1][static_cast<std::size_t>(i)], 0.0f));
    }
}

void testMidSessionPendingPeerUnregisterAndSlotReset()
{
    roomrecorder::MultitrackRecorderEngine engine;
    CaptureStem master(2), pendingPeer(1), reusedPeer(1);

    assert(engine.registerBusStem(roomrecorder::BusStem::Master, master.makeConfig()));
    assert(engine.beginSession(1));

    // Advance one block of 128 samples.
    std::vector<std::vector<float>> mBuf(2);
    fillRamp(mBuf, 0, 128, 0.0f, 0.25f);
    auto pm = ptrs(mBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 128));
    engine.commitBlock(128);

    // Register a peer mid-session (PendingActivation) and immediately unregister before next beginBlock().
    assert(engine.registerPeerStem(701, pendingPeer.makeConfig()));
    assert(engine.hasPeerStem(701));
    assert(engine.unregisterPeerStem(701));
    assert(!engine.hasPeerStem(701));

    // Wait for drain thread to close and reset the slot, then verify slot reuse with a new peer.
    for (int attempt = 0; attempt < 200 && !pendingPeer.closed.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    assert(pendingPeer.closed.load(std::memory_order_acquire));
    assert(pendingPeer.sampleCount() == 128);
    for (std::size_t i = 0; i < 128; ++i)
        assert(approxEq(pendingPeer.channels[0][i], 0.0f));

    assert(engine.registerPeerStem(702, reusedPeer.makeConfig()));
    std::vector<std::vector<float>> pBuf(1);
    fillRamp(mBuf, 128, 64, 0.0f, 0.5f);
    fillRamp(pBuf, 128, 64, 0.0f, 0.75f);
    pm = ptrs(mBuf);
    auto pp = ptrs(pBuf);
    assert(engine.beginBlock());
    assert(engine.writeBus(roomrecorder::BusStem::Master, pm.data(), 2, 64));
    assert(engine.writePeer(702, pp.data(), 1, 64));
    engine.commitBlock(64);

    engine.endSession();
    assert(master.sampleCount() == 192 && master.closed.load());
    assert(reusedPeer.sampleCount() == 192 && reusedPeer.closed.load());
    for (std::size_t i = 0; i < 128; ++i)
        assert(approxEq(reusedPeer.channels[0][i], 0.0f));
    for (std::size_t i = 128; i < 192; ++i)
        assert(approxEq(reusedPeer.channels[0][i], 0.75f));
}

} // namespace

int main()
{
    testInitialStemsVaryingBlockSizes();
    testSkippedPeerBlockPadsSilence();
    testMidSessionPeerJoinAlignsLeadingSilence();
    testMidSessionPeerLeaveDrainsCleanly();
    testRingBufferOverflowTracksDroppedSamples();
    testFilenameSanitizeAndDeduplicate();
    testUnregisterBeforeBeginSessionFreesSlot();
    testEngineDetectsPartialWriteOverflow();
    testBlockGuardRaiiAndEarlyExit();
    testPushSilenceWraparoundAndPartialOverflow();
    testMidSessionPendingPeerUnregisterAndSlotReset();
    std::cout << "test_room_multitrack_recorder passed\n";
    return 0;
}
