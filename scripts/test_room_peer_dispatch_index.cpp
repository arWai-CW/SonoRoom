// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomPeerDispatchIndex.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <atomic>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace
{

constexpr int32_t kAooIdNone = INT32_MIN;
constexpr int32_t kAooIdWildcard = -1;
constexpr int32_t kSharedWetSinkOffset = 1000000000;
constexpr int32_t kSharedWetSourceId = 2000000000;
constexpr int32_t kDummySourceId = 999999;

enum PacketType : int32_t {
    kTypeSink = 1,
    kTypeSource = 2,
};

struct FakeEndpoint {
    int id = 0;
};

struct FakePeer {
    uint64_t magic = 0x504545524c495645ULL;
    FakeEndpoint* endpoint = nullptr;
    int32_t ourId = kAooIdNone;
    int32_t acceptedSalt = 0;
    const FakeEndpoint* acceptedEndpoint = nullptr;

    bool hasSink = true;
    bool hasSource = true;
    bool hasSharedWetSink = true;
    bool recvAllow = true;
    bool recvActive = false;
    bool resetSafetyMuted = false;
    bool safetyMutingUpdated = false;
    bool sinkNeedsSend = false;

    bool inSharedReverbRoom = false;
    bool isSharedReverbHost = false;
    bool canSendSharedReverb = false;

    uint64_t dataPacketsReceived = 0;
    uint64_t sinkMessagesHandled = 0;
    uint64_t sourceMessagesHandled = 0;
    uint64_t sharedWetSinkHandled = 0;
    uint64_t compactProbes = 0;

    FakePeer(FakeEndpoint* ep, int32_t id, int32_t salt)
        : endpoint(ep), ourId(id), acceptedSalt(salt), acceptedEndpoint(ep)
    {
    }

    ~FakePeer() { magic = 0xdeadbeefdeadbeefULL; }

    bool handleCompactSink(const FakeEndpoint* ep, int32_t salt)
    {
        ++compactProbes;
        if (!hasSink)
            return false;
        if (ep == acceptedEndpoint && salt == acceptedSalt) {
            ++sinkMessagesHandled;
            return true;
        }
        return false;
    }

    bool handleNamedSink(bool acceptData)
    {
        if (!hasSink)
            return false;
        ++sinkMessagesHandled;
        return acceptData;
    }

    void handleSource()
    {
        if (hasSource)
            ++sourceMessagesHandled;
    }

    void handleSharedWetSink()
    {
        if (hasSharedWetSink)
            ++sharedWetSinkHandled;
    }
};

struct DispatchEnv {
    std::vector<std::unique_ptr<FakePeer>> peers;
    std::vector<FakePeer*> peerPtrs;
    roomnet::PeerDispatchIndex<FakePeer, FakeEndpoint> index;

    bool sharedReverbHosting = false;
    bool hasSharedReverbSource = true;
    uint64_t sharedReverbSourceHandled = 0;
    uint64_t dummySourceHandled = 0;

    bool shouldNotifySend = false;
    bool shouldNotifyEvent = false;
    uint64_t totalProbes = 0;

    FakePeer* addPeer(FakeEndpoint* ep, int32_t id, int32_t salt)
    {
        auto p = std::make_unique<FakePeer>(ep, id, salt);
        FakePeer* raw = p.get();
        peers.push_back(std::move(p));
        peerPtrs.push_back(raw);
        index.add(raw, raw->ourId, raw->endpoint);
        return raw;
    }

    void removePeerAt(size_t idx)
    {
        FakePeer* raw = peerPtrs[idx];
        index.remove(raw, raw->ourId, raw->endpoint);
        peerPtrs.erase(peerPtrs.begin() + static_cast<ptrdiff_t>(idx));
        peers.erase(peers.begin() + static_cast<ptrdiff_t>(idx));
    }

    void removePeerByEndpointAndId(FakeEndpoint* ep, int32_t id)
    {
        for (size_t i = 0; i < peerPtrs.size(); ++i) {
            if (peerPtrs[i]->endpoint == ep && peerPtrs[i]->ourId == id) {
                removePeerAt(i);
                return;
            }
        }
    }

    void reconnectPeer(size_t idx, int32_t newId)
    {
        FakePeer* raw = peerPtrs[idx];
        const int32_t oldId = raw->ourId;
        raw->ourId = newId;
        index.updateId(raw, oldId, newId);
    }

    void switchEndpoint(size_t idx, FakeEndpoint* newEp, bool updateAccepted = true)
    {
        FakePeer* raw = peerPtrs[idx];
        FakeEndpoint* oldEp = raw->endpoint;
        raw->endpoint = newEp;
        if (updateAccepted)
            raw->acceptedEndpoint = newEp;
        index.updateEndpoint(raw, oldEp, newEp);
    }

    void clearAll()
    {
        index.clear();
        peerPtrs.clear();
        peers.clear();
    }

    void assertIndexInvariants() const
    {
        assert(index.idCount() == peerPtrs.size());
        assert(index.endpointPeerCount() == peerPtrs.size());
        std::unordered_set<int32_t> seenIds;
        for (FakePeer* p : peerPtrs) {
            assert(p != nullptr);
            assert(p->magic == 0x504545524c495645ULL);
            assert(index.findById(p->ourId) == p);
            seenIds.insert(p->ourId);

            const auto& epPeers = index.findByEndpoint(p->endpoint);
            assert(std::find(epPeers.begin(), epPeers.end(), p) != epPeers.end());
        }
        assert(seenIds.size() == peerPtrs.size());
    }

    void applySinkAcceptState(FakePeer* remote)
    {
        remote->dataPacketsReceived += 1;
        if (remote->recvAllow && !remote->recvActive)
            remote->recvActive = true;
        if (remote->resetSafetyMuted)
            remote->safetyMutingUpdated = true;
    }

    void dispatchPacket(PacketType type, int32_t id, const FakeEndpoint* endpoint, int32_t salt = 0,
                        bool namedAcceptData = true)
    {
        if ((type == kTypeSink && id >= kSharedWetSinkOffset) || (type == kTypeSource && id == kSharedWetSourceId)) {
            if (type == kTypeSink) {
                ++totalProbes;
                auto* peer = index.findById(id - kSharedWetSinkOffset);
                if (peer && peer->endpoint == endpoint && peer->inSharedReverbRoom && peer->isSharedReverbHost &&
                    !sharedReverbHosting && peer->recvAllow && peer->hasSharedWetSink) {
                    peer->handleSharedWetSink();
                }
            } else if (hasSharedReverbSource) {
                const auto& endpointPeers = index.findByEndpoint(endpoint);
                for (auto* peer : endpointPeers) {
                    ++totalProbes;
                    if (peer && peer->inSharedReverbRoom && peer->canSendSharedReverb) {
                        ++sharedReverbSourceHandled;
                        break;
                    }
                }
            }
            return;
        }

        if (type == kTypeSink) {
            if (id == kAooIdNone) {
                index.dispatchCompact(endpoint, peerPtrs, [&](FakePeer* remote) {
                    ++totalProbes;
                    if (!remote->hasSink)
                        return false;
                    if (!remote->handleCompactSink(endpoint, salt))
                        return false;
                    applySinkAcceptState(remote);
                    if (remote->sinkNeedsSend)
                        shouldNotifySend = true;
                    shouldNotifyEvent = true;
                    return true;
                });
            } else if (id == kAooIdWildcard) {
                for (auto* remote : peerPtrs) {
                    ++totalProbes;
                    if (!remote->hasSink)
                        continue;
                    if (remote->handleNamedSink(namedAcceptData))
                        applySinkAcceptState(remote);
                    if (remote->sinkNeedsSend)
                        shouldNotifySend = true;
                    shouldNotifyEvent = true;
                }
            } else if (auto* remote = index.findById(id); remote && remote->hasSink) {
                ++totalProbes;
                if (remote->handleNamedSink(namedAcceptData))
                    applySinkAcceptState(remote);
                if (remote->sinkNeedsSend)
                    shouldNotifySend = true;
                shouldNotifyEvent = true;
            }
        } else if (type == kTypeSource) {
            if (id == kDummySourceId) {
                ++totalProbes;
                ++dummySourceHandled;
            } else if (id == kAooIdWildcard) {
                for (auto* remote : peerPtrs) {
                    ++totalProbes;
                    if (remote->hasSource)
                        remote->handleSource();
                }
            } else if (auto* remote = index.findById(id); remote && remote->hasSource) {
                ++totalProbes;
                remote->handleSource();
            }
            shouldNotifySend = true;
            shouldNotifyEvent = true;
        }
    }
};

void test32PeerO1Dispatch()
{
    constexpr int kNumPeers = 32;
    std::vector<FakeEndpoint> endpoints(kNumPeers);
    DispatchEnv env;

    for (int i = 0; i < kNumPeers; ++i) {
        endpoints[i].id = i + 1;
        auto* p = env.addPeer(&endpoints[i], 100 + i, 1000 + i);
        p->inSharedReverbRoom = true;
        p->canSendSharedReverb = (i % 2 == 0);
        if (i == 17)
            p->isSharedReverbHost = true;
        if (i == 5) {
            p->resetSafetyMuted = true;
            p->sinkNeedsSend = true;
        }
    }
    env.assertIndexInvariants();

    // 1. Compact sink packets for all 32 peers: exactly 1 probe per packet.
    env.totalProbes = 0;
    for (int i = 0; i < kNumPeers; ++i) {
        env.shouldNotifySend = false;
        env.shouldNotifyEvent = false;
        env.dispatchPacket(kTypeSink, kAooIdNone, &endpoints[i], 1000 + i);
        assert(env.peerPtrs[i]->dataPacketsReceived == 1u);
        assert(env.peerPtrs[i]->recvActive);
        assert(env.peerPtrs[i]->compactProbes == 1u);
        assert(env.shouldNotifyEvent);
        assert(env.shouldNotifySend == (i == 5));
        assert(env.peerPtrs[i]->safetyMutingUpdated == (i == 5));
    }
    assert(env.totalProbes == static_cast<uint64_t>(kNumPeers));

    // 2. Named sink packets: exactly 1 probe per packet.
    env.totalProbes = 0;
    for (int i = 0; i < kNumPeers; ++i) {
        env.shouldNotifyEvent = false;
        env.dispatchPacket(kTypeSink, 100 + i, &endpoints[i], 0, false);
        assert(env.peerPtrs[i]->sinkMessagesHandled == 2u);
        assert(env.peerPtrs[i]->dataPacketsReceived == 1u); // acceptData=false does not bump dataPacketsReceived
        assert(env.shouldNotifyEvent);
    }
    assert(env.totalProbes == static_cast<uint64_t>(kNumPeers));

    // 3. Named source packets: exactly 1 probe per packet.
    env.totalProbes = 0;
    for (int i = 0; i < kNumPeers; ++i) {
        env.dispatchPacket(kTypeSource, 100 + i, &endpoints[i]);
        assert(env.peerPtrs[i]->sourceMessagesHandled == 1u);
    }
    assert(env.totalProbes == static_cast<uint64_t>(kNumPeers));

    // 4. Shared reverb wet sink (host is peer 17 -> id = 117 + kSharedWetSinkOffset).
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSink, 117 + kSharedWetSinkOffset, &endpoints[17]);
    assert(env.totalProbes == 1u);
    assert(env.peerPtrs[17]->sharedWetSinkHandled == 1u);

    // Non-host peer must not handle shared wet sink.
    env.dispatchPacket(kTypeSink, 100 + kSharedWetSinkOffset, &endpoints[0]);
    assert(env.peerPtrs[0]->sharedWetSinkHandled == 0u);

    // Mismatched endpoint must not handle shared wet sink.
    env.dispatchPacket(kTypeSink, 117 + kSharedWetSinkOffset, &endpoints[0]);
    assert(env.peerPtrs[17]->sharedWetSinkHandled == 1u);

    // 5. Shared reverb source packets.
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSource, kSharedWetSourceId, &endpoints[4]);
    assert(env.totalProbes == 1u);
    assert(env.sharedReverbSourceHandled == 1u);

    // Peer 5 has canSendSharedReverb = false.
    env.dispatchPacket(kTypeSource, kSharedWetSourceId, &endpoints[5]);
    assert(env.sharedReverbSourceHandled == 1u);

    // 6. Wildcard broadcast for sink and source.
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSink, kAooIdWildcard, &endpoints[0], 0, true);
    assert(env.totalProbes == static_cast<uint64_t>(kNumPeers));
    for (int i = 0; i < kNumPeers; ++i)
        assert(env.peerPtrs[i]->dataPacketsReceived == 2u);

    env.totalProbes = 0;
    env.dispatchPacket(kTypeSource, kAooIdWildcard, &endpoints[0]);
    assert(env.totalProbes == static_cast<uint64_t>(kNumPeers));
    for (int i = 0; i < kNumPeers; ++i)
        assert(env.peerPtrs[i]->sourceMessagesHandled == 2u);

    // 7. Dummy source blind invite takes precedence.
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSource, kDummySourceId, &endpoints[0]);
    assert(env.totalProbes == 1u);
    assert(env.dummySourceHandled == 1u);
}

