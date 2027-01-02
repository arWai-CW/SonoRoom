// Regression tests for AOO format/buffer bounds and stack-safe snapshot handling:
//  - source_desc::process must not alloca based on remote channel count
//  - remote channel counts, blocksizes, and derived buffer sizes are validated
//  - malformed Opus formats do not destroy an active decoder
//  - source send helpers snapshot sinks with type-safe vectors (no alloca casts)

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_utils.hpp"
#include "src/common.hpp"
#include "oscpack/osc/OscOutboundPacketStream.h"

#if USE_CODEC_OPUS
#include "aoo/aoo_opus.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace
{

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kSinkId = 1;
constexpr int32_t kSourceId = 1;
constexpr int32_t kSalt = 7;
constexpr int32_t kDefaultBlockSize = 64;
constexpr int32_t kMaxSinkChannels = 2;
constexpr int32_t kBufferSizeMs = 10;
constexpr int32_t kSmallStackBlockSize = 384;
// Large enough for ordinary processing but smaller than the 255-channel alloca
// that the old source_desc::process() performed (255 * 384 * 4 = 391680 bytes).
constexpr size_t kSmallStackBytes = 256u * 1024u;

bool require(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        return false;
    }
    return true;
}

static int32_t dummyReply(void*, const char*, int32_t)
{
    return 1;
}

int32_t aooVersionEncoded()
{
    return static_cast<int32_t>((uint32_t{AOO_VERSION_MAJOR} << 24) | (uint32_t{AOO_VERSION_MINOR} << 16) |
                                (uint32_t{AOO_VERSION_BUGFIX} << 8));
}

void putBeInt32(char* dst, int32_t value)
{
    const uint32_t bits = static_cast<uint32_t>(value);
    dst[0] = static_cast<char>((bits >> 24) & 0xff);
    dst[1] = static_cast<char>((bits >> 16) & 0xff);
    dst[2] = static_cast<char>((bits >> 8) & 0xff);
    dst[3] = static_cast<char>(bits & 0xff);
}

std::vector<char> makePcmFormatPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t nchannels,
                                      int32_t samplerate, int32_t blocksize)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_FORMAT);

    char pcmSettings[4] = {};
    putBeInt32(pcmSettings, AOO_PCM_FLOAT32);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << srcId << aooVersionEncoded() << salt << nchannels << samplerate << blocksize
        << AOO_CODEC_PCM << osc::Blob(pcmSettings, static_cast<osc::osc_bundle_element_size_t>(sizeof(pcmSettings)))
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
                       [expected](aoo_sample s) { return std::fabs(static_cast<float>(s) - expected) <= 1e-4f; });
}

bool isSilent(const std::vector<aoo_sample>& buf)
{
    return std::all_of(buf.begin(), buf.end(), [](aoo_sample s) { return std::fabs(static_cast<float>(s)) <= 1e-6f; });
}

#if USE_CODEC_OPUS
bool hasEnergy(const std::vector<std::vector<aoo_sample>>& outputs)
{
    for (const auto& channel : outputs) {
        for (aoo_sample s : channel) {
            if (std::fabs(static_cast<float>(s)) > 0.05f)
                return true;
        }
    }
    return false;
}
#endif

struct ProcessOnThread {
    aoo::isink* sink = nullptr;
    int32_t blocksize = 0;
    uint64_t timestamp = 0;
    std::vector<aoo_sample*> ptrs;
    int32_t result = 0;
    bool completed = false;
};

#if defined(_WIN32)
DWORD WINAPI processThreadProc(LPVOID param)
{
    auto* job = static_cast<ProcessOnThread*>(param);
    job->result = job->sink->process(job->ptrs.data(), job->blocksize, job->timestamp);
    job->completed = true;
    return 0;
}
#else
void* processThreadProc(void* param)
{
    auto* job = static_cast<ProcessOnThread*>(param);
    job->result = job->sink->process(job->ptrs.data(), job->blocksize, job->timestamp);
    job->completed = true;
    return nullptr;
}
#endif

void processSink(aoo::isink& sink, int32_t sinkChannels, int32_t blocksize, uint64_t timestamp,
                 std::vector<std::vector<aoo_sample>>& outputs)
{
    outputs.assign(static_cast<size_t>(sinkChannels), std::vector<aoo_sample>(static_cast<size_t>(blocksize), 0.0f));
    std::vector<aoo_sample*> ptrs(static_cast<size_t>(sinkChannels));
    for (int32_t ch = 0; ch < sinkChannels; ++ch)
        ptrs[static_cast<size_t>(ch)] = outputs[static_cast<size_t>(ch)].data();
    sink.process(ptrs.data(), blocksize, timestamp);
}

