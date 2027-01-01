#include "RoomAooSinkDispatch.h"
#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_utils.hpp"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64;
constexpr int32_t kChannels = 1;
constexpr int32_t kBufferSizeMs = 10;
constexpr int32_t kPacketSize = 1024;
constexpr float kTolerance = 1e-4f;

struct RawPacket {
    std::vector<char> bytes;

    std::string address() const
    {
        try {
            osc::ReceivedPacket pkt(bytes.data(), static_cast<osc::osc_bundle_element_size_t>(bytes.size()));
            osc::ReceivedMessage msg(pkt);
            return msg.AddressPattern();
        } catch (const osc::Exception&) {
            return {};
        }
    }

    bool isAddress(const std::string& pattern) const { return address() == pattern; }
};

struct CaptureEndpoint {
    std::vector<RawPacket> packets;

    void clear() { packets.clear(); }

    static int32_t replyFn(void* user, const char* data, int32_t bytes)
    {
        auto* self = static_cast<CaptureEndpoint*>(user);
        self->packets.push_back({std::vector<char>(data, data + bytes)});
        return 1;
    }

    static int32_t noopReplyFn(void*, const char*, int32_t) { return 1; }
};

bool require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }
    return true;
}

bool hasPacketAddress(const std::vector<RawPacket>& packets, const std::string& pattern)
{
    return std::any_of(packets.begin(), packets.end(), [&](const RawPacket& pkt) { return pkt.isAddress(pattern); });
}

bool isSteadyLevel(const std::array<aoo_sample, kBlockSize>& buf, float expected, float tol = kTolerance)
{
    return std::all_of(buf.begin(), buf.end(),
                       [&](aoo_sample sample) { return std::fabs(static_cast<float>(sample) - expected) <= tol; });
}

void configureSink(aoo::isink& sink, int32_t maxSources)
{
    int32_t compactFlags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    sink.setup(kSampleRate, kBlockSize, kChannels);
    sink.set_buffersize(kBufferSizeMs);
    sink.set_dynamic_resampling(0);
    sink.set_option(aoo_opt_protocol_flags, &compactFlags, sizeof(compactFlags));
    sink.set_max_sources(maxSources);
}

aoo::isource::pointer createPcmSource(int32_t sourceId, void* sinkEndpoint, int32_t sinkId, aoo_replyfn toSink)
{
    aoo::isource::pointer source(aoo::isource::create(sourceId));
    aoo_format_pcm format{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
    int32_t compactFlags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    source->setup(kSampleRate, kBlockSize, kChannels);
    source->set_packetsize(kPacketSize);
    source->set_ping_interval(0);
    source->set_format(format.header);
    source->add_sink(sinkEndpoint, sinkId, toSink);
    source->set_sinkoption(sinkEndpoint, sinkId, aoo_opt_protocol_flags, &compactFlags, sizeof(compactFlags));
    return source;
}

RawPacket makeFormatPacket(const char* sinkPathSegment, int32_t srcId, int32_t salt)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%s%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkPathSegment, AOO_MSG_FORMAT);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    const int32_t version = (AOO_VERSION_MAJOR << 24) | (AOO_VERSION_MINOR << 16) | (AOO_VERSION_BUGFIX << 8) |
                            AOO_PROTOCOL_FLAG_COMPACT_DATA;
    char pcmSettings[4]{};
    aoo::to_bytes<int32_t>(AOO_PCM_FLOAT32, pcmSettings);
    msg << osc::BeginMessage(address) << srcId << version << salt << kChannels << kSampleRate << kBlockSize
        << AOO_CODEC_PCM << osc::Blob(pcmSettings, sizeof(pcmSettings)) << osc::EndMessage;
    return {std::vector<char>(msg.Data(), msg.Data() + msg.Size())};
}

RawPacket makeFullDataPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t seq)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_DATA);
    std::array<float, kBlockSize> samples{};
    samples.fill(0.1f);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    const auto totalsize = static_cast<int32_t>(samples.size() * sizeof(float));
    msg << osc::BeginMessage(address) << srcId << salt << seq << static_cast<double>(kSampleRate) << int32_t{0}
        << totalsize << int32_t{1} << int32_t{0}
        << osc::Blob(samples.data(), static_cast<osc::osc_bundle_element_size_t>(totalsize)) << osc::EndMessage;
    return {std::vector<char>(msg.Data(), msg.Data() + msg.Size())};
}