void testSharedEndpointAndFallback()
{
    FakeEndpoint sharedEp{1};
    FakeEndpoint otherEp{2};
    FakeEndpoint migratedOldEp{3};
    DispatchEnv env;

    auto* pA = env.addPeer(&sharedEp, 10, 111);
    auto* pB = env.addPeer(&sharedEp, 11, 222);
    auto* pC = env.addPeer(&otherEp, 12, 333);
    env.assertIndexInvariants();
    assert(env.index.endpointKeyCount() == 2u);
    assert(env.index.findByEndpoint(&sharedEp).size() == 2u);

    // Compact packets for pA and pB probe only sharedEp's bucket (<= 2 probes, never pC).
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSink, kAooIdNone, &sharedEp, 111);
    assert(pA->dataPacketsReceived == 1u);
    assert(pC->compactProbes == 0u);
    assert(env.totalProbes == 1u);

    env.totalProbes = 0;
    env.dispatchPacket(kTypeSink, kAooIdNone, &sharedEp, 222);
    assert(pB->dataPacketsReceived == 1u);
    assert(pC->compactProbes == 0u);
    assert(env.totalProbes == 2u);

    // Controlled fallback: simulate pC having migrated its endpoint while its sink
    // still accepts a trailing compact packet from migratedOldEp.
    pC->acceptedEndpoint = &migratedOldEp;
    env.totalProbes = 0;
    env.dispatchPacket(kTypeSink, kAooIdNone, &migratedOldEp, 333);
    assert(pC->dataPacketsReceived == 1u);
    assert(env.totalProbes == 3u); // fallback scanned all 3 peers once

    // Fallback when packet is rejected by indexed bucket: must NOT double-probe sharedEp peers.
    const uint64_t aBefore = pA->compactProbes;
    const uint64_t bBefore = pB->compactProbes;
    const uint64_t cBefore = pC->compactProbes;
    env.shouldNotifyEvent = false;
    env.shouldNotifySend = false;
    env.dispatchPacket(kTypeSink, kAooIdNone, &sharedEp, 9999); // unknown salt
    assert(pA->compactProbes == aBefore + 1u);
    assert(pB->compactProbes == bBefore + 1u);
    assert(pC->compactProbes == cBefore + 1u);
    assert(!env.shouldNotifyEvent);
    assert(!env.shouldNotifySend);
}

