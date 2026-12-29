#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64;
constexpr int32_t kChannels = 1;
constexpr int32_t kBufferSizeMs = 20;
constexpr int32_t kPacketSize = 1024;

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

void configureSink(aoo::isink& sink)
{
    int32_t compactFlags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    sink.setup(kSampleRate, kBlockSize, kChannels);
    sink.set_buffersize(kBufferSizeMs);
    sink.set_dynamic_resampling(0);
    sink.set_resend_interval(1);
    sink.set_resend_limit(4);
    sink.set_option(aoo_opt_protocol_flags, &compactFlags, sizeof(compactFlags));
}

aoo::isource::pointer createCompactPcmSource(int32_t sourceId, void* sinkEndpoint, int32_t sinkId, aoo_replyfn toSink)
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
            (it++)->AsDouble();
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
        << int32_t{0}
        << totalsize
        << int32_t{1}
        << int32_t{0}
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

bool runSinkNeedsSendTests()
{
    constexpr int32_t kSinkId = 10;
    constexpr int32_t kSourceId = 1;

    const uint64_t startTime = aoo_osctime_get();
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = startTime;

    CaptureEndpoint sinkOut;
    CaptureEndpoint srcOut;

    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    configureSink(*sink);

    if (!require(sink->needs_send() == 0, "fresh sink must report needs_send() == 0"))
        return false;

    auto source = createCompactPcmSource(kSourceId, &srcOut, kSinkId, &CaptureEndpoint::replyFn);

    // 1. invite_source queues an invite -> needs_send() true until send() drains it.
    if (!require(sink->invite_source(&sinkOut, kSourceId, &CaptureEndpoint::replyFn) == 1,
                 "invite_source failed"))
        return false;
    if (!require(sink->needs_send() == 1, "needs_send() must be 1 after invite_source"))
        return false;
    sink->send();
    if (!require(sink->needs_send() == 0, "needs_send() must return to 0 after send() drains invite"))
        return false;
    for (const auto& pkt : sinkOut.packets)
        source->handle_message(pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()), &srcOut, &CaptureEndpoint::replyFn);
    sinkOut.clear();

    source->start();

    // 2. Establish stream and verify steady-state in-order compact audio packets leave needs_send() == 0.
    int32_t activeSalt = 0;
    int32_t lastSeq = -1;
    std::vector<char> payloadBlob;
    int steadyCompactPackets = 0;
    std::array<aoo_sample, kBlockSize> out{};

    for (int block = 0; block < 32; ++block, now += tick) {
        srcOut.clear();
        pumpSourceBlock(*source, 0.25f, now);
        for (const auto& pkt : srcOut.packets) {
            if (pkt.isAddress("/aoo/sink/10/format") && activeSalt == 0)
                extractFormatSalt(pkt, activeSalt);
            if (pkt.isCompactData()) {
                int32_t parsedSalt = 0;
                extractCompactBlob(pkt, parsedSalt, lastSeq, payloadBlob);
                ++steadyCompactPackets;
            }
            const int32_t handled = sink->handle_message(
                pkt.bytes.data(), static_cast<int32_t>(pkt.bytes.size()),
                &sinkOut, &CaptureEndpoint::replyFn);
            if (!require(handled == 1, "expected in-order format/compact packet to be handled"))
                return false;
            if (!require(sink->needs_send() == 0,
                         "in-order format/audio packet must leave sink->needs_send() == 0"))
                return false;
        }
        processSinkBlock(*sink, now, out);
    }

    if (!require(activeSalt != 0 && steadyCompactPackets >= 24 && !payloadBlob.empty(),
                 "did not observe steady-state compact audio stream"))
        return false;

    // 3. Steady-state in-order full /data packets also leave needs_send() == 0.
    for (int i = 1; i <= 4; ++i) {
        ++lastSeq;
        const RawPacket fullInOrder = makeFullDataPacket(kSinkId, kSourceId, activeSalt, lastSeq, payloadBlob);
        if (!require(sink->handle_message(fullInOrder.bytes.data(), static_cast<int32_t>(fullInOrder.bytes.size()),
                                          &sinkOut, &CaptureEndpoint::replyFn) == 1,
                     "in-order full /data packet must be handled"))
            return false;
        if (!require(sink->needs_send() == 0,
                     "in-order full /data packet must leave needs_send() == 0"))
            return false;
        processSinkBlock(*sink, now, out);
        now += tick;
    }

    // 4. Salt mismatch on /data queues a format request -> needs_send() == 1 even when handle_message() returns 0.
    const RawPacket wrongSaltPkt = makeFullDataPacket(kSinkId, kSourceId, activeSalt + 12345, lastSeq + 1, payloadBlob);
    if (!require(sink->handle_message(wrongSaltPkt.bytes.data(), static_cast<int32_t>(wrongSaltPkt.bytes.size()),
                                      &sinkOut, &CaptureEndpoint::replyFn) == 0,
                 "salt mismatch packet should return 0 from handle_message"))
        return false;
    if (!require(sink->needs_send() == 1,
                 "salt mismatch must set needs_send() == 1 for pending format request"))
        return false;
    sinkOut.clear();
    sink->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/format"),
                 "send() after salt mismatch must emit /aoo/src/1/format"))
        return false;
    if (!require(sink->needs_send() == 0,
                 "needs_send() must return to 0 after draining format request"))
        return false;

    // 5. Missing sequence numbers queue resend requests in resendqueue_ -> needs_send() == 1.
    // Skip sequence (lastSeq + 1) and deliver 3 subsequent blocks so blockqueue_ reaches check threshold.
    const int32_t missingSeq = lastSeq + 1;
    for (int offset = 1; offset <= 3; ++offset) {
        const RawPacket afterGap = makeFullDataPacket(kSinkId, kSourceId, activeSalt, missingSeq + offset, payloadBlob);
        if (!require(sink->handle_message(afterGap.bytes.data(), static_cast<int32_t>(afterGap.bytes.size()),
                                          &sinkOut, &CaptureEndpoint::replyFn) == 1,
                     "post-gap packet must be handled"))
            return false;
    }
    if (!require(sink->needs_send() == 1,
                 "missing sequence numbers must set needs_send() == 1 for resendqueue_"))
        return false;
    sinkOut.clear();
    sink->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/data"),
                 "send() after missing sequence numbers must emit /aoo/src/1/data resend request"))
        return false;
    if (!require(sink->needs_send() == 0,
                 "needs_send() must return to 0 after draining resendqueue_"))
        return false;

    // 6. AOO_MSG_PING sets needs_send() == 1 on an active stream.
    const RawPacket pingPkt = makePingPacket(kSinkId, kSourceId, now);
    if (!require(sink->handle_message(pingPkt.bytes.data(), static_cast<int32_t>(pingPkt.bytes.size()),
                                      &sinkOut, &CaptureEndpoint::replyFn) == 1,
                 "ping packet on active stream must be handled"))
        return false;
    if (!require(sink->needs_send() == 1,
                 "AOO_MSG_PING must set needs_send() == 1"))
        return false;
    sinkOut.clear();
    sink->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/ping"),
                 "send() after AOO_MSG_PING must emit /aoo/src/1/ping"))
        return false;
    if (!require(sink->needs_send() == 0,
                 "needs_send() must return to 0 after draining ping reply"))
        return false;

    // 7. Codec change request sets needs_send() == 1.
    aoo_format_pcm codecReq{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
    if (!require(sink->request_source_codec_change(&sinkOut, kSourceId, codecReq.header) == 1,
                 "request_source_codec_change failed"))
        return false;
    if (!require(sink->needs_send() == 1,
                 "request_source_codec_change must set needs_send() == 1"))
        return false;
    sinkOut.clear();
    sink->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/codecchange"),
                 "send() after codec change request must emit /aoo/src/1/codecchange"))
        return false;
    if (!require(sink->needs_send() == 0,
                 "needs_send() must return to 0 after draining codec change request"))
        return false;

    // 8. Uninvite + detach preserves pending uninvite in needs_send() == 1.
    if (!require(sink->uninvite_source(&sinkOut, kSourceId, &CaptureEndpoint::replyFn) == 1,
                 "uninvite_source failed"))
        return false;
    if (!require(sink->detach_source(&sinkOut, kSourceId) == 1,
                 "detach_source failed"))
        return false;
    if (!require(sink->needs_send() == 1,
                 "detached source with pending uninvite must still report needs_send() == 1"))
        return false;
    sinkOut.clear();
    sink->send();
    if (!require(hasPacketAddress(sinkOut.packets, "/aoo/src/1/uninvite"),
                 "send() after uninvite+detach must emit /aoo/src/1/uninvite"))
        return false;
    if (!require(sink->needs_send() == 0,
                 "needs_send() must return to 0 after draining detached uninvite"))
        return false;

    return true;
}