void pumpSourceBlock(aoo::isource& source, float level, uint64_t timestamp)
{
    std::array<aoo_sample, kBlockSize> input{};
    input.fill(level);
    const aoo_sample* inputPtrs[] = {input.data()};
    source.process(inputPtrs, kBlockSize, timestamp);
    source.send();
}

int32_t processSinkBlock(aoo::isink& sink, uint64_t timestamp, std::array<aoo_sample, kBlockSize>& output)
{
    output.fill(0.0f);
    aoo_sample* outputPtrs[] = {output.data()};
    return sink.process(outputPtrs, kBlockSize, timestamp);
}

bool testFormatAndDataSourceLimit()
{
    constexpr int32_t kSinkId = 10;
    constexpr int32_t kLimit = 4;

    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    int32_t defaultMax = 0;
    if (!require(sink->get_max_sources(defaultMax) == 1 && defaultMax == AOO_SINK_MAX_SOURCES,
                 "default max_sources should equal AOO_SINK_MAX_SOURCES"))
        return false;

    // Clamping check: values < 1 must clamp to 1.
    sink->set_max_sources(0);
    int32_t clampedMax = 0;
    if (!require(sink->get_max_sources(clampedMax) == 1 && clampedMax == 1, "max_sources < 1 must clamp to 1"))
        return false;

    configureSink(*sink, kLimit);
    int32_t configuredMax = 0;
    if (!require(sink->get_max_sources(configuredMax) == 1 && configuredMax == kLimit,
                 "configured max_sources mismatch"))
        return false;

    CaptureEndpoint ep;
    int acceptedFormats = 0;
    for (int32_t srcId = 1; srcId <= 200; ++srcId) {
        const RawPacket fmt = makeFormatPacket("10", srcId, 1000 + srcId);
        if (sink->handle_message(fmt.bytes.data(), static_cast<int32_t>(fmt.bytes.size()), &ep,
                                 &CaptureEndpoint::replyFn) == 1) {
            ++acceptedFormats;
        }
    }

    int32_t count = -1;
    if (!require(sink->get_source_count(count) == 1 && count == kLimit,
                 "format flood must cap source_count at max_sources"))
        return false;
    if (!require(acceptedFormats == kLimit, "only the first max_sources distinct /format messages should be accepted"))
        return false;

    // Verify existing sources still accept updates while at capacity.
    const RawPacket existingUpdate = makeFormatPacket("10", 2, 9999);
    if (!require(sink->handle_message(existingUpdate.bytes.data(), static_cast<int32_t>(existingUpdate.bytes.size()),
                                      &ep, &CaptureEndpoint::replyFn) == 1,
                 "existing source must still accept /format updates at capacity"))
        return false;
    if (!require(sink->get_source_count(count) == 1 && count == kLimit,
                 "updating an existing source must not increase source_count"))
        return false;

    // Verify /data flood from unknown src_ids also respects max_sources.
    aoo::isink::pointer dataSink(aoo::isink::create(kSinkId));
    configureSink(*dataSink, kLimit);
    CaptureEndpoint dataEp;
    for (int32_t srcId = 1; srcId <= 200; ++srcId) {
        const RawPacket pkt = makeFullDataPacket(kSinkId, srcId, 2000 + srcId, 1);
        dataSink->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &dataEp,
                                 &CaptureEndpoint::replyFn);
    }
    int32_t dataCount = -1;
    if (!require(dataSink->get_source_count(dataCount) == 1 && dataCount == kLimit,
                 "data flood must cap source_count at max_sources"))
        return false;
    dataSink->send();
    if (!require(static_cast<int32_t>(dataEp.packets.size()) == kLimit,
                 "data flood must only queue /format requests for bounded sources"))
        return false;

    // Verify process() executes cleanly with bounded source list.
    std::array<aoo_sample, kBlockSize> out{};
    processSinkBlock(*sink, aoo_osctime_get(), out);
    return true;
}

