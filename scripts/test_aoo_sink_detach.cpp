#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64; // 64 * 4 = 256 bytes: always fits in one compact UDP packet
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

    bool isCompactData() const
    {
        int32_t type = 0;
        int32_t id = 0;
        return aoo_parse_pattern(bytes.data(), static_cast<int32_t>(bytes.size()), &type, &id) != 0
            && type == AOO_TYPE_SINK && id == AOO_ID_NONE;
    }

    bool isAddress(const std::string& pattern) const
    {
        return address() == pattern;
    }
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
    return std::any_of(packets.begin(), packets.end(), [&](const RawPacket& pkt) {
        return pkt.isAddress(pattern);
    });
}

bool hasAnyAddressPrefix(const std::vector<RawPacket>& packets, const std::string& prefix)
{
    return std::any_of(packets.begin(), packets.end(), [&](const RawPacket& pkt) {
        const auto addr = pkt.address();
        return addr.rfind(prefix, 0) == 0;
    });
}

bool isSteadyLevel(const std::array<aoo_sample, kBlockSize>& buf, float expected, float tol = kTolerance)
{
    return std::all_of(buf.begin(), buf.end(), [&](aoo_sample sample) {
        return std::fabs(static_cast<float>(sample) - expected) <= tol;
    });
}

bool isSilent(const std::array<aoo_sample, kBlockSize>& buf)
{
    return std::all_of(buf.begin(), buf.end(), [](aoo_sample sample) {
        return std::fabs(static_cast<float>(sample)) <= 1e-6f;
    });
}

void configureSink(aoo::isink& sink)
{
    int32_t compactFlags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    sink.setup(kSampleRate, kBlockSize, kChannels);
    sink.set_buffersize(kBufferSizeMs);
    sink.set_dynamic_resampling(0);
    sink.set_option(aoo_opt_protocol_flags, &compactFlags, sizeof(compactFlags));
}

aoo::isource::pointer createCompactPcmSource(int32_t sourceId, void* sinkEndpoint, int32_t sinkId, aoo_replyfn toSink)
{
    aoo::isource::pointer source(aoo::isource::create(sourceId));
    aoo_format_pcm format{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
    int32_t compactFlags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    source->setup(kSampleRate, kBlockSize, kChannels);
    source->set_packetsize(kPacketSize);
    source->set_format(format.header);
    source->add_sink(sinkEndpoint, sinkId, toSink);
    source->set_sinkoption(sinkEndpoint, sinkId, aoo_opt_protocol_flags, &compactFlags, sizeof(compactFlags));
    return source;
}

bool extractFormatSalt(const RawPacket& pkt, int32_t& saltOut)
{
    try {
        osc::ReceivedPacket raw(pkt.bytes.data(), static_cast<osc::osc_bundle_element_size_t>(pkt.bytes.size()));
        osc::ReceivedMessage msg(raw);
        auto it = msg.ArgumentsBegin();
        (it++)->AsInt32(); // src id
        (it++)->AsInt32(); // version
        saltOut = (it++)->AsInt32();
        return true;
    } catch (const osc::Exception&) {
        return false;
    }
}

bool extractCompactBlob(const RawPacket& pkt, int32_t& saltOut, int32_t& seqOut, std::vector<char>& blobOut)
{
    try {
        osc::ReceivedPacket raw(pkt.bytes.data(), static_cast<osc::osc_bundle_element_size_t>(pkt.bytes.size()));
        osc::ReceivedMessage msg(raw);
        if (std::strcmp(msg.AddressPattern(), AOO_MSG_COMPACT_DATA) != 0)
            return false;
        auto it = msg.ArgumentsBegin();
        saltOut = (it++)->AsInt32();
        seqOut = (it++)->AsInt32();
        if (msg.ArgumentCount() == 4)
            (it++)->AsDouble(); // optional samplerate
        const void* blobData = nullptr;
        osc::osc_bundle_element_size_t blobSize = 0;
        (it++)->AsBlob(blobData, blobSize);
        const auto* bytes = static_cast<const char*>(blobData);
        blobOut.assign(bytes, bytes + blobSize);
        return true;
    } catch (const osc::Exception&) {
        return false;
    }
}

RawPacket makeCompactDataPacket(int32_t salt, int32_t seq, const std::vector<char>& payload)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(AOO_MSG_COMPACT_DATA)
        << salt
        << seq
        << osc::Blob(payload.data(), static_cast<osc::osc_bundle_element_size_t>(payload.size()))
        << osc::EndMessage;
    return {std::vector<char>(msg.Data(), msg.Data() + msg.Size())};
}