void testLifecycleSynchronization()
{
    std::vector<FakeEndpoint> eps(8);
    for (int i = 0; i < 8; ++i)
        eps[i].id = i + 1;

    DispatchEnv env;

    // Add 4 peers (two sharing eps[0]).
    env.addPeer(&eps[0], 1, 101);
    env.addPeer(&eps[0], 2, 102);
    env.addPeer(&eps[1], 3, 103);
    env.addPeer(&eps[2], 4, 104);
    env.assertIndexInvariants();

    // reconnectRemotePeer: peer 1 changes ourId 1 -> 50.
    env.reconnectPeer(0, 50);
    env.assertIndexInvariants();
    assert(env.index.findById(1) == nullptr);
    assert(env.index.findById(50) == env.peerPtrs[0]);

    // connectRemotePeerRaw: peer 2 switches endpoint eps[0] -> eps[3].
    env.switchEndpoint(1, &eps[3]);
    env.assertIndexInvariants();
    assert(env.index.findByEndpoint(&eps[0]).size() == 1u);
    assert(env.index.findByEndpoint(&eps[3]).size() == 1u);
    assert(env.index.findByEndpoint(&eps[3])[0] == env.peerPtrs[1]);

    // Single remove (removeRemotePeer).
    env.removePeerAt(2); // removes id=3, eps[1]
    env.assertIndexInvariants();
    assert(env.index.findById(3) == nullptr);
    assert(env.index.findByEndpoint(&eps[1]).empty());

    // Remove by endpoint + id (doRemoveRemotePeerIfNecessary).
    env.removePeerByEndpointAndId(&eps[3], 2);
    env.assertIndexInvariants();
    assert(env.index.findById(2) == nullptr);
    assert(env.index.findByEndpoint(&eps[3]).empty());

    // Clear all (removeAllRemotePeers / cleanupAoo).
    env.clearAll();
    assert(env.index.empty());
    assert(env.index.idCount() == 0u);
    assert(env.index.endpointKeyCount() == 0u);
    assert(env.index.findById(50) == nullptr);
    assert(env.index.findByEndpoint(&eps[0]).empty());
}