bool testPendingUninviteProtectsDetachedSlot()
{
    constexpr int32_t kSinkId = 12;
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    configureSink(*sink, 1);

    CaptureEndpoint ep1;
    CaptureEndpoint ep2;

    if (!require(sink->invite_source(&ep1, 1, &CaptureEndpoint::replyFn) == 1, "initial invite_source failed"))
        return false;
    sink->send();
    ep1.clear();

    if (!require(sink->uninvite_source(&ep1, 1, &CaptureEndpoint::replyFn) == 1, "uninvite_source failed"))
        return false;
    if (!require(sink->detach_source(&ep1, 1) == 1, "detach_source failed"))
        return false;

    // Slot is detached but still has pending /uninvite -> must not be hijacked before send().
    if (!require(sink->invite_source(&ep2, 2, &CaptureEndpoint::replyFn) == 0,
                 "detached slot with pending /uninvite must not be reused before send()"))
        return false;

    sink->send();
    if (!require(hasPacketAddress(ep1.packets, "/aoo/src/1/uninvite"),
                 "pending /uninvite must be sent to ep1 before slot reuse"))
        return false;

    // Once /uninvite is drained, the detached slot is reusable without allocating a new node.
    if (!require(sink->invite_source(&ep2, 2, &CaptureEndpoint::replyFn) == 1,
                 "detached slot should be reusable after pending /uninvite is drained"))
        return false;
    int32_t count = -1;
    if (!require(sink->get_source_count(count) == 1 && count == 1, "reusing detached slot must keep source_count at 1"))
        return false;

    sink->send();
    if (!require(hasPacketAddress(ep2.packets, "/aoo/src/2/invite"), "reused slot must emit /aoo/src/2/invite to ep2"))
        return false;

    return true;
}

bool testDetachedReuseAcrossEndpointSwitches()
{
    constexpr int32_t kSinkId = 20;
    constexpr int32_t kLimit = roomaoosinkdispatch::kPeerSinkMaxSources;

    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    configureSink(*sink, kLimit);

    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();

    // Simulate 20 direct<->relay endpoint switches (40 distinct (endpoint, srcId) pairs) with max_sources = 4.
    std::vector<CaptureEndpoint> peerEndpoints(20);
    std::array<aoo_sample, kBlockSize> out{};

    for (size_t cycle = 0; cycle < peerEndpoints.size(); ++cycle) {
        auto& sinkOut = peerEndpoints[cycle];
        CaptureEndpoint srcOut;
        const int32_t remoteSrcId = static_cast<int32_t>(100 + cycle);
        const float expectedLevel = (cycle % 2 == 0) ? 0.35f : -0.45f;

        // SonoRoom connectRemotePeerRaw invites dummy source ID 0 on the new endpoint first.
        if (!require(sink->invite_source(&sinkOut, 0, &CaptureEndpoint::replyFn) == 1,
                     "invite_source(0) failed during endpoint switch"))
            return false;
        sink->send();
        sinkOut.clear();

        auto source = createPcmSource(remoteSrcId, &srcOut, kSinkId, &CaptureEndpoint::replyFn);
        source->start();

        bool gotAudio = false;
        bool detachedDummy = false;
        for (int block = 0; block < 32; ++block, now += tick) {
            srcOut.clear();
            pumpSourceBlock(*source, expectedLevel, now);
            for (const auto& pkt : srcOut.packets) {
                sink->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &sinkOut,
                                     &CaptureEndpoint::replyFn);
            }
            if (!detachedDummy) {
                // Mirror handleSinkEvents detaching dummy source 0 once real source arrives.
                sink->detach_source(&sinkOut, 0);
                sink->invite_source(&sinkOut, remoteSrcId, &CaptureEndpoint::replyFn);
                detachedDummy = true;
            }
            sink->send();
            for (const auto& pkt : sinkOut.packets) {
                source->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut,
                                       &CaptureEndpoint::replyFn);
            }
            sinkOut.clear();

            if (processSinkBlock(*sink, now, out) && isSteadyLevel(out, expectedLevel))
                gotAudio = true;
        }

        if (!require(gotAudio, "sink did not receive steady audio after endpoint switch"))
            return false;

        int32_t count = -1;
        if (!require(sink->get_source_count(count) == 1 && count <= kLimit,
                     "source_count exceeded max_sources during endpoint switches"))
            return false;

        // Mirror disconnectRemotePeer: uninvite_all + detach_all + drain uninvite before next switch.
        sinkOut.clear();
        sink->uninvite_all();
        sink->detach_all();
        sink->send();
        const std::string expectedUninvite = "/aoo/src/" + std::to_string(remoteSrcId) + "/uninvite";
        if (!require(hasPacketAddress(sinkOut.packets, expectedUninvite),
                     "endpoint switch teardown did not emit /uninvite for active remote source"))
            return false;
        source->stop();
    }

    int32_t finalCount = -1;
    if (!require(sink->get_source_count(finalCount) == 1 && finalCount <= kLimit,
                 "final source_count exceeded max_sources after 20 endpoint switches"))
        return false;

    return true;
}

