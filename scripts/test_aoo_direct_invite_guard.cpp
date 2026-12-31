// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomDirectInvitePolicy.h"
#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"

#include <cstdint>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace
{

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64;
constexpr int32_t kChannels = 1;
constexpr int32_t kDummySourceId = 0;

struct RawPacket {
    std::vector<char> bytes;
};

struct TestEndpoint {
    std::string ipaddr;
    int port = 11000;
    std::vector<RawPacket> outboundPackets;

    static int32_t sendFn(void* user, const char* data, int32_t bytes)
    {
        auto* self = static_cast<TestEndpoint*>(user);
        self->outboundPackets.push_back({std::vector<char>(data, data + bytes)});
        return 1;
    }
};

struct SimulatedPeer {
    TestEndpoint* endpoint = nullptr;
    int32_t ourId = 1;
    int32_t remoteSinkId = AOO_ID_NONE;
    int32_t remoteSourceId = AOO_ID_NONE;
    bool sendAllow = true;
    bool sendActive = false;
    bool sourceStarted = false;
    bool invitedBack = false;
    aoo::isource::pointer oursource;
    aoo::isink::pointer oursink;

    SimulatedPeer(TestEndpoint* ep, int32_t id)
        : endpoint(ep), ourId(id), oursource(aoo::isource::create(id)), oursink(aoo::isink::create(id))
    {
        aoo_format_pcm format{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
        oursource->setup(kSampleRate, kBlockSize, kChannels);
        oursource->set_format(format.header);
        oursink->setup(kSampleRate, kBlockSize, kChannels);
    }
};

class DummyInviteHarness
{
public:
    explicit DummyInviteHarness(std::size_t maxPeersLimit)
        : maxPeers(maxPeersLimit), dummySource(aoo::isource::create(kDummySourceId))
    {
        aoo_format_pcm format{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
        dummySource->setup(kSampleRate, kBlockSize, kChannels);
        dummySource->set_format(format.header);
    }

    bool allowDirectBlindInvites = false;
    bool connectedToServer = false;
    std::size_t maxPeers = 32;
    std::set<std::string> blockedAddresses;
    std::vector<std::unique_ptr<SimulatedPeer>> remotePeers;
    aoo::isource::pointer dummySource;
    int32_t nextPeerId = 1;
    int sourceStartCalls = 0;
    int inviteBackCalls = 0;

    bool isAddressBlocked(const std::string& ip) const { return blockedAddresses.count(ip) > 0; }

    SimulatedPeer* findPeerByRemoteSinkId(TestEndpoint* ep, int32_t sinkId)
    {
        for (auto& p : remotePeers) {
            if (p->endpoint == ep && p->remoteSinkId == sinkId)
                return p.get();
        }
        return nullptr;
    }

    SimulatedPeer* findPeer(TestEndpoint* ep)
    {
        for (auto& p : remotePeers) {
            if (p->endpoint == ep)
                return p.get();
        }
        return nullptr;
    }

    SimulatedPeer* doAddRemotePeerIfNecessary(TestEndpoint* ep)
    {
        if (auto* existing = findPeer(ep))
            return existing;
        if (!RoomDirectInvitePolicy::canAddRemotePeer(remotePeers.size(), maxPeers))
            return nullptr;
        auto peer = std::make_unique<SimulatedPeer>(ep, nextPeerId++);
        auto* raw = peer.get();
        remotePeers.push_back(std::move(peer));
        return raw;
    }

    // Mirrors SonobusAudioProcessor::doReceiveData() dispatch to mAooDummySource.
    bool receiveUdpPacket(TestEndpoint* ep, const RawPacket& pkt)
    {
        int32_t type = 0;
        int32_t id = AOO_ID_NONE;
        int32_t dummyId = 0;
        if (aoo_parse_pattern(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &type, &id) <= 0)
            return false;
        if (type != AOO_TYPE_SOURCE)
            return false;
        if (!dummySource || !dummySource->get_id(dummyId) || id != dummyId)
            return false;
        if (!RoomDirectInvitePolicy::shouldDispatchDummySourcePacket(isAddressBlocked(ep->ipaddr)))
            return false;
        dummySource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), ep, TestEndpoint::sendFn);
        return true;
    }

    void processDummyEvents()
    {
        if (dummySource && dummySource->events_available() > 0)
            dummySource->handle_events(&DummyInviteHarness::eventCallback, this);
    }

private:
    static int32_t eventCallback(void* user, const aoo_event** events, int32_t n)
    {
        return static_cast<DummyInviteHarness*>(user)->handleEvents(events, n);
    }

    int32_t handleEvents(const aoo_event** events, int32_t n)
    {
        for (int32_t i = 0; i < n; ++i) {
            if (events[i]->type != AOO_INVITE_EVENT)
                continue;
            const auto* e = reinterpret_cast<const aoo_sink_event*>(events[i]);
            auto* es = static_cast<TestEndpoint*>(e->endpoint);
            if (!es || isAddressBlocked(es->ipaddr))
                continue;

            SimulatedPeer* peer = findPeerByRemoteSinkId(es, e->id);
            if (!peer)
                peer = findPeer(es);

            const auto decision = RoomDirectInvitePolicy::evaluateDummySourceInvite({
                /*addressBlocked=*/false,
                /*knownPeer=*/peer != nullptr,
                /*connectedOrRetryingServer=*/connectedToServer,
                /*allowDirectBlindInvites=*/allowDirectBlindInvites,
                /*currentPeerCount=*/remotePeers.size(),
                /*maxPeers=*/maxPeers,
            });

            if (decision == RoomDirectInvitePolicy::DummyInviteDecision::CreateDirectPeer) {
                peer = doAddRemotePeerIfNecessary(es);
                if (!peer)
                    continue;
            } else if (decision != RoomDirectInvitePolicy::DummyInviteDecision::AcceptKnownPeer) {
                continue;
            }

            peer->remoteSinkId = e->id;
            peer->oursource->add_sink(es, e->id, TestEndpoint::sendFn);
            if (peer->sendAllow) {
                peer->oursource->start();
                peer->sendActive = true;
                peer->sourceStarted = true;
                ++sourceStartCalls;
            }
            peer->remoteSourceId = peer->remoteSinkId;
            peer->oursink->invite_source(es, peer->remoteSourceId, TestEndpoint::sendFn);
            peer->invitedBack = true;
            ++inviteBackCalls;
            dummySource->remove_sink(es, kDummySourceId);
        }
        return 1;
    }
};

std::vector<RawPacket> buildRealAooDummyInvitePackets(int32_t remoteSinkId)
{
    TestEndpoint capture{"127.0.0.1", 12000, {}};
    aoo::isink::pointer remoteSink(aoo::isink::create(remoteSinkId));
    remoteSink->setup(kSampleRate, kBlockSize, kChannels);
    remoteSink->invite_source(&capture, kDummySourceId, TestEndpoint::sendFn);
    remoteSink->send();
    return capture.outboundPackets;
}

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
    aoo_initialize();
    bool ok = true;

    const auto invitePackets = buildRealAooDummyInvitePackets(7);
    ok &= require(!invitePackets.empty(), "AOO sink generated real /aoo/src/0/invite packet");

    // Case 1: Default config (allowDirectBlindInvites == false), disconnected -> 100% rejected.
    {
        DummyInviteHarness harness(32);
        TestEndpoint attacker{"203.0.113.10", 12345, {}};
        for (const auto& pkt : invitePackets)
            harness.receiveUdpPacket(&attacker, pkt);
        harness.processDummyEvents();

        ok &= require(harness.remotePeers.empty(), "default disconnected state creates 0 RemotePeers");
        ok &= require(harness.sourceStartCalls == 0, "default disconnected state never calls oursource->start()");
        ok &= require(harness.inviteBackCalls == 0, "default disconnected state never calls oursink->invite_source()");
        ok &= require(attacker.outboundPackets.empty(), "default disconnected state sends no reply packets");
    }

    // Case 2: Blocked IP rejected even when allowDirectBlindInvites == true.
    {
        DummyInviteHarness harness(32);
        harness.allowDirectBlindInvites = true;
        harness.blockedAddresses.insert("203.0.113.20");
        TestEndpoint blocked{"203.0.113.20", 12346, {}};

        bool dispatched = false;
        for (const auto& pkt : invitePackets)
            dispatched |= harness.receiveUdpPacket(&blocked, pkt);
        harness.processDummyEvents();

        ok &= require(!dispatched, "blocked IP dropped before mAooDummySource->handle_message()");
        ok &= require(harness.remotePeers.empty(), "blocked IP creates 0 RemotePeers");
        ok &= require(harness.sourceStartCalls == 0, "blocked IP never starts source");
        ok &= require(harness.inviteBackCalls == 0, "blocked IP never triggers invite back");
    }

    // Case 3: Reaching MAX_PEERS blocks additional blind invites safely without null dereference.
    {
        DummyInviteHarness harness(2);
        harness.allowDirectBlindInvites = true;
        TestEndpoint ep1{"192.0.2.1", 11001, {}};
        TestEndpoint ep2{"192.0.2.2", 11002, {}};
        TestEndpoint ep3{"192.0.2.3", 11003, {}};

        for (auto* ep : {&ep1, &ep2, &ep3}) {
            for (const auto& pkt : invitePackets)
                harness.receiveUdpPacket(ep, pkt);
            harness.processDummyEvents();
        }

        ok &= require(harness.remotePeers.size() == 2, "peer limit caps mRemotePeers at maxPeers");
        ok &= require(harness.sourceStartCalls == 2, "only peers within limit start source");
        ok &= require(harness.inviteBackCalls == 2, "only peers within limit invite back");
        ok &= require(harness.findPeer(&ep3) == nullptr, "overflow peer was not allocated");
    }

    // Case 4: Active Direct Connect (known endpoint) succeeds even with allowDirectBlindInvites == false.
    {
        DummyInviteHarness harness(32);
        harness.allowDirectBlindInvites = false;
        TestEndpoint directPeer{"192.168.1.42", 11000, {}};
        auto* preRegistered = harness.doAddRemotePeerIfNecessary(&directPeer);
        ok &= require(preRegistered != nullptr, "active direct connect registers endpoint");

        for (const auto& pkt : invitePackets)
            harness.receiveUdpPacket(&directPeer, pkt);
        harness.processDummyEvents();

        ok &= require(harness.remotePeers.size() == 1, "active direct connect reuses registered peer");
        ok &= require(harness.sourceStartCalls == 1, "active direct connect starts source");
        ok &= require(harness.inviteBackCalls == 1, "active direct connect invites back");
    }

    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: test_aoo_direct_invite_guard\n";
    return 0;
}