bool processSinkOnSmallStack(aoo::isink& sink, int32_t sinkChannels, int32_t blocksize, uint64_t timestamp,
                             std::vector<std::vector<aoo_sample>>& outputs)
{
    outputs.assign(static_cast<size_t>(sinkChannels), std::vector<aoo_sample>(static_cast<size_t>(blocksize), 0.0f));
    ProcessOnThread job;
    job.sink = &sink;
    job.blocksize = blocksize;
    job.timestamp = timestamp;
    job.ptrs.resize(static_cast<size_t>(sinkChannels));
    for (int32_t ch = 0; ch < sinkChannels; ++ch)
        job.ptrs[static_cast<size_t>(ch)] = outputs[static_cast<size_t>(ch)].data();

#if defined(_WIN32)
    HANDLE thread = CreateThread(nullptr, static_cast<DWORD>(kSmallStackBytes), processThreadProc, &job, 0, nullptr);
    if (!thread)
        return false;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return job.completed;
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return false;
    if (pthread_attr_setstacksize(&attr, kSmallStackBytes) != 0) {
        pthread_attr_destroy(&attr);
        return false;
    }
    pthread_t thread;
    const int rc = pthread_create(&thread, &attr, processThreadProc, &job);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return false;
    pthread_join(thread, nullptr);
    return job.completed;
#endif
}

// 1. Remote channel counts are capped and process() runs safely on a small stack.
bool testRemoteChannelCountAndSmallStack()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kSmallStackBlockSize, kMaxSinkChannels);
    sink->set_buffersize(kBufferSizeMs);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;

    // Oversized remote channel counts must be rejected before any decoder/source
    // processing can allocate stack buffers based on them.
    const auto bad255 = makePcmFormatPacket(kSinkId, 1, kSalt, 255, kSampleRate, kSmallStackBlockSize);
    if (!require(sink->handle_message(bad255.data(), static_cast<int32_t>(bad255.size()), &endpointToken, dummyReply) ==
                     0,
                 "255-channel format packet must be rejected"))
        return false;

    const auto bad17 = makePcmFormatPacket(kSinkId, 2, kSalt, 17, kSampleRate, kSmallStackBlockSize);
    if (!require(sink->handle_message(bad17.data(), static_cast<int32_t>(bad17.size()), &endpointToken, dummyReply) ==
                     0,
                 "17-channel format packet must be rejected for a stereo sink"))
        return false;

    const auto max16 = makePcmFormatPacket(kSinkId, 3, kSalt, 16, kSampleRate, kSmallStackBlockSize);
    if (!require(sink->handle_message(max16.data(), static_cast<int32_t>(max16.size()), &endpointToken, dummyReply) ==
                     1,
                 "16-channel source must be accepted (at least 16 source channels allowed)"))
        return false;

    // A valid stereo source still mixes normally on the small stack.
    const auto fmt = makePcmFormatPacket(kSinkId, 4, kSalt, 2, kSampleRate, kSmallStackBlockSize);
    if (!require(sink->handle_message(fmt.data(), static_cast<int32_t>(fmt.size()), &endpointToken, dummyReply) == 1,
                 "valid stereo format packet must be accepted"))
        return false;

    const auto payload = makePcmFloat32Payload(kSmallStackBlockSize, {0.25f, -0.5f});
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kSmallStackBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;

    bool gotAudio = false;
    for (int seq = 0; seq < 24; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, 4, kSalt, seq, static_cast<double>(kSampleRate), 0, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "valid stereo data packet must be accepted"))
            return false;
        if (!require(processSinkOnSmallStack(*sink, kMaxSinkChannels, kSmallStackBlockSize, now, outs),
                     "sink process() must complete on a small pthread stack"))
            return false;
        if (isSteady(outs[0], 0.25f) && isSteady(outs[1], -0.5f))
            gotAudio = true;
    }
    if (!require(gotAudio, "small-stack process() must still mix valid stereo audio"))
        return false;

    return true;
}