bool testDispatchEndpointAndWildcardFiltering()
{
    int epA = 1;
    int epB = 2;
    int epAttacker = 3;

    // Unit checks on roomaoosinkdispatch::shouldDeliverSinkMessage.
    if (!require(!roomaoosinkdispatch::shouldDeliverSinkMessage(nullptr, &epA, 10, 10, AOO_ID_NONE, AOO_ID_WILDCARD),
                 "null peer endpoint must be rejected"))
        return false;
    if (!require(
            !roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epAttacker, 10, 10, AOO_ID_NONE, AOO_ID_WILDCARD),
            "mismatched endpoint with matching sink ID must be rejected"))
        return false;
    if (!require(!roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epAttacker, 10, AOO_ID_NONE, AOO_ID_NONE,
                                                                AOO_ID_WILDCARD),
                 "mismatched endpoint with compact data must be rejected"))
        return false;
    if (!require(!roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epA, 10, AOO_ID_WILDCARD, AOO_ID_NONE,
                                                                AOO_ID_WILDCARD),
                 "AOO_ID_WILDCARD must be rejected even for matching endpoint"))
        return false;
    if (!require(!roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epAttacker, 10, AOO_ID_WILDCARD, AOO_ID_NONE,
                                                                AOO_ID_WILDCARD),
                 "AOO_ID_WILDCARD from unknown endpoint must be rejected"))
        return false;
    if (!require(!roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epA, 10, 20, AOO_ID_NONE, AOO_ID_WILDCARD),
                 "mismatched sink ID from matching endpoint must be rejected"))
        return false;
    if (!require(roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epA, 10, 10, AOO_ID_NONE, AOO_ID_WILDCARD),
                 "matching endpoint and sink ID must be accepted"))
        return false;
    if (!require(
            roomaoosinkdispatch::shouldDeliverSinkMessage(&epA, &epA, 10, AOO_ID_NONE, AOO_ID_NONE, AOO_ID_WILDCARD),
            "compact data from matching endpoint must be accepted"))
        return false;

    // End-to-end dispatch simulation with two peer sinks.
    struct PeerSlot {
        void* endpoint;
        aoo::isink::pointer sink;
    };
    std::vector<PeerSlot> peers;
    peers.push_back({&epA, aoo::isink::pointer(aoo::isink::create(10))});
    peers.push_back({&epB, aoo::isink::pointer(aoo::isink::create(20))});
    for (auto& p : peers)
        configureSink(*p.sink, roomaoosinkdispatch::kPeerSinkMaxSources);

    auto dispatch = [&](const RawPacket& pkt, void* senderEp) {
        int32_t type = 0;
        int32_t id = AOO_ID_NONE;
        if (aoo_parse_pattern(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &type, &id) <= 0 ||
            type != AOO_TYPE_SINK)
            return 0;
        for (auto& p : peers) {
            int32_t sinkId = 0;
            if (!p.sink || !p.sink->get_id(sinkId))
                continue;
            if (!roomaoosinkdispatch::shouldDeliverSinkMessage(p.endpoint, senderEp, sinkId, id, AOO_ID_NONE,
                                                               AOO_ID_WILDCARD))
                continue;
            return p.sink->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), senderEp,
                                          &CaptureEndpoint::noopReplyFn);
        }
        return 0;
    };

    const RawPacket wildcardFmt = makeFormatPacket("*", 77, 1234);
    const RawPacket sink10Fmt = makeFormatPacket("10", 78, 1235);

    // Wildcard from attacker or valid peer must never enter any sink.
    if (!require(dispatch(wildcardFmt, &epAttacker) == 0, "wildcard from attacker must be dropped"))
        return false;
    if (!require(dispatch(wildcardFmt, &epA) == 0, "wildcard from valid peer must be dropped"))
        return false;
    // Direct sink ID from wrong endpoint must be dropped.
    if (!require(dispatch(sink10Fmt, &epAttacker) == 0, "spoofed endpoint targeting sink 10 must be dropped"))
        return false;
    if (!require(dispatch(sink10Fmt, &epB) == 0, "cross-peer endpoint targeting sink 10 must be dropped"))
        return false;

    int32_t countA = -1, countB = -1;
    peers[0].sink->get_source_count(countA);
    peers[1].sink->get_source_count(countB);
    if (!require(countA == 0 && countB == 0, "rejected packets must not allocate any source_desc nodes"))
        return false;

    // Legitimate packet from epA targeting sink 10 must succeed.
    if (!require(dispatch(sink10Fmt, &epA) == 1, "verified endpoint targeting matching sink ID must succeed"))
        return false;
    peers[0].sink->get_source_count(countA);
    peers[1].sink->get_source_count(countB);
    if (!require(countA == 1 && countB == 0, "verified packet must only allocate on the matching peer sink"))
        return false;

    return true;
}

