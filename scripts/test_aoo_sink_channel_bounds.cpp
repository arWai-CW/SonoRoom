#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "oscpack/osc/OscOutboundPacketStream.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace
{

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64;
constexpr int32_t kSinkId = 1;
constexpr int32_t kSourceId = 1;
constexpr int32_t kSalt = 42;
constexpr float kTolerance = 1e-4f;

int32_t dummyReply(void*, const char*, int32_t)
{
    return 1;
}

bool require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }
    return true;
}

std::vector<char> makeFormatPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t nchannels, int32_t samplerate,
                                   int32_t blocksize)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_FORMAT);

    // PCM codec settings blob: 4-byte big-endian bitdepth (AOO_PCM_FLOAT32 = 2)
    std::array<char, 4> pcmSettings{};
    const int32_t bitdepth = AOO_PCM_FLOAT32;
    pcmSettings[0] = static_cast<char>((bitdepth >> 24) & 0xff);
    pcmSettings[1] = static_cast<char>((bitdepth >> 16) & 0xff);
    pcmSettings[2] = static_cast<char>((bitdepth >> 8) & 0xff);
    pcmSettings[3] = static_cast<char>(bitdepth & 0xff);

    const int32_t version =
        static_cast<int32_t>((uint32_t{AOO_VERSION_MAJOR} << 24) | (uint32_t{AOO_VERSION_MINOR} << 16) |
                             (uint32_t{AOO_VERSION_BUGFIX} << 8));
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << srcId << version << salt << nchannels << samplerate << blocksize
        << AOO_CODEC_PCM
        << osc::Blob(pcmSettings.data(), static_cast<osc::osc_bundle_element_size_t>(pcmSettings.size()))
        << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

std::vector<char> makeDataPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t seq, double samplerate,
                                 int32_t channelOnset, const std::vector<char>& payload)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_DATA);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    const auto totalBytes = static_cast<int32_t>(payload.size());
    msg << osc::BeginMessage(address) << srcId << salt << seq << samplerate << channelOnset << totalBytes
        << int32_t{1} // nframes
        << int32_t{0} // framenum
        << osc::Blob(payload.data(), static_cast<osc::osc_bundle_element_size_t>(payload.size())) << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

// Encodes interleaved float32 samples into big-endian AOO PCM_FLOAT32 payload bytes.
std::vector<char> makePcmFloat32Payload(int32_t blocksize, const std::vector<float>& channelValues)
{
    const auto nchannels = static_cast<int32_t>(channelValues.size());
    std::vector<char> bytes(static_cast<size_t>(blocksize) * static_cast<size_t>(nchannels) * 4u, 0);
    size_t pos = 0;
    for (int32_t frame = 0; frame < blocksize; ++frame) {
        for (int32_t ch = 0; ch < nchannels; ++ch) {
            uint32_t bits = 0;
            const float val = channelValues[static_cast<size_t>(ch)];
            std::memcpy(&bits, &val, sizeof(bits));
            bytes[pos++] = static_cast<char>((bits >> 24) & 0xff);
            bytes[pos++] = static_cast<char>((bits >> 16) & 0xff);
            bytes[pos++] = static_cast<char>((bits >> 8) & 0xff);
            bytes[pos++] = static_cast<char>(bits & 0xff);
        }
    }
    return bytes;
}

bool isSteady(const std::vector<aoo_sample>& buf, float expected)
{
    return std::all_of(buf.begin(), buf.end(),
                       [expected](aoo_sample s) { return std::fabs(static_cast<float>(s) - expected) <= kTolerance; });
}

bool isSilent(const std::vector<aoo_sample>& buf)
{
    return std::all_of(buf.begin(), buf.end(), [](aoo_sample s) { return std::fabs(static_cast<float>(s)) <= 1e-6f; });
}

