// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomPeerRoster.h"

#include <atomic>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace
{

struct FakePeer
{
    uint64_t magic = 0x504545524c495645ULL; // "PEERLIVE"
    int id = 0;
    std::atomic<uint64_t> reads { 0 };

    explicit FakePeer(int peerId) : id(peerId) {}

    ~FakePeer() { magic = 0xdeadbeefdeadbeefULL; }
};

void testBasicOperations()
{
    roomaudio::PeerRoster<FakePeer> roster;
    assert(roster.activeCount() == 0u);

    auto p1 = std::make_unique<FakePeer>(1);
    auto p2 = std::make_unique<FakePeer>(2);
    roster.publish({ p1.get(), p2.get() });
    assert(roster.activeCount() == 2u);

    std::vector<int> seen;
    const bool entered = roster.withPeers([&](const std::vector<FakePeer*>& peers) {
        for (auto* peer : peers)
            seen.push_back(peer->id);
    });
    assert(entered);
    assert(seen.size() == 2u && seen[0] == 1 && seen[1] == 2);

    roster.clear();
    assert(roster.activeCount() == 0u);
    seen.clear();
    assert(roster.withPeers([&](const std::vector<FakePeer*>& peers) {
        assert(peers.empty());
    }));
}

void testConcurrentPublishDeleteStress()
{
    roomaudio::PeerRoster<FakePeer> roster;
    std::atomic<bool> audioStarted { false };
    std::atomic<bool> stop { false };
    std::atomic<uint64_t> enteredCount { 0 };
    std::atomic<uint64_t> skippedCount { 0 };
    std::atomic<uint64_t> visitedPeers { 0 };

    std::thread audioThread([&] {
        audioStarted.store(true, std::memory_order_release);
        while (!stop.load(std::memory_order_acquire)) {
            const bool ok = roster.withPeers([&](const std::vector<FakePeer*>& peers) {
                for (auto* peer : peers) {
                    assert(peer != nullptr);
                    assert(peer->magic == 0x504545524c495645ULL);
                    peer->reads.fetch_add(1u, std::memory_order_relaxed);
                    visitedPeers.fetch_add(1u, std::memory_order_relaxed);
                }
            });
            if (ok)
                enteredCount.fetch_add(1u, std::memory_order_relaxed);
            else
                skippedCount.fetch_add(1u, std::memory_order_relaxed);
        }
    });

    while (!audioStarted.load(std::memory_order_acquire))
        std::this_thread::yield();

    std::vector<std::unique_ptr<FakePeer>> livePeers;
    constexpr int kIterations = 2000;
    for (int iter = 0; iter < kIterations; ++iter) {
        std::vector<std::unique_ptr<FakePeer>> removed;

        if (livePeers.size() >= 8u || (iter % 3 == 0 && !livePeers.empty())) {
            removed.push_back(std::move(livePeers.front()));
            livePeers.erase(livePeers.begin());
        }
        if (livePeers.size() < 8u) {
            livePeers.push_back(std::make_unique<FakePeer>(iter));
        }

        std::vector<FakePeer*> ptrs;
        ptrs.reserve(livePeers.size());
        for (const auto& peer : livePeers)
            ptrs.push_back(peer.get());

        // Publish BEFORE destroying removed peers — guarantees no UAF or TSan race.
        roster.publish(ptrs);
        removed.clear();

        if (iter % 25 == 0) {
            roster.withControlSwap([&] {
                if (!livePeers.empty())
                    livePeers.back()->id = iter;
            });
        }
        if (iter % 64 == 0)
            std::this_thread::yield();
    }

    while (visitedPeers.load(std::memory_order_relaxed) == 0u)
        std::this_thread::yield();

    roster.clear();
    livePeers.clear();
    stop.store(true, std::memory_order_release);
    audioThread.join();

    assert(enteredCount.load() > 0u);
    assert(visitedPeers.load() > 0u);
    std::cout << "  stress: entered=" << enteredCount.load() << " skipped=" << skippedCount.load()
              << " visited=" << visitedPeers.load() << "\n";
}

void testRealisticNonSkippedRate()
{
    roomaudio::PeerRoster<FakePeer> roster;
    std::vector<std::unique_ptr<FakePeer>> initial;
    std::vector<FakePeer*> initialPtrs;
    for (int i = 0; i < 4; ++i) {
        initial.push_back(std::make_unique<FakePeer>(i));
        initialPtrs.push_back(initial.back().get());
    }
    roster.publish(initialPtrs);

    std::atomic<bool> stop { false };
    std::atomic<uint64_t> entered { 0 };
    std::atomic<uint64_t> skipped { 0 };

    std::thread audioThread([&] {
        while (!stop.load(std::memory_order_acquire)) {
            const bool ok = roster.withPeers([&](const std::vector<FakePeer*>& peers) {
                for (auto* peer : peers) {
                    assert(peer->magic == 0x504545524c495645ULL);
                    peer->reads.fetch_add(1u, std::memory_order_relaxed);
                }
            });
            if (ok)
                entered.fetch_add(1u, std::memory_order_relaxed);
            else
                skipped.fetch_add(1u, std::memory_order_relaxed);
            // Simulate realistic sub-millisecond cadence between audio callbacks
            // (still >5x faster than a 48 kHz / 128-sample block of 2.67 ms).
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
    });

    // Simulate periodic control-plane peer roster updates (once per 5 ms for 200 ms).
    for (int i = 0; i < 40; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        auto added = std::make_unique<FakePeer>(100 + i);
        auto retiring = std::move(initial.front());
        initial.erase(initial.begin());
        initial.push_back(std::move(added));

        std::vector<FakePeer*> ptrs;
        ptrs.reserve(initial.size());
        for (const auto& peer : initial)
            ptrs.push_back(peer.get());
        roster.publish(ptrs);
        retiring.reset();
    }

    stop.store(true, std::memory_order_release);
    audioThread.join();
    roster.clear();

    const uint64_t total = entered.load() + skipped.load();
    assert(total > 0u);
    const double ratio = static_cast<double>(entered.load()) / static_cast<double>(total);
    std::cout << "  rate: entered=" << entered.load() << "/" << total << " (" << (ratio * 100.0) << "%)\n";
    assert(ratio >= 0.95);
}

} // namespace

int main()
{
    testBasicOperations();
    testConcurrentPublishDeleteStress();
    testRealisticNonSkippedRate();
    std::cout << "test_room_peer_roster: PASS\n";
    return 0;
}