bool testConcurrentStressUnderSanitizers()
{
    constexpr int32_t kSinkId = 30;
    constexpr int32_t kLimit = 4;

    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    configureSink(*sink, kLimit);

    std::atomic<bool> done{false};
    int ep0 = 0, ep1 = 1, ep2 = 2;
    void* endpoints[] = {&ep0, &ep1, &ep2};

    // Audio thread
    std::thread audioThread([&] {
        std::array<aoo_sample, kBlockSize> out{};
        const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
        uint64_t now = aoo_osctime_get();
        while (!done.load(std::memory_order_acquire)) {
            processSinkBlock(*sink, now, out);
            now += tick;
        }
    });

    // Control + send thread
    std::thread controlThread([&] {
        auto noopEvent = [](void*, const aoo_event**, int32_t) -> int32_t { return 0; };
        for (int i = 0; i < 400; ++i) {
            void* ep = endpoints[i % 3];
            sink->invite_source(ep, i % 12, &CaptureEndpoint::noopReplyFn);
            sink->send();
            sink->handle_events(noopEvent, nullptr);
            if ((i % 7) == 0) {
                sink->uninvite_all();
                sink->detach_all();
                sink->send();
            }
        }
        done.store(true, std::memory_order_release);
    });

    // Network receive thread
    for (int i = 0; i < 600; ++i) {
        void* ep = endpoints[i % 3];
        const RawPacket fmt = makeFormatPacket("30", i % 20, 5000 + i);
        sink->handle_message(fmt.bytes.data(), static_cast<int32_t>(fmt.bytes.size()), ep,
                             &CaptureEndpoint::noopReplyFn);
        const RawPacket dat = makeFullDataPacket(kSinkId, i % 20, 5000 + i, i + 1);
        sink->handle_message(dat.bytes.data(), static_cast<int32_t>(dat.bytes.size()), ep,
                             &CaptureEndpoint::noopReplyFn);
    }

    controlThread.join();
    audioThread.join();

    int32_t count = -1;
    if (!require(sink->get_source_count(count) == 1 && count <= kLimit,
                 "concurrent stress must keep source_count <= max_sources"))
        return false;

    return true;
}

bool testDoReceiveDataSourceGuard()
{
    const auto repoRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    const auto networkPath = repoRoot / "Source" / "SonobusPluginProcessorNetwork.cpp";
    std::ifstream in(networkPath);
    if (!require(in.is_open(), "unable to open Source/SonobusPluginProcessorNetwork.cpp"))
        return false;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();

    const auto sinkBranchStart = content.find("if (type == AOO_TYPE_SINK) {");
    const auto sourceBranchStart = content.find("} else if (type == AOO_TYPE_SOURCE) {", sinkBranchStart);
    if (!require(sinkBranchStart != std::string::npos && sourceBranchStart != std::string::npos &&
                     sourceBranchStart > sinkBranchStart,
                 "failed to locate AOO_TYPE_SINK branch in SonobusPluginProcessorNetwork.cpp"))
        return false;

    const std::string sinkBranch = content.substr(sinkBranchStart, sourceBranchStart - sinkBranchStart);
    if (!require(sinkBranch.find("remote->endpoint != endpoint") != std::string::npos,
                 "AOO_TYPE_SINK branch must enforce remote->endpoint != endpoint"))
        return false;
    if (!require(sinkBranch.find("shouldDeliverSinkMessage") != std::string::npos,
                 "AOO_TYPE_SINK branch must use roomaoosinkdispatch::shouldDeliverSinkMessage"))
        return false;
    if (!require(sinkBranch.find("id == AOO_ID_WILDCARD ||") == std::string::npos,
                 "AOO_TYPE_SINK branch must not broadcast on AOO_ID_WILDCARD"))
        return false;

    return true;
}

} // namespace

int main()
{
    aoo_initialize();
    const bool ok = testFormatAndDataSourceLimit() && testPendingUninviteProtectsDetachedSlot() &&
                    testDetachedReuseAcrossEndpointSwitches() && testDispatchEndpointAndWildcardFiltering() &&
                    testConcurrentStressUnderSanitizers() && testDoReceiveDataSourceGuard();
    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: aoo_sink_limits_test\n";
    return 0;
}