RawPacket makeFullDataPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t seq, const std::vector<char>& payload)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s",
                  AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_DATA);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    const auto totalsize = static_cast<int32_t>(payload.size());
    msg << osc::BeginMessage(address)
        << srcId
        << salt
        << seq
        << static_cast<double>(kSampleRate)
        << int32_t{0} // channel onset
        << totalsize
        << int32_t{1} // nframes
        << int32_t{0} // framenum
        << osc::Blob(payload.data(), static_cast<osc::osc_bundle_element_size_t>(payload.size()))
        << osc::EndMessage;
    return {std::vector<char>(msg.Data(), msg.Data() + msg.Size())};
}

RawPacket makePingPacket(int32_t sinkId, int32_t srcId, uint64_t timeTag)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s",
                  AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_PING);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address)
        << srcId
        << osc::TimeTag(timeTag)
        << osc::EndMessage;
    return {std::vector<char>(msg.Data(), msg.Data() + msg.Size())};
}

bool rewriteFormatPacket(const RawPacket& original, int32_t targetSinkId, RawPacket& rewritten)
{
    try {
        osc::ReceivedPacket raw(original.bytes.data(), static_cast<osc::osc_bundle_element_size_t>(original.bytes.size()));
        osc::ReceivedMessage msg(raw);
        auto it = msg.ArgumentsBegin();
        const int32_t srcId = (it++)->AsInt32();
        const int32_t version = (it++)->AsInt32();
        const int32_t salt = (it++)->AsInt32();
        const int32_t nchannels = (it++)->AsInt32();
        const int32_t samplerate = (it++)->AsInt32();
        const int32_t blocksize = (it++)->AsInt32();
        const char* codec = (it++)->AsString();
        const void* settings = nullptr;
        osc::osc_bundle_element_size_t settingsSize = 0;
        (it++)->AsBlob(settings, settingsSize);

        const void* userfmt = nullptr;
        osc::osc_bundle_element_size_t userfmtSize = 0;
        const bool hasUserFmt = msg.ArgumentCount() > 8;
        if (hasUserFmt)
            (it++)->AsBlob(userfmt, userfmtSize);

        char address[128];
        std::snprintf(address, sizeof(address), "%s%s/%d%s",
                      AOO_MSG_DOMAIN, AOO_MSG_SINK, targetSinkId, AOO_MSG_FORMAT);
        char buf[AOO_MAXPACKETSIZE];
        osc::OutboundPacketStream out(buf, sizeof(buf));
        out << osc::BeginMessage(address)
            << srcId << version << salt << nchannels << samplerate << blocksize
            << codec << osc::Blob(settings, settingsSize);
        if (hasUserFmt)
            out << osc::Blob(userfmt, userfmtSize);
        out << osc::EndMessage;
        rewritten.bytes.assign(out.Data(), out.Data() + out.Size());
        return true;
    } catch (const osc::Exception&) {
        return false;
    }
}