void processSink(aoo::isink& sink, int32_t sinkChannels, uint64_t timestamp,
                 std::vector<std::vector<aoo_sample>>& outputs)
{
    outputs.assign(static_cast<size_t>(sinkChannels), std::vector<aoo_sample>(kBlockSize, 0.0f));
    std::vector<aoo_sample*> ptrs(static_cast<size_t>(sinkChannels));
    for (int32_t ch = 0; ch < sinkChannels; ++ch)
        ptrs[static_cast<size_t>(ch)] = outputs[static_cast<size_t>(ch)].data();
    sink.process(ptrs.data(), kBlockSize, timestamp);
}

// 1. Regression test for INT32_MAX channel offset overflow (CWE-190 / CWE-787).
bool testInt32MaxChannelOffsetRejected()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, 2);
    sink->set_buffersize(10);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;
    const auto fmtPkt = makeFormatPacket(kSinkId, kSourceId, kSalt, 4, kSampleRate, kBlockSize);
    if (!require(sink->handle_message(fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &endpointToken, dummyReply) ==
                     1,
                 "format packet for 4-channel source should be accepted"))
        return false;

    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;

    // Drain prefilled silent blocks so subsequent packets enter audioqueue_/infoqueue_.
    for (int i = 0; i < 8; ++i, now += tick)
        processSink(*sink, 2, now, outs);

    const auto payload = makePcmFloat32Payload(kBlockSize, {0.25f, 0.5f, 0.75f, -0.25f});
    const auto badPkt = makeDataPacket(kSinkId, kSourceId, kSalt, 0, static_cast<double>(kSampleRate),
                                       std::numeric_limits<int32_t>::max(), payload);

    if (!require(sink->handle_message(badPkt.data(), static_cast<int32_t>(badPkt.size()), &endpointToken, dummyReply) ==
                     0,
                 "data packet with channel = INT32_MAX must be rejected"))
        return false;

    for (int i = 0; i < 8; ++i, now += tick) {
        processSink(*sink, 2, now, outs);
        if (!require(isSilent(outs[0]) && isSilent(outs[1]),
                     "sink output must remain silent after rejecting INT32_MAX channel packet"))
            return false;
    }

    return true;
}

// 2. Boundary rejection for d.channel == s.nchannels() and INT32_MAX - 1.
bool testOutOfRangeChannelOffsetsRejected()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, 2);
    sink->set_buffersize(10);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;
    const auto fmtPkt = makeFormatPacket(kSinkId, kSourceId, kSalt, 4, kSampleRate, kBlockSize);
    if (!require(sink->handle_message(fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &endpointToken, dummyReply) ==
                     1,
                 "format packet should be accepted"))
        return false;

    const auto payload = makePcmFloat32Payload(kBlockSize, {0.4f, -0.4f, 0.2f, -0.2f});
    const int32_t invalidChannels[] = {2, 3, std::numeric_limits<int32_t>::max() - 1};
    int32_t seq = 0;
    for (int32_t ch : invalidChannels) {
        const auto pkt =
            makeDataPacket(kSinkId, kSourceId, kSalt, seq++, static_cast<double>(kSampleRate), ch, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         0,
                     "data packet with channel >= sink nchannels must be rejected"))
            return false;
    }

    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;
    for (int i = 0; i < 8; ++i, now += tick) {
        processSink(*sink, 2, now, outs);
        if (!require(isSilent(outs[0]) && isSilent(outs[1]),
                     "sink output must remain silent after rejecting out-of-range channel packets"))
            return false;
    }

    return true;
}