bool runDoReceiveDataRegressionGuard()
{
    const auto repoRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    const auto networkPath = repoRoot / "Source" / "SonobusPluginProcessorNetwork.cpp";
    std::ifstream in(networkPath);
    if (!require(in.is_open(), "unable to open Source/SonobusPluginProcessorNetwork.cpp for regression guard"))
        return false;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();

    const auto start = content.find("void SonobusAudioProcessor::doReceiveData()");
    const auto end = content.find("int32_t SonobusAudioProcessor::sendPeerMessage(", start);
    if (!require(start != std::string::npos && end != std::string::npos && end > start,
                 "failed to locate SonobusAudioProcessor::doReceiveData()"))
        return false;

    const std::string body = content.substr(start, end - start);
    if (!require(body.find("oursink->needs_send()") != std::string::npos,
                 "doReceiveData() must gate sink wakeups on oursink->needs_send()"))
        return false;
    if (!require(body.find("echosink->needs_send()") != std::string::npos,
                 "doReceiveData() must gate echo sink wakeups on echosink->needs_send()"))
        return false;
    if (!require(body.find("latencysink->needs_send()") != std::string::npos,
                 "doReceiveData() must gate latency sink wakeups on latencysink->needs_send()"))
        return false;
    if (!require(body.find("if (shouldNotifySend)") != std::string::npos,
                 "doReceiveData() must only call notifySendThread() conditionally"))
        return false;

    return true;
}

} // namespace

int main()
{
    aoo_initialize();
    const bool ok = runSinkNeedsSendTests() && runDoReceiveDataRegressionGuard();
    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: aoo_sink_needs_send_test\n";
    return 0;
}