// Mirrors Source/SonobusPluginProcessor.cpp:2520-2535 receive dispatch loop.
int32_t dispatchToSinks(const std::vector<aoo::isink*>& sinks,
                        const char* data, int32_t bytes,
                        void* endpoint, aoo_replyfn replyFn,
                        int* handledIndexOut = nullptr)
{
    int32_t type = 0;
    int32_t id = 0;
    if (!aoo_parse_pattern(data, bytes, &type, &id) || type != AOO_TYPE_SINK)
        return 0;

    for (size_t i = 0; i < sinks.size(); ++i) {
        auto* sink = sinks[i];
        if (!sink)
            continue;
        if (id == AOO_ID_NONE) {
            // Compact data message: try sinks in order and stop at first non-zero return.
            if (sink->handle_message(data, bytes, endpoint, replyFn)) {
                if (handledIndexOut)
                    *handledIndexOut = static_cast<int>(i);
                return 1;
            }
            continue;
        }
        int32_t dummyId = 0;
        if (id == AOO_ID_WILDCARD || (sink->get_id(dummyId) && id == dummyId)) {
            const int32_t handled = sink->handle_message(data, bytes, endpoint, replyFn);
            if (handled && handledIndexOut)
                *handledIndexOut = static_cast<int>(i);
            if (id != AOO_ID_WILDCARD)
                return handled;
        }
    }
    return 0;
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

bool runDetachAndRoutingTests()
{
    constexpr int32_t kSink1Id = 10;
    constexpr int32_t kSink2Id = 20;
    constexpr int32_t kSink3Id = 30;
    constexpr float kOldLevel = 0.25f;
    constexpr float kNewLevel = 0.75f;
    constexpr float kReusedLevel = -0.5f;
    constexpr float kThirdLevel = -0.25f;

    const uint64_t startTime = aoo_osctime_get();
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = startTime;

    CaptureEndpoint sinkOut;
    CaptureEndpoint srcOut;

    aoo::isink::pointer sink1(aoo::isink::create(kSink1Id));
    configureSink(*sink1);

    auto oldSource = createCompactPcmSource(1, &srcOut, kSink1Id, &CaptureEndpoint::replyFn);

    // 1. Establish initial stream from oldSource (ID 1, +0.25f) to sink1 (ID 10) with compact /d packets.
    if (!require(sink1->invite_source(&sinkOut, 1, &CaptureEndpoint::replyFn) == 1,
                 "invite oldSource (ID 1) on sink1 failed"))
        return false;
    sink1->send();
    for (const auto& pkt : sinkOut.packets)
        oldSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
    sinkOut.clear();

    oldSource->start();

    RawPacket oldFormatPacket;
    RawPacket oldCompactPacket;
    std::vector<char> oldPayloadBlob;
    int32_t oldSalt = 0;
    int32_t oldLastSeq = 0;
    int oldCompactCount = 0;
    bool gotOldAudio = false;
    std::array<aoo_sample, kBlockSize> out1{};

    for (int block = 0; block < 32; ++block, now += tick) {
        srcOut.clear();
        pumpSourceBlock(*oldSource, kOldLevel, now);
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isAddress("/aoo/sink/10/format") && oldFormatPacket.bytes.empty()) {
                oldFormatPacket = pkt;
                extractFormatSalt(pkt, oldSalt);
            }
            if (pkt.isCompactData()) {
                ++oldCompactCount;
                if (oldCompactPacket.bytes.empty())
                    oldCompactPacket = pkt;
                int32_t parsedSalt = 0;
                extractCompactBlob(pkt, parsedSalt, oldLastSeq, oldPayloadBlob);
            }
            sink1->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &sinkOut, &CaptureEndpoint::replyFn);
        }
        sink1->send();
        for (const auto& pkt : sinkOut.packets)
            oldSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
        sinkOut.clear();

        if (processSinkBlock(*sink1, now, out1) && isSteadyLevel(out1, kOldLevel))
            gotOldAudio = true;
    }

    if (!require(!oldFormatPacket.bytes.empty(), "did not capture oldSource /aoo/sink/10/format packet"))
        return false;
    if (!require(oldCompactCount > 0 && !oldCompactPacket.bytes.empty() && !oldPayloadBlob.empty(),
                 "oldSource did not emit compact /d packets"))
        return false;
    if (!require(gotOldAudio, "sink1 did not receive steady 0.25f audio from oldSource"))
        return false;

    // Peer reconnects from the same endpoint with newSource (ID 2, +0.75f).
    auto newSource = createCompactPcmSource(2, &srcOut, kSink1Id, &CaptureEndpoint::replyFn);

    sinkOut.clear();
    if (!require(sink1->uninvite_source(&sinkOut, 1, &CaptureEndpoint::replyFn) == 1,
                 "uninvite_source(1) on sink1 failed"))
        return false;
    if (!require(sink1->detach_source(&sinkOut, 1) == 1,
                 "detach_source(1) on sink1 failed"))
        return false;
    if (!require(sink1->detach_source(&sinkOut, 999) == 0,
                 "detach_source for unknown ID should return 0"))
        return false;
    if (!require(sink1->invite_source(&sinkOut, 2, &CaptureEndpoint::replyFn) == 1,
                 "invite_source(2) on sink1 failed"))
        return false;

    sink1->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/uninvite"),
                 "detach_source must still emit pending /aoo/src/1/uninvite on send()"))
        return false;
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/2/invite"),
                 "sink1 did not emit /aoo/src/2/invite"))
        return false;
    if (!require(!hasPacketAddress(sinkOut.packets, "/aoo/src/1/format")
                     && !hasPacketAddress(sinkOut.packets, "/aoo/src/1/data")
                     && !hasPacketAddress(sinkOut.packets, "/aoo/src/1/ping"),
                 "sink1 emitted unexpected format/resend/ping for detached ID 1"))
        return false;

    for (const auto& pkt : sinkOut.packets) {
        if (pkt.isAddress("/aoo/src/2/invite"))
            newSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
    }
    sinkOut.clear();

    // Immediately after detach, sink1 must output silence (no stale buffered oldSource audio).
    if (!require(processSinkBlock(*sink1, now, out1) == 0 && isSilent(out1),
                 "detached sink1 still emitted buffered audio from oldSource"))
        return false;
    now += tick;

    // 2. Stale packet rejection on detached descriptor (before oldSource stops).
    srcOut.clear();
    pumpSourceBlock(*oldSource, kOldLevel, now);
    const RawPacket freshStaleCompact = [&] {
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isCompactData())
                return pkt;
        }
        return oldCompactPacket;
    }();
    const RawPacket staleFullData = makeFullDataPacket(kSink1Id, 1, oldSalt, oldLastSeq + 10, oldPayloadBlob);
    const RawPacket stalePing = makePingPacket(kSink1Id, 1, now);

    if (!require(sink1->handle_message(oldCompactPacket.bytes.data(), static_cast<int32_t>(oldCompactPacket.bytes.size()),
                                       &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "sink1 must reject replayed compact /d packet with oldSalt"))
        return false;
    if (!require(sink1->handle_message(freshStaleCompact.bytes.data(), static_cast<int32_t>(freshStaleCompact.bytes.size()),
                                       &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "sink1 must reject fresh compact /d packet from still-running oldSource"))
        return false;
    if (!require(sink1->handle_message(staleFullData.bytes.data(), static_cast<int32_t>(staleFullData.bytes.size()),
                                       &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "sink1 must reject stale /aoo/sink/10/data for detached ID 1"))
        return false;
    if (!require(sink1->handle_message(stalePing.bytes.data(), static_cast<int32_t>(stalePing.bytes.size()),
                                       &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "sink1 must reject stale /aoo/sink/10/ping for detached ID 1"))
        return false;
    if (!require(sink1->handle_message(oldFormatPacket.bytes.data(), static_cast<int32_t>(oldFormatPacket.bytes.size()),
                                       &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "sink1 must reject replayed stale /aoo/sink/10/format with oldSalt"))
        return false;

    sinkOut.clear();
    sink1->send();
    if (!require(!hasAnyAddressPrefix(sinkOut.packets, "/aoo/src/1/"),
                 "sink1 emitted control/resend packet for detached source ID 1 after stale packets"))
        return false;
    if (!require(processSinkBlock(*sink1, now, out1) == 0 && isSilent(out1),
                 "stale packets resurrected audio on detached sink1"))
        return false;
    oldSource->stop();
    now += tick;

    // 3(a). ID-reuse routing across two peer channels [sink1, sink2] on the same endpoint.
    aoo::isink::pointer sink2(aoo::isink::create(kSink2Id));
    configureSink(*sink2);
    auto reusedSource = createCompactPcmSource(1, &srcOut, kSink2Id, &CaptureEndpoint::replyFn);

    sinkOut.clear();
    sink2->invite_source(&sinkOut, 1, &CaptureEndpoint::replyFn);
    sink2->send();
    for (const auto& pkt : sinkOut.packets)
        reusedSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
    sinkOut.clear();

    newSource->start();
    reusedSource->start();

    std::vector<aoo::isink*> pair12{sink1.get(), sink2.get()};
    int newCompactCount = 0;
    int reusedCompactCount = 0;
    int reusedStolenBySink1 = 0;
    bool sink1Steady = false;
    bool sink2Steady = false;
    int32_t newSalt = 0;
    std::array<aoo_sample, kBlockSize> out2{};

    for (int block = 0; block < 32; ++block, now += tick) {
        srcOut.clear();
        pumpSourceBlock(*newSource, kNewLevel, now);
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isAddress("/aoo/sink/10/format") && newSalt == 0)
                extractFormatSalt(pkt, newSalt);
            if (pkt.isCompactData())
                ++newCompactCount;
            int handledBy = -1;
            const int32_t handled = dispatchToSinks(pair12, pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                                    &sinkOut, &CaptureEndpoint::replyFn, &handledBy);
            if (pkt.isCompactData() && (!handled || handledBy != 0))
                return require(false, "newSource compact packet did not route to sink1");
        }

        srcOut.clear();
        pumpSourceBlock(*reusedSource, kReusedLevel, now);
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isCompactData()) {
                ++reusedCompactCount;
                if (sink1->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                          &sinkOut, &CaptureEndpoint::replyFn) != 0) {
                    ++reusedStolenBySink1;
                }
                int handledBy = -1;
                const int32_t handled = dispatchToSinks(pair12, pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                                        &sinkOut, &CaptureEndpoint::replyFn, &handledBy);
                if (!handled || handledBy != 1)
                    return require(false, "reusedSource compact packet did not route to sink2");
            } else {
                dispatchToSinks(pair12, pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                &sinkOut, &CaptureEndpoint::replyFn);
            }
        }

        sinkOut.clear();
        sink1->send();
        for (const auto& pkt : sinkOut.packets) {
            if (hasAnyAddressPrefix({pkt}, "/aoo/src/1/"))
                return require(false, "sink1 unexpectedly addressed source ID 1 during active ID 2 stream");
            newSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
        }
        sinkOut.clear();
        sink2->send();
        for (const auto& pkt : sinkOut.packets)
            reusedSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
        sinkOut.clear();

        if (processSinkBlock(*sink1, now, out1)) {
            if (std::any_of(out1.begin(), out1.end(), [](aoo_sample s) { return s < -0.01f; }))
                return require(false, "sink1 audio was contaminated by reusedSource negative audio");
            if (isSteadyLevel(out1, kNewLevel))
                sink1Steady = true;
        }
        if (processSinkBlock(*sink2, now, out2) && isSteadyLevel(out2, kReusedLevel))
            sink2Steady = true;
    }

    if (!require(newCompactCount > 0 && reusedCompactCount > 0,
                 "expected compact /d packets from both newSource and reusedSource"))
        return false;
    if (!require(reusedStolenBySink1 == 0,
                 "sink1 stole compact /d packets belonging to reusedSource on sink2"))
        return false;
    if (!require(sink1Steady, "sink1 did not output clean steady +0.75f from newSource"))
        return false;
    if (!require(sink2Steady, "sink2 did not output clean steady -0.5f from reusedSource"))
        return false;

    // 3(b). Exact oldSalt collision across [sink1, sink3] on the same endpoint.
    aoo::isink::pointer sink3(aoo::isink::create(kSink3Id));
    configureSink(*sink3);
    sink3->invite_source(&sinkOut, 1, &CaptureEndpoint::replyFn);
    sink3->send();
    sinkOut.clear();

    RawPacket sink3SameSaltFormat;
    if (!require(rewriteFormatPacket(oldFormatPacket, kSink3Id, sink3SameSaltFormat),
                 "failed to rewrite oldSource format packet for sink3"))
        return false;

    std::vector<aoo::isink*> pair13{sink1.get(), sink3.get()};
    int fmtHandledBy = -1;
    if (!require(dispatchToSinks(pair13, sink3SameSaltFormat.bytes.data(),
                                 static_cast<int32_t>(sink3SameSaltFormat.bytes.size()),
                                 &sinkOut, &CaptureEndpoint::replyFn, &fmtHandledBy) == 1
                     && fmtHandledBy == 1,
                 "sink3 failed to accept format packet carrying exact oldSalt"))
        return false;

    bool sink1PureAfterCollision = true;
    bool sink3GotExactOldSaltAudio = false;
    std::array<aoo_sample, kBlockSize> out3{};
    for (int block = 0; block < 32; ++block, now += tick) {
        // Feed newSource (+0.75f) for sink1.
        srcOut.clear();
        pumpSourceBlock(*newSource, kNewLevel, now);
        for (const auto& pkt : srcOut.packets) {
            dispatchToSinks(pair13, pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                            &sinkOut, &CaptureEndpoint::replyFn);
        }

        // Feed compact packets carrying exact oldSalt (level +0.25f) through [sink1, sink3] in order.
        const RawPacket sameSaltCompact = makeCompactDataPacket(oldSalt, block, oldPayloadBlob);
        int handledBy = -1;
        const int32_t handled = dispatchToSinks(pair13, sameSaltCompact.bytes.data(),
                                                static_cast<int32_t>(sameSaltCompact.bytes.size()),
                                                &sinkOut, &CaptureEndpoint::replyFn, &handledBy);
        if (!require(handled == 1 && handledBy == 1,
                     "sink1 stole compact packet carrying detached oldSalt instead of routing to sink3"))
            return false;

        if (processSinkBlock(*sink1, now, out1) && !isSteadyLevel(out1, kNewLevel))
            sink1PureAfterCollision = false;
        if (processSinkBlock(*sink3, now, out3) && isSteadyLevel(out3, kOldLevel))
            sink3GotExactOldSaltAudio = true;
    }

    if (!require(sink1PureAfterCollision,
                 "sink1 output was contaminated during exact oldSalt collision test"))
        return false;
    if (!require(sink3GotExactOldSaltAudio,
                 "sink3 did not receive steady +0.25f audio using exact oldSalt"))
        return false;

    // 4. Same-peer re-attachment when ID 1 is legitimately reused later (1 -> 2 -> 1).
    sinkOut.clear();
    if (!require(sink1->uninvite_source(&sinkOut, 2, &CaptureEndpoint::replyFn) == 1,
                 "uninvite_source(2) on sink1 failed"))
        return false;
    if (!require(sink1->detach_source(&sinkOut, 2) == 1,
                 "detach_source(2) on sink1 failed"))
        return false;
    if (!require(sink1->invite_source(&sinkOut, 1, &CaptureEndpoint::replyFn) == 1,
                 "re-invite source ID 1 on sink1 failed"))
        return false;

    sink1->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/2/uninvite"),
                 "sink1 did not emit /aoo/src/2/uninvite during 1->2->1 transition"))
        return false;
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/invite"),
                 "sink1 did not emit /aoo/src/1/invite during 1->2->1 transition"))
        return false;
    sinkOut.clear();

    // Verify stale packet from detached ID 2 is now rejected.
    srcOut.clear();
    pumpSourceBlock(*newSource, kNewLevel, now);
    for (const auto& pkt : srcOut.packets) {
        if (!require(sink1->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                           &sinkOut, &CaptureEndpoint::replyFn) == 0,
                     "sink1 did not reject stale packet from detached ID 2"))
            return false;
    }
    newSource->stop();

    auto thirdSource = createCompactPcmSource(1, &srcOut, kSink1Id, &CaptureEndpoint::replyFn);
    thirdSource->start();

    int32_t thirdSalt = 0;
    bool sink1ReattachedToId1 = false;
    for (int block = 0; block < 32; ++block, now += tick) {
        srcOut.clear();
        pumpSourceBlock(*thirdSource, kThirdLevel, now);
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isAddress("/aoo/sink/10/format") && thirdSalt == 0)
                extractFormatSalt(pkt, thirdSalt);
            sink1->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                  &sinkOut, &CaptureEndpoint::replyFn);
        }
        sinkOut.clear();
        sink1->send();
        for (const auto& pkt : sinkOut.packets)
            thirdSource->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                                        &srcOut, &CaptureEndpoint::replyFn);
        sinkOut.clear();

        if (processSinkBlock(*sink1, now, out1) && isSteadyLevel(out1, kThirdLevel))
            sink1ReattachedToId1 = true;
    }

    if (!require(thirdSalt != 0 && thirdSalt != oldSalt,
                 "expected fresh salt distinct from oldSalt on re-attached ID 1"))
        return false;
    if (!require(sink1ReattachedToId1,
                 "sink1 did not cleanly receive -0.25f audio after 1->2->1 re-attachment"))
        return false;

    return true;
}