// 3. Normal stereo mixing and 4-channel source into 2-channel sink (excess channels ignored).
bool testMultiChannelSourceIntoStereoSink()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, 2);
    sink->set_buffersize(10);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;
    const auto fmtPkt = makeFormatPacket(kSinkId, kSourceId, kSalt, 4, kSampleRate, kBlockSize);
    if (!require(sink->handle_message(fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &endpointToken, dummyReply) ==
                     1,
                 "format packet for 4-channel source should be accepted"))
        return false;

    const auto payload = makePcmFloat32Payload(kBlockSize, {0.25f, -0.5f, 0.9f, -0.9f});
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;

    bool gotChannel0And1 = false;
    for (int seq = 0; seq < 24; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), 0, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "valid 4-channel packet at channel 0 should be accepted"))
            return false;
        processSink(*sink, 2, now, outs);
        if (isSteady(outs[0], 0.25f) && isSteady(outs[1], -0.5f))
            gotChannel0And1 = true;
    }
    if (!require(gotChannel0And1, "4-channel source at offset 0 should mix ch0/ch1 into stereo sink"))
        return false;

    // Now route at channel offset 1: only source ch0 (+0.25f) should land in sink ch1; sink ch0 must be silent.
    bool gotOffset1 = false;
    for (int seq = 24; seq < 48; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), 1, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "valid 4-channel packet at channel 1 should be accepted"))
            return false;
        processSink(*sink, 2, now, outs);
        if (isSilent(outs[0]) && isSteady(outs[1], 0.25f))
            gotOffset1 = true;
    }
    if (!require(gotOffset1, "4-channel source at offset 1 should mix ch0 into sink ch1 and leave ch0 silent"))
        return false;

    return true;
}

// 4. Negative channel (-1) preserves current valid channel offset, and sink channel shrink resets safely.
bool testNegativeChannelReuseAndSinkShrink()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, 2);
    sink->set_buffersize(10);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;
    const auto fmtPkt = makeFormatPacket(kSinkId, kSourceId, kSalt, 1, kSampleRate, kBlockSize);
    if (!require(sink->handle_message(fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &endpointToken, dummyReply) ==
                     1,
                 "format packet for mono source should be accepted"))
        return false;

    const auto payload = makePcmFloat32Payload(kBlockSize, {0.6f});
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;

    // Set channel offset to 1, then switch to -1 and verify channel 1 is retained.
    bool gotChannel1 = false;
    for (int seq = 0; seq < 20; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), 1, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "mono packet at channel 1 should be accepted"))
            return false;
        processSink(*sink, 2, now, outs);
        if (isSilent(outs[0]) && isSteady(outs[1], 0.6f))
            gotChannel1 = true;
    }
    if (!require(gotChannel1, "mono source at channel 1 should render on sink ch1"))
        return false;

    bool keptChannel1WithNeg1 = false;
    for (int seq = 20; seq < 40; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), -1, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "mono packet with channel = -1 should be accepted"))
            return false;
        processSink(*sink, 2, now, outs);
        if (isSilent(outs[0]) && isSteady(outs[1], 0.6f))
            keptChannel1WithNeg1 = true;
    }
    if (!require(keptChannel1WithNeg1, "channel = -1 should continue routing audio to channel 1"))
        return false;

    // Shrink sink from 2 channels to 1 channel.
    sink->setup(kSampleRate, kBlockSize, 1);

    // Channel 1 must now be rejected.
    const auto rejectedAfterShrink =
        makeDataPacket(kSinkId, kSourceId, kSalt, 40, static_cast<double>(kSampleRate), 1, payload);
    if (!require(sink->handle_message(rejectedAfterShrink.data(), static_cast<int32_t>(rejectedAfterShrink.size()),
                                      &endpointToken, dummyReply) == 0,
                 "channel 1 must be rejected after sink shrinks to 1 channel"))
        return false;

    // Channel -1 must safely route to channel 0 after setup() reset.
    bool gotChannel0AfterShrink = false;
    for (int seq = 41; seq < 65; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), -1, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "channel = -1 should be accepted after sink shrinks to 1 channel"))
            return false;
        processSink(*sink, 1, now, outs);
        if (isSteady(outs[0], 0.6f))
            gotChannel0AfterShrink = true;
    }
    if (!require(gotChannel0AfterShrink, "channel = -1 should safely route to ch0 after sink shrink"))
        return false;

    return true;
}

} // namespace

int main()
{
    aoo_initialize();

    if (!testInt32MaxChannelOffsetRejected())
        return 1;
    if (!testOutOfRangeChannelOffsetsRejected())
        return 1;
    if (!testMultiChannelSourceIntoStereoSink())
        return 1;
    if (!testNegativeChannelReuseAndSinkShrink())
        return 1;

    std::cout << "PASS: test_aoo_sink_channel_bounds\n";
    return 0;
}
