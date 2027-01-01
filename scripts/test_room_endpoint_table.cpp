// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomEndpointTable.h"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace
{

struct MockEndpoint {
    std::atomic<int64_t> lastSeenMs{0};
    std::atomic<int32_t> activePins{0};
    int64_t relayId = 0;
    roomnet::EndpointKey addrKey{};
    bool hasAddrKey = false;
    uint32_t tag = 0;
};

roomnet::EndpointKey makeIpv4Key(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
{
    roomnet::EndpointKey k{};
    k.family = 1;
    k.port = port;
    k.addr[0] = a;
    k.addr[1] = b;
    k.addr[2] = c;
    k.addr[3] = d;
    return k;
}

roomnet::EndpointKey makeIpv6Key(uint16_t hostId, uint16_t port)
{
    roomnet::EndpointKey k{};
    k.family = 2;
    k.port = port;
    k.addr[0] = 0xfe;
    k.addr[1] = 0x80;
    k.addr[14] = static_cast<uint8_t>((hostId >> 8) & 0xff);
    k.addr[15] = static_cast<uint8_t>(hostId & 0xff);
    return k;
}

std::shared_ptr<MockEndpoint> makeAddrEndpoint(const roomnet::EndpointKey& key, uint32_t tag = 0)
{
    auto ep = std::make_shared<MockEndpoint>();
    ep->addrKey = key;
    ep->hasAddrKey = true;
    ep->tag = tag;
    return ep;
}

std::shared_ptr<MockEndpoint> makeRelayEndpoint(int64_t relayId, uint32_t tag = 0)
{
    auto ep = std::make_shared<MockEndpoint>();
    ep->relayId = relayId;
    ep->tag = tag;
    return ep;
}

void testInvalidUdpFloodDoesNotGrowTable()
{
    roomnet::EndpointTableConfig cfg;
    cfg.maxUnassociatedEndpoints = 64;
    cfg.idleTimeoutMs = 60000;
    cfg.cleanupIntervalMs = 15000;
    roomnet::BoundedEndpointTable<MockEndpoint> table(cfg);

    // Simulate 10,000 invalid or blocked UDP packets from distinct (IP, port) pairs:
    // read-only lookup misses and packet is dropped before insertion.
    for (uint32_t i = 0; i < 10000; ++i) {
        const auto key = makeIpv4Key(198, 51, static_cast<uint8_t>((i >> 8) & 0xff), static_cast<uint8_t>(i & 0xff),
                                     static_cast<uint16_t>(10000 + (i % 50000)));
        auto found = table.findByAddr(key, 1000 + static_cast<int64_t>(i));
        assert(found == nullptr);
    }

    assert(table.size() == 0);
    assert(table.addrIndexSize() == 0);
    assert(table.relayIndexSize() == 0);
}

void testUnassociatedCapacityAndIdleEviction()
{
    roomnet::EndpointTableConfig cfg;
    cfg.maxUnassociatedEndpoints = 16;
    cfg.idleTimeoutMs = 60000;
    cfg.cleanupIntervalMs = 15000;
    roomnet::BoundedEndpointTable<MockEndpoint> table(cfg);

    const auto noProtected = [](const MockEndpoint*) { return false; };

    // Fill up to capacity with fresh unassociated endpoints at t = 1000ms.
    for (uint16_t i = 0; i < 16; ++i) {
        const auto key = makeIpv4Key(203, 0, 113, static_cast<uint8_t>(i + 1), static_cast<uint16_t>(20000 + i));
        assert(table.canInsert(false, 1000, noProtected));
        assert(table.insert(makeAddrEndpoint(key, i), 1000));
    }
    assert(table.size() == 16);
    assert(table.addrIndexSize() == 16);

    // Table is full with fresh entries: new unassociated endpoint must be rejected.
    assert(!table.canInsert(false, 30000, noProtected));
    assert(table.size() == 16);

    // Refresh half of the endpoints (0..7) at t = 50000ms.
    for (uint16_t i = 0; i < 8; ++i) {
        const auto key = makeIpv4Key(203, 0, 113, static_cast<uint8_t>(i + 1), static_cast<uint16_t>(20000 + i));
        auto ep = table.findByAddr(key, 50000);
        assert(ep != nullptr);
        assert(ep->lastSeenMs.load() == 50000);
    }

    // At t = 62000ms, entries 8..15 have been idle for 61000ms >= 60000ms and must be evicted,
    // while entries 0..7 were seen 12000ms ago and must remain.
    assert(table.canInsert(false, 62000, noProtected));
    assert(table.size() == 8);
    assert(table.addrIndexSize() == 8);

    for (uint16_t i = 0; i < 8; ++i) {
        const auto key = makeIpv4Key(203, 0, 113, static_cast<uint8_t>(i + 1), static_cast<uint16_t>(20000 + i));
        assert(table.findByAddr(key, 62000) != nullptr);
    }
    for (uint16_t i = 8; i < 16; ++i) {
        const auto key = makeIpv4Key(203, 0, 113, static_cast<uint8_t>(i + 1), static_cast<uint16_t>(20000 + i));
        assert(table.findByAddr(key, 62000) == nullptr);
    }

    // New insertion now succeeds.
    const auto freshKey = makeIpv6Key(42, 44444);
    assert(table.insert(makeAddrEndpoint(freshKey, 999), 62000));
    assert(table.size() == 9);
    assert(table.addrIndexSize() == 9);
    assert(table.findByAddr(freshKey, 62000) != nullptr);
}

void testProtectedEndpointsNeverEvictedAndAuthoritativeAllowed()
{
    roomnet::EndpointTableConfig cfg;
    cfg.maxUnassociatedEndpoints = 4;
    cfg.idleTimeoutMs = 60000;
    cfg.cleanupIntervalMs = 15000;
    roomnet::BoundedEndpointTable<MockEndpoint> table(cfg);

    std::unordered_set<const MockEndpoint*> activePeers;
    const auto isProtected = [&](const MockEndpoint* ep) {
        return activePeers.count(ep) > 0 || ep->activePins.load(std::memory_order_acquire) > 0;
    };

    // Add 2 active RemotePeer endpoints (1 IPv4, 1 relay) and 1 timer-pinned endpoint.
    auto peer1 = makeAddrEndpoint(makeIpv4Key(10, 0, 0, 1, 11000), 1);
    auto peer2 = makeRelayEndpoint(777, 2);
    auto pinned = makeAddrEndpoint(makeIpv4Key(10, 0, 0, 2, 11001), 3);
    pinned->activePins.store(1, std::memory_order_release);

    activePeers.insert(peer1.get());
    activePeers.insert(peer2.get());
    assert(table.insert(peer1, 1000));
    assert(table.insert(peer2, 1000));
    assert(table.insert(pinned, 1000));

    // Protected endpoints do not consume unassociated capacity: all 4 unassociated slots remain available.
    for (uint16_t i = 0; i < 4; ++i) {
        assert(table.canInsert(false, 1000, isProtected));
        assert(table.insert(makeAddrEndpoint(makeIpv4Key(192, 0, 2, static_cast<uint8_t>(i + 1), 30000 + i), 100 + i),
                            1000));
    }
    assert(table.size() == 7);
    assert(table.countUnassociated(isProtected) == 4);

    // Unassociated slot is now full at t = 5000ms.
    assert(!table.canInsert(false, 5000, isProtected));

    // Authoritative insertion (e.g. server-brokered peer join) must still succeed even while unassociated table is
    // full.
    auto peer3 = makeAddrEndpoint(makeIpv4Key(10, 0, 0, 3, 11002), 4);
    assert(table.canInsert(true, 5000, isProtected));
    activePeers.insert(peer3.get());
    assert(table.insert(peer3, 5000));
    assert(table.size() == 8);

    // Advance far past idleTimeoutMs: only the 4 unassociated entries are evicted;
    // activePeers and timer-pinned entries remain intact and indexed.
    const size_t evicted = table.evictIdle(500000, isProtected);
    assert(evicted == 4);
    assert(table.size() == 4);
    assert(table.findByAddr(peer1->addrKey, 500000) == peer1);
    assert(table.findByRelayId(777, 500000) == peer2);
    assert(table.findByAddr(pinned->addrKey, 500000) == pinned);
    assert(table.findByAddr(peer3->addrKey, 500000) == peer3);

    // Unpin the timer endpoint and verify it is evicted once idle.
    pinned->activePins.store(0, std::memory_order_release);
    assert(table.evictIdle(600000, isProtected) == 1);
    assert(table.size() == 3);
    assert(table.findByAddr(pinned->addrKey, 600000) == nullptr);
}

void testSharedPtrLifetimeAcrossEvictionAndClockGuard()
{
    roomnet::EndpointTableConfig cfg;
    cfg.maxUnassociatedEndpoints = 2;
    cfg.idleTimeoutMs = 10000;
    cfg.cleanupIntervalMs = 5000;
    roomnet::BoundedEndpointTable<MockEndpoint> table(cfg);

    const auto noProtected = [](const MockEndpoint*) { return false; };
    const auto key = makeIpv4Key(192, 0, 2, 99, 12345);
    auto ep = makeAddrEndpoint(key, 42);
    assert(table.insert(ep, 20000));

    // Clock moving backwards (nowMs < lastSeenMs) must not underflow or prematurely evict.
    assert(table.evictIdle(1000, noProtected) == 0);
    assert(table.size() == 1);

    // Hold shared_ptr across eviction (simulating in-flight packet processing on RecvThread).
    auto held = table.findByAddr(key, 20000);
    assert(held != nullptr);
    assert(table.evictIdle(35000, noProtected) == 1);
    assert(table.size() == 0);
    assert(table.addrIndexSize() == 0);

    // Held shared_ptr remains valid and safe to read after table eviction.
    assert(held->tag == 42);
    assert(held->addrKey == key);
}

void testConcurrentLookupAndEviction()
{
    roomnet::EndpointTableConfig cfg;
    cfg.maxUnassociatedEndpoints = 32;
    cfg.idleTimeoutMs = 50;
    cfg.cleanupIntervalMs = 10;
    roomnet::BoundedEndpointTable<MockEndpoint> table(cfg);

    std::mutex mtx;
    std::atomic<bool> done{false};
    const auto noProtected = [](const MockEndpoint*) { return false; };

    std::thread writer([&] {
        for (int64_t step = 1; step <= 2000; ++step) {
            const auto key =
                makeIpv4Key(198, 51, 100, static_cast<uint8_t>(step % 64), static_cast<uint16_t>(40000 + (step % 64)));
            std::lock_guard<std::mutex> lock(mtx);
            if (!table.findByAddr(key, step)) {
                if (table.canInsert(false, step, noProtected))
                    table.insert(makeAddrEndpoint(key, static_cast<uint32_t>(step)), step);
            }
            assert(table.size() <= cfg.maxUnassociatedEndpoints);
        }
        done.store(true, std::memory_order_release);
    });

    std::thread reader([&] {
        uint64_t hits = 0;
        int64_t tick = 1;
        while (!done.load(std::memory_order_acquire)) {
            const auto key =
                makeIpv4Key(198, 51, 100, static_cast<uint8_t>(tick % 64), static_cast<uint16_t>(40000 + (tick % 64)));
            std::shared_ptr<MockEndpoint> ep;
            {
                std::lock_guard<std::mutex> lock(mtx);
                ep = table.findByAddr(key, tick);
            }
            if (ep) {
                (void)ep->lastSeenMs.load(std::memory_order_relaxed);
                ++hits;
            }
            ++tick;
        }
        (void)hits;
    });

    writer.join();
    reader.join();
}

} // namespace

int main()
{
    testInvalidUdpFloodDoesNotGrowTable();
    testUnassociatedCapacityAndIdleEviction();
    testProtectedEndpointsNeverEvictedAndAuthoritativeAllowed();
    testSharedPtrLifetimeAcrossEvictionAndClockGuard();
    testConcurrentLookupAndEviction();
    std::cout << "test_room_endpoint_table: all tests passed\n";
    return 0;
}