bool runDetachAllTest()
{
    constexpr int32_t kSinkId = 40;
    constexpr float kLevelA = 0.30f;
    constexpr float kLevelB = 0.20f;
    constexpr float kSumLevel = kLevelA + kLevelB;

    const uint64_t startTime = aoo_osctime_get();
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = startTime;

    CaptureEndpoint epA;
    CaptureEndpoint epB;
    CaptureEndpoint srcOutA;
    CaptureEndpoint srcOutB;

    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    configureSink(*sink);

    auto srcA = createCompactPcmSource(5, &srcOutA, kSinkId, &CaptureEndpoint::replyFn);
    auto srcB = createCompactPcmSource(6, &srcOutB, kSinkId, &CaptureEndpoint::replyFn);

    sink->invite_source(&epA, 5, &CaptureEndpoint::replyFn);
    sink->invite_source(&epB, 6, &CaptureEndpoint::replyFn);
    sink->send();
    for (const auto& pkt : epA.packets)
        srcA->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOutA, &CaptureEndpoint::replyFn);
    for (const auto& pkt : epB.packets)
        srcB->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOutB, &CaptureEndpoint::replyFn);
    epA.clear();
    epB.clear();

    srcA->start();
    srcB->start();

    RawPacket fmtA, fmtB, compactA, compactB;
    std::vector<char> blobA, blobB;
    int32_t saltA = 0, saltB = 0, seqA = 0, seqB = 0;
    bool gotMixedAudio = false;
    std::array<aoo_sample, kBlockSize> out{};

    for (int block = 0; block < 32; ++block, now += tick) {
        srcOutA.clear();
        pumpSourceBlock(*srcA, kLevelA, now);
        for (const auto& pkt : srcOutA.packets) {
            if (pkt.isAddress("/aoo/sink/40/format") && fmtA.bytes.empty()) {
                fmtA = pkt;
                extractFormatSalt(pkt, saltA);
            }
            if (pkt.isCompactData() && compactA.bytes.empty()) {
                compactA = pkt;
                int32_t s = 0;
                extractCompactBlob(pkt, s, seqA, blobA);
            }
            sink->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &epA, &CaptureEndpoint::replyFn);
        }

        srcOutB.clear();
        pumpSourceBlock(*srcB, kLevelB, now);
        for (const auto& pkt : srcOutB.packets) {
            if (pkt.isAddress("/aoo/sink/40/format") && fmtB.bytes.empty()) {
                fmtB = pkt;
                extractFormatSalt(pkt, saltB);
            }
            if (pkt.isCompactData() && compactB.bytes.empty()) {
                compactB = pkt;
                int32_t s = 0;
                extractCompactBlob(pkt, s, seqB, blobB);
            }
            sink->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &epB, &CaptureEndpoint::replyFn);
        }

        sink->send();
        for (const auto& pkt : epA.packets)
            srcA->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOutA, &CaptureEndpoint::replyFn);
        for (const auto& pkt : epB.packets)
            srcB->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOutB, &CaptureEndpoint::replyFn);
        epA.clear();
        epB.clear();

        if (processSinkBlock(*sink, now, out) && isSteadyLevel(out, kSumLevel))
            gotMixedAudio = true;
    }

    if (!require(gotMixedAudio && !fmtA.bytes.empty() && !fmtB.bytes.empty()
                     && !compactA.bytes.empty() && !compactB.bytes.empty(),
                 "detach_all test did not establish active compact audio from both sources"))
        return false;

    epA.clear();
    epB.clear();
    if (!require(sink->uninvite_all() == 1, "uninvite_all() failed"))
        return false;
    if (!require(sink->detach_all() == 1, "detach_all() failed"))
        return false;
    sink->send();

    if (!require(hasPacketAddress(epA.packets, "/aoo/src/5/uninvite"),
                 "detach_all did not preserve pending /aoo/src/5/uninvite"))
        return false;
    if (!require(hasPacketAddress(epB.packets, "/aoo/src/6/uninvite"),
                 "detach_all did not preserve pending /aoo/src/6/uninvite"))
        return false;

    if (!require(processSinkBlock(*sink, now, out) == 0 && isSilent(out),
                 "sink still emitted audio after detach_all()"))
        return false;

    const RawPacket fullA = makeFullDataPacket(kSinkId, 5, saltA, seqA + 100, blobA);
    const RawPacket fullB = makeFullDataPacket(kSinkId, 6, saltB, seqB + 100, blobB);
    const RawPacket pingA = makePingPacket(kSinkId, 5, now);
    const RawPacket pingB = makePingPacket(kSinkId, 6, now);

    const std::vector<std::pair<CaptureEndpoint*, RawPacket>> rejected = {
        {&epA, compactA}, {&epA, fullA}, {&epA, pingA}, {&epA, fmtA},
        {&epB, compactB}, {&epB, fullB}, {&epB, pingB}, {&epB, fmtB},
    };
    for (const auto& entry : rejected) {
        if (!require(sink->handle_message(entry.second.bytes.data(), static_cast<int32_t>(entry.second.bytes.size()),
                                          entry.first, &CaptureEndpoint::replyFn) == 0,
                     "sink accepted stale packet after detach_all()"))
            return false;
    }

    epA.clear();
    epB.clear();
    sink->send();
    if (!require(epA.packets.empty() && epB.packets.empty(),
                 "sink emitted unexpected packets after detach_all()"))
        return false;
    if (!require(processSinkBlock(*sink, now + tick, out) == 0 && isSilent(out),
                 "sink emitted audio after stale packets following detach_all()"))
        return false;

    // Verify C API wrappers link and behave identically.
    aoo_sink* cSink = aoo_sink_new(50);
    if (!require(cSink != nullptr, "aoo_sink_new failed"))
        return false;
    aoo_sink_setup(cSink, kSampleRate, kBlockSize, kChannels);
    aoo_sink_invite_source(cSink, &epA, 7, &CaptureEndpoint::replyFn);
    if (!require(aoo_sink_detach_source(cSink, &epA, 7) == 1, "aoo_sink_detach_source failed")) {
        aoo_sink_free(cSink);
        return false;
    }
    aoo_sink_invite_source(cSink, &epB, 8, &CaptureEndpoint::replyFn);
    if (!require(aoo_sink_detach_all(cSink) == 1, "aoo_sink_detach_all failed")) {
        aoo_sink_free(cSink);
        return false;
    }
    aoo_sink_free(cSink);

    return true;
}

} // namespace

int main()
{
    aoo_initialize();

    if (!runDetachAndRoutingTests())
        return 1;
    if (!runDetachAllTest())
        return 1;

    std::cout << "PASS: aoo_sink_detach_test\n";
    return 0;
}