// 2. Format/buffer bounds and 64-bit overflow-checked sizing.
bool testFormatBoundsAndBufferOverflow()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kDefaultBlockSize, kMaxSinkChannels);
    sink->set_buffersize(kBufferSizeMs);
    sink->set_dynamic_resampling(0);

    int endpointToken = 0;
    const int32_t maxInt = (std::numeric_limits<int32_t>::max)();

    struct BadFormat {
        int32_t channels;
        int32_t samplerate;
        int32_t blocksize;
        const char* message;
    };
    const BadFormat badFormats[] = {
        {2, kSampleRate, 16777216, "huge blocksize must be rejected"},
        {2, kSampleRate, maxInt, "INT32_MAX blocksize must be rejected"},
        {2, kSampleRate, AOO_MAX_BLOCKSIZE + 1, "blocksize above AOO_MAX_BLOCKSIZE must be rejected"},
        {2, kSampleRate, 0, "zero blocksize must be rejected"},
        {2, 0, kDefaultBlockSize, "zero samplerate must be rejected"},
        {-1, kSampleRate, kDefaultBlockSize, "negative channel count must be rejected"},
        {17, kSampleRate, kDefaultBlockSize, "channel count above cap must be rejected"},
    };
    for (const auto& bad : badFormats) {
        const auto pkt = makePcmFormatPacket(kSinkId, kSourceId, kSalt, bad.channels, bad.samplerate, bad.blocksize);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         0,
                     bad.message))
            return false;
    }

    // 16 channels * 8192 samples = 131072 samples is the largest accepted layout.
    const auto maxValid = makePcmFormatPacket(kSinkId, 2, kSalt, 16, kSampleRate, AOO_MAX_BLOCKSIZE);
    if (!require(sink->handle_message(maxValid.data(), static_cast<int32_t>(maxValid.size()), &endpointToken,
                                      dummyReply) == 1,
                 "16-channel / AOO_MAX_BLOCKSIZE format must be accepted"))
        return false;

    // A huge sink buffer request must be rejected by 64-bit overflow-checked
    // buffer sizing without corrupting the ring buffers, and the sink must
    // recover when a sane buffer size is restored.
    sink->set_buffersize(maxInt);
    sink->set_buffersize(kBufferSizeMs);

    std::vector<std::vector<aoo_sample>> outs;
    processSink(*sink, kMaxSinkChannels, kDefaultBlockSize, aoo_osctime_get(), outs);
    if (!require(isSilent(outs[0]) && isSilent(outs[1]),
                 "sink must remain silent and stable after rejecting oversized layouts"))
        return false;

    return true;
}

#if USE_CODEC_OPUS

std::vector<char> makeOpusSettings(int32_t dredDuration, int32_t packetLoss, int32_t inbandFec,
                                   int32_t decoderComplexity)
{
    std::vector<char> settings(32, 0);
    putBeInt32(settings.data() + 0, 128000); // bitrate
    putBeInt32(settings.data() + 4, 10);     // complexity
    putBeInt32(settings.data() + 8, OPUS_SIGNAL_VOICE);
    putBeInt32(settings.data() + 12, OPUS_APPLICATION_AUDIO);
    putBeInt32(settings.data() + 16, dredDuration);
    putBeInt32(settings.data() + 20, packetLoss);
    putBeInt32(settings.data() + 24, inbandFec);
    putBeInt32(settings.data() + 28, decoderComplexity);
    return settings;
}

aoo_format_opus makeOpusFormat(int32_t nchannels, int32_t samplerate, int32_t blocksize, int32_t dredDuration,
                               int32_t packetLoss, int32_t inbandFec, int32_t decoderComplexity)
{
    aoo_format_opus fmt;
    std::memset(&fmt, 0, sizeof(fmt));
    fmt.header.codec = AOO_CODEC_OPUS;
    fmt.header.nchannels = nchannels;
    fmt.header.samplerate = samplerate;
    fmt.header.blocksize = blocksize;
    fmt.bitrate = 128000;
    fmt.complexity = 10;
    fmt.signal_type = OPUS_SIGNAL_VOICE;
    fmt.application_type = OPUS_APPLICATION_AUDIO;
    fmt.dred_duration = dredDuration;
    fmt.packet_loss_perc = packetLoss;
    fmt.inband_fec = inbandFec;
    fmt.decoder_complexity = decoderComplexity;
    return fmt;
}

std::vector<char> makeOpusFormatPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t nchannels,
                                       int32_t samplerate, int32_t blocksize, const std::vector<char>& settings)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_FORMAT);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << srcId << aooVersionEncoded() << salt << nchannels << samplerate << blocksize
        << AOO_CODEC_OPUS << osc::Blob(settings.data(), static_cast<osc::osc_bundle_element_size_t>(settings.size()))
        << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