void testConcurrentReadWriteUnderSharedMutex()
{
    constexpr int kNumEndpoints = 32;
    std::vector<FakeEndpoint> eps(kNumEndpoints);
    for (int i = 0; i < kNumEndpoints; ++i)
        eps[i].id = i + 1;

    std::shared_mutex coreLock;
    std::vector<std::unique_ptr<FakePeer>> peers;
    std::vector<FakePeer*> peerPtrs;
    roomnet::PeerDispatchIndex<FakePeer, FakeEndpoint> index;

    std::atomic<bool> recvStarted{false};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> packetsDispatched{0};

    std::thread recvThread([&] {
        recvStarted.store(true, std::memory_order_release);
        int tick = 0;
        while (!stop.load(std::memory_order_acquire)) {
            std::shared_lock<std::shared_mutex> rl(coreLock);
            const auto& ep = eps[static_cast<size_t>(tick % kNumEndpoints)];
            const auto& candidates = index.findByEndpoint(&ep);
            for (FakePeer* p : candidates) {
                assert(p != nullptr);
                assert(p->magic == 0x504545524c495645ULL);
                packetsDispatched.fetch_add(1u, std::memory_order_relaxed);
            }
            if (!peerPtrs.empty()) {
                FakePeer* sample = peerPtrs[static_cast<size_t>(tick) % peerPtrs.size()];
                assert(index.findById(sample->ourId) == sample);
            }
            ++tick;
        }
    });

    while (!recvStarted.load(std::memory_order_acquire))
        std::this_thread::yield();

    int32_t nextId = 1;
    for (int iter = 0; iter < 500; ++iter) {
        std::unique_ptr<FakePeer> retired;
        {
            std::unique_lock<std::shared_mutex> wl(coreLock);
            if (peerPtrs.size() < 32u) {
                auto* ep = &eps[static_cast<size_t>(iter % kNumEndpoints)];
                const int32_t id = nextId++;
                auto p = std::make_unique<FakePeer>(ep, id, id);
                FakePeer* raw = p.get();
                peers.push_back(std::move(p));
                peerPtrs.push_back(raw);
                index.add(raw, raw->ourId, raw->endpoint);
            }
            if (iter % 3 == 0 && !peerPtrs.empty()) {
                FakePeer* p = peerPtrs.back();
                const int32_t oldId = p->ourId;
                const int32_t newId = nextId++;
                p->ourId = newId;
                index.updateId(p, oldId, newId);
            }
            if (iter % 5 == 0 && !peerPtrs.empty()) {
                FakePeer* p = peerPtrs.front();
                FakeEndpoint* oldEp = p->endpoint;
                FakeEndpoint* newEp = &eps[static_cast<size_t>((iter + 7) % kNumEndpoints)];
                p->endpoint = newEp;
                index.updateEndpoint(p, oldEp, newEp);
            }
            if (peerPtrs.size() >= 16u && iter % 4 == 0) {
                FakePeer* raw = peerPtrs.front();
                index.remove(raw, raw->ourId, raw->endpoint);
                peerPtrs.erase(peerPtrs.begin());
                retired = std::move(peers.front());
                peers.erase(peers.begin());
            }
        }
        retired.reset();
        if (iter % 32 == 0)
            std::this_thread::yield();
    }

    while (packetsDispatched.load(std::memory_order_relaxed) == 0u)
        std::this_thread::yield();

    stop.store(true, std::memory_order_release);
    recvThread.join();

    {
        std::unique_lock<std::shared_mutex> wl(coreLock);
        index.clear();
        peerPtrs.clear();
        peers.clear();
    }

    assert(index.empty());
    assert(packetsDispatched.load() > 0u);
    std::cout << "  concurrent: dispatched=" << packetsDispatched.load() << "\n";
}

} // namespace

int main()
{
    test32PeerO1Dispatch();
    testSharedEndpointAndFallback();
    testLifecycleSynchronization();
    testConcurrentReadWriteUnderSharedMutex();
    std::cout << "test_room_peer_dispatch_index: PASS\n";
    return 0;
}