// 3. Opus blocksize/DRED/PLC bounds and active-decoder preservation.
bool testOpusBlocksizeAndRecoveryBounds()
{
    auto codec = aoo::find_codec(AOO_CODEC_OPUS);
    if (!require(codec != nullptr, "Opus codec must be registered"))
        return false;

    // Recovery settings from the wire are clamped to valid ranges in
    // decoder_readformat (including negative and INT32_MAX values).
    aoo_format header;
    std::memset(&header, 0, sizeof(header));
    header.codec = AOO_CODEC_OPUS;
    header.nchannels = 2;
    header.samplerate = kSampleRate;
    header.blocksize = 960;

    {
        auto decoder = codec->create_decoder();
        if (!require(decoder != nullptr, "Opus decoder must be created"))
            return false;

        const auto validSettings = makeOpusSettings(100, 10, 1, 10);
        if (!require(decoder->read_format(header, validSettings.data(), static_cast<int32_t>(validSettings.size())) ==
                         32,
                     "valid Opus format must be read"))
            return false;

        // Invalid blocksize must be rejected without destroying decoder state.
        aoo_format badHeader = header;
        badHeader.blocksize = 5761; // > 120 ms at 48 kHz
        if (!require(
                decoder->read_format(badHeader, validSettings.data(), static_cast<int32_t>(validSettings.size())) == -1,
                "Opus blocksize above 120 ms must be rejected"))
            return false;

        aoo_format_storage storage;
        std::memset(&storage, 0, sizeof(storage));
        if (!require(decoder->get_format(storage), "decoder format must remain available after rejection"))
            return false;
        const auto* stored = reinterpret_cast<const aoo_format_opus*>(&storage);
        if (!require(stored->header.blocksize == 960, "rejected Opus format must preserve active blocksize"))
            return false;

        // Zero and INT32_MAX blocksizes are also rejected.
        for (int32_t blocksize : {int32_t{0}, (std::numeric_limits<int32_t>::max)()}) {
            badHeader.blocksize = blocksize;
            if (!require(decoder->read_format(badHeader, validSettings.data(),
                                              static_cast<int32_t>(validSettings.size())) == -1,
                         "invalid Opus blocksize must be rejected"))
                return false;
        }

        // Negative recovery fields clamp to 0.
        const auto negativeSettings = makeOpusSettings(-5, -1, -2, -3);
        if (!require(decoder->read_format(header, negativeSettings.data(),
                                          static_cast<int32_t>(negativeSettings.size())) == 32,
                     "Opus format with negative recovery fields is clamped and accepted"))
            return false;
        std::memset(&storage, 0, sizeof(storage));
        if (!require(decoder->get_format(storage), "clamped decoder format must be available"))
            return false;
        stored = reinterpret_cast<const aoo_format_opus*>(&storage);
        if (!require(stored->dred_duration == 0 && stored->packet_loss_perc == 0 && stored->inband_fec == 0 &&
                         stored->decoder_complexity == 0,
                     "negative recovery fields must clamp to zero"))
            return false;

        // INT32_MAX recovery fields clamp to DRED/PLC bounds.
        const int32_t maxInt = (std::numeric_limits<int32_t>::max)();
        const auto hugeSettings = makeOpusSettings(maxInt, maxInt, maxInt, maxInt);
        if (!require(decoder->read_format(header, hugeSettings.data(), static_cast<int32_t>(hugeSettings.size())) == 32,
                     "Opus format with oversized recovery fields is clamped and accepted"))
            return false;
        std::memset(&storage, 0, sizeof(storage));
        if (!require(decoder->get_format(storage), "oversized recovery fields format must be available"))
            return false;
        stored = reinterpret_cast<const aoo_format_opus*>(&storage);
#ifdef OPUS_SET_DRED_DURATION
        const int32_t expectedComplexity = 10;
#else
        const int32_t expectedComplexity = 0;
#endif
        if (!require(stored->dred_duration == 104 && stored->packet_loss_perc == 100 && stored->inband_fec == 1 &&
                         stored->decoder_complexity == expectedComplexity,
                     "oversized recovery fields must clamp to DRED/PLC bounds"))
            return false;
    }

    // End-to-end sink test: malformed Opus format messages must not disrupt
    // an active decoder/stream.
    const int32_t blocksize = 960; // 20 ms at 48 kHz
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, blocksize, kMaxSinkChannels);
    sink->set_buffersize(kBufferSizeMs);
    sink->set_dynamic_resampling(0);

    const auto settings = makeOpusSettings(100, 10, 1, 10);
    int endpointToken = 0;
    const auto fmtPkt = makeOpusFormatPacket(kSinkId, kSourceId, kSalt, 2, kSampleRate, blocksize, settings);
    if (!require(sink->handle_message(fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &endpointToken, dummyReply) ==
                     1,
                 "valid Opus format packet must be accepted"))
        return false;

    auto encoder = codec->create_encoder();
    auto opusFmt = makeOpusFormat(2, kSampleRate, blocksize, 100, 10, 1, 10);
    if (!require(encoder && encoder->set_format(reinterpret_cast<aoo_format&>(opusFmt)),
                 "Opus encoder must accept format"))
        return false;

    std::vector<aoo_sample> pcm(static_cast<size_t>(blocksize) * 2);
    for (int32_t i = 0; i < blocksize; ++i) {
        pcm[static_cast<size_t>(i) * 2] = 0.3f;
        pcm[static_cast<size_t>(i) * 2 + 1] = -0.3f;
    }
    char encoded[AOO_MAXPACKETSIZE];
    const int32_t encodedBytes = encoder->encode(pcm.data(), blocksize * 2, encoded, sizeof(encoded));
    if (!require(encodedBytes > 0 && encodedBytes < static_cast<int32_t>(sizeof(encoded)), "Opus encode must succeed"))
        return false;
    const std::vector<char> payload(encoded, encoded + encodedBytes);

    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(blocksize) / kSampleRate);
    uint64_t now = aoo_osctime_get();
    std::vector<std::vector<aoo_sample>> outs;
    bool gotAudio = false;
    for (int32_t seq = 0; seq < 40; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), 0, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "valid Opus data packet must be accepted"))
            return false;
        processSink(*sink, kMaxSinkChannels, blocksize, now, outs);
        if (hasEnergy(outs))
            gotAudio = true;
    }
    if (!require(gotAudio, "valid Opus stream must produce audio"))
        return false;

    // Malformed format messages: oversized blocksize, unsupported samplerate,
    // and oversized channel count must all be rejected.
    const auto badBlockPkt = makeOpusFormatPacket(kSinkId, kSourceId, kSalt, 2, kSampleRate, 5761, settings);
    if (!require(sink->handle_message(badBlockPkt.data(), static_cast<int32_t>(badBlockPkt.size()), &endpointToken,
                                      dummyReply) == 0,
                 "Opus 5761-sample blocksize must be rejected"))
        return false;
    const auto badRatePkt = makeOpusFormatPacket(kSinkId, kSourceId, kSalt, 2, 44100, blocksize, settings);
    if (!require(sink->handle_message(badRatePkt.data(), static_cast<int32_t>(badRatePkt.size()), &endpointToken,
                                      dummyReply) == 0,
                 "unsupported Opus samplerate must be rejected"))
        return false;
    const auto badChannelPkt = makeOpusFormatPacket(kSinkId, kSourceId, kSalt, 255, kSampleRate, blocksize, settings);
    if (!require(sink->handle_message(badChannelPkt.data(), static_cast<int32_t>(badChannelPkt.size()), &endpointToken,
                                      dummyReply) == 0,
                 "255-channel Opus format must be rejected"))
        return false;

    // The active decoder must still decode subsequent packets.
    gotAudio = false;
    for (int32_t seq = 40; seq < 80; ++seq, now += tick) {
        const auto pkt = makeDataPacket(kSinkId, kSourceId, kSalt, seq, static_cast<double>(kSampleRate), 0, payload);
        if (!require(sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &endpointToken, dummyReply) ==
                         1,
                     "Opus data packet after rejected formats must be accepted"))
            return false;
        processSink(*sink, kMaxSinkChannels, blocksize, now, outs);
        if (hasEnergy(outs))
            gotAudio = true;
    }
    if (!require(gotAudio, "active Opus decoder must keep decoding after rejected format messages"))
        return false;

    return true;
}

#endif // USE_CODEC_OPUS

} // namespace

int main()
{
    aoo_initialize();

    bool ok = true;
    if (!testRemoteChannelCountAndSmallStack())
        ok = false;
    if (!testFormatBoundsAndBufferOverflow())
        ok = false;
#if USE_CODEC_OPUS
    if (!testOpusBlocksizeAndRecoveryBounds())
        ok = false;
#endif

    aoo_terminate();
    if (ok)
        std::printf("all aoo format/bounds regressions passed\n");
    return ok ? 0 : 1;
}
