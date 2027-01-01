#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_utils.hpp"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "src/common.hpp"

#if USE_CODEC_OPUS
#include "aoo/aoo_opus.h"
#endif

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace
{

constexpr int32_t kSourceId = 1;
constexpr int32_t kSinkId = 10;
constexpr const char* kAltCodecName = "altcodec";

struct CaptureEndpoint {
    int packetCount = 0;

    static int32_t replyFn(void* user, const char* /*data*/, int32_t /*bytes*/)
    {
        auto* self = static_cast<CaptureEndpoint*>(user);
        ++self->packetCount;
        return 1;
    }
};

struct EventCounter {
    int codecChangeEvents = 0;

    static int32_t handleEvents(void* user, const aoo_event** events, int32_t n)
    {
        auto* self = static_cast<EventCounter*>(user);
        for (int32_t i = 0; i < n; ++i) {
            if (events[i] && events[i]->type == AOO_CHANGECODEC_EVENT)
                ++self->codecChangeEvents;
        }
        return n;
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

// Lightweight mock codec requiring a 12-byte settings blob (like Opus) so we can
// test cross-codec switching and failed read_format() even when USE_CODEC_OPUS=0.
struct AltCodecState {
    aoo_format header{};
    int32_t param = 0;
};

void* altEncoderNew()
{
    return new AltCodecState{};
}

void altEncoderFree(void* enc)
{
    delete static_cast<AltCodecState*>(enc);
}

int32_t altSetFormat(void* enc, aoo_format* f)
{
    if (!f || !f->codec || std::strcmp(f->codec, kAltCodecName) != 0)
        return 0;
    if (f->nchannels <= 0 || f->samplerate <= 0 || f->blocksize <= 0 || f->blocksize > AOO_MAX_BLOCKSIZE)
        return 0;
    auto* c = static_cast<AltCodecState*>(enc);
    c->header = *f;
    c->header.codec = kAltCodecName;
    return 1;
}

int32_t altGetFormat(void* enc, aoo_format_storage* f)
{
    auto* c = static_cast<AltCodecState*>(enc);
    if (!c->header.codec)
        return 0;
    std::memcpy(&f->header, &c->header, sizeof(aoo_format));
    return sizeof(aoo_format);
}

int32_t altReadFormat(void* enc, aoo_format* fmt, const char* buf, int32_t size)
{
    if (!fmt || !fmt->codec || std::strcmp(fmt->codec, kAltCodecName) != 0)
        return -1;
    if (size < 12)
        return -1;
    if (fmt->nchannels <= 0 || fmt->samplerate <= 0 || fmt->blocksize <= 0 || fmt->blocksize > AOO_MAX_BLOCKSIZE)
        return -1;
    auto* c = static_cast<AltCodecState*>(enc);
    c->header = *fmt;
    c->header.codec = kAltCodecName;
    c->param = aoo::from_bytes<int32_t>(buf);
    return 12;
}

int32_t altWriteFormat(void* enc, aoo_format* fmt, char* buf, int32_t size)
{
    if (size < 12)
        return -1;
    auto* c = static_cast<AltCodecState*>(enc);
    if (c) {
        std::memcpy(fmt, &c->header, sizeof(aoo_format));
        aoo::to_bytes<int32_t>(c->param, buf);
    } else {
        aoo::to_bytes<int32_t>(0, buf);
    }
    aoo::to_bytes<int32_t>(0, buf + 4);
    aoo::to_bytes<int32_t>(0, buf + 8);
    return 12;
}

int32_t altEncode(void* /*enc*/, const aoo_sample* /*s*/, int32_t /*n*/, char* buf, int32_t size)
{
    if (size < 4)
        return 0;
    std::memset(buf, 0x5a, 4);
    return 4;
}

int32_t altReset(void* /*enc*/)
{
    return 1;
}

int32_t altDecode(void* /*dec*/, const char* /*buf*/, int32_t /*size*/, aoo_sample* s, int32_t n)
{
    if (s && n > 0)
        std::memset(s, 0, static_cast<size_t>(n) * sizeof(aoo_sample));
    return n;
}

aoo_codec kAltCodecClass = {
    kAltCodecName, altEncoderNew, altEncoderFree, altSetFormat, altGetFormat, altReadFormat, altWriteFormat, altEncode,
    altReset,      altEncoderNew, altEncoderFree, altSetFormat, altGetFormat, altReadFormat, altDecode,      altReset,
};

std::vector<char> makeCodecChangePacket(int32_t sourceId, int32_t sinkId, int32_t nchannels, int32_t samplerate,
                                        int32_t blocksize, const char* codecName, const std::vector<char>& settings)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SOURCE, sourceId,
                  AOO_MSG_CODEC_CHANGE);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << sinkId << nchannels << samplerate << blocksize << codecName
        << osc::Blob(settings.data(), static_cast<osc::osc_bundle_element_size_t>(settings.size())) << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

std::vector<char> makePcmSettings(aoo_pcm_bitdepth bitdepth)
{
    std::vector<char> settings(4);
    aoo::to_bytes<int32_t>(static_cast<int32_t>(bitdepth), settings.data());
    return settings;
}

int drainCodecChangeEvents(aoo::isource& source)
{
    EventCounter counter;
    source.handle_events(&EventCounter::handleEvents, &counter);
    return counter.codecChangeEvents;
}

void pumpSource(aoo::isource& source, int32_t nchannels, int32_t blocksize)
{
    std::vector<std::vector<aoo_sample>> buffers(static_cast<size_t>(nchannels),
                                                 std::vector<aoo_sample>(static_cast<size_t>(blocksize), 0.25f));
    std::vector<const aoo_sample*> ptrs(static_cast<size_t>(nchannels));
    for (int32_t ch = 0; ch < nchannels; ++ch)
        ptrs[static_cast<size_t>(ch)] = buffers[static_cast<size_t>(ch)].data();
    const uint64_t now = aoo_osctime_get();
    source.process(ptrs.data(), blocksize, now);
    source.send();
}

bool testPcmCodecBounds()
{
    const auto* pcmCodec = aoo::find_codec(AOO_CODEC_PCM);
    if (!require(pcmCodec != nullptr, "PCM codec must be registered"))
        return false;

    auto enc = pcmCodec->create_encoder();
    if (!require(enc != nullptr, "PCM encoder creation failed"))
        return false;

    const auto validInt16Settings = makePcmSettings(AOO_PCM_INT16);
    const auto validFloat32Settings = makePcmSettings(AOO_PCM_FLOAT32);

    // Establish valid baseline format.
    aoo_format baseline{AOO_CODEC_PCM, 2, 48000, 128};
    if (!require(enc->read_format(baseline, validInt16Settings.data(), 4) == 4,
                 "valid PCM read_format should return 4"))
        return false;
    if (!require(enc->blocksize() == 128 && enc->samplerate() == 48000 && enc->nchannels() == 2,
                 "PCM encoder baseline fields mismatch"))
        return false;

    // Truncated settings blob must fail without corrupting existing format.
    if (!require(enc->read_format(baseline, validFloat32Settings.data(), 3) == -1,
                 "PCM read_format must reject < 4 byte settings"))
        return false;
    if (!require(enc->read_format(baseline, validFloat32Settings.data(), 0) == -1,
                 "PCM read_format must reject empty settings"))
        return false;

    // Invalid blocksize / nchannels / samplerate must fail without corrupting state.
    const aoo_format invalidFormats[] = {
        {AOO_CODEC_PCM, 2, 48000, 0},
        {AOO_CODEC_PCM, 2, 48000, -64},
        {AOO_CODEC_PCM, 2, 48000, AOO_MAX_BLOCKSIZE + 1},
        {AOO_CODEC_PCM, 2, 48000, INT32_MAX},
        {AOO_CODEC_PCM, 0, 48000, 128},
        {AOO_CODEC_PCM, -2, 48000, 128},
        {AOO_CODEC_PCM, 2, 0, 128},
    };
    for (const auto& bad : invalidFormats) {
        if (!require(enc->read_format(bad, validFloat32Settings.data(), 4) == -1,
                     "PCM read_format must reject out-of-range format"))
            return false;
    }

    aoo_format_storage stored{};
    if (!require(enc->get_format(stored), "PCM get_format failed after rejected read_format calls"))
        return false;
    const auto* storedPcm = reinterpret_cast<const aoo_format_pcm*>(&stored);
    if (!require(storedPcm->header.blocksize == 128 && storedPcm->header.samplerate == 48000 &&
                     storedPcm->header.nchannels == 2 && storedPcm->bitdepth == AOO_PCM_INT16,
                 "rejected PCM read_format calls corrupted existing encoder format"))
        return false;

    // High sample rate with large legal blocksizes (2048, 4096, AOO_MAX_BLOCKSIZE) must succeed.
    for (int32_t bs : {2048, 4096, AOO_MAX_BLOCKSIZE}) {
        aoo_format hiRes{AOO_CODEC_PCM, 2, 96000, bs};
        if (!require(enc->read_format(hiRes, validFloat32Settings.data(), 4) == 4,
                     "PCM read_format should accept legal high-rate large blocksize"))
            return false;
        if (!require(enc->blocksize() == bs && enc->samplerate() == 96000,
                     "PCM encoder did not apply legal large blocksize"))
            return false;
    }

    // codec_setformat() must clamp excessive blocksize to AOO_MAX_BLOCKSIZE and guard bitdepth ==
    // AOO_PCM_BITDEPTH_SIZE.
    aoo_format_pcm clamped{{AOO_CODEC_PCM, 2, 48000, INT32_MAX}, AOO_PCM_BITDEPTH_SIZE};
    if (!require(enc->set_format(clamped.header), "PCM set_format should clamp and succeed"))
        return false;
    if (!require(enc->blocksize() == AOO_MAX_BLOCKSIZE && clamped.header.blocksize == AOO_MAX_BLOCKSIZE,
                 "PCM set_format did not clamp excessive blocksize to AOO_MAX_BLOCKSIZE"))
        return false;
    if (!require(clamped.bitdepth == AOO_PCM_FLOAT32,
                 "PCM set_format did not sanitize bitdepth == AOO_PCM_BITDEPTH_SIZE"))
        return false;

    return true;
}

bool testSourceHandleCodecChangeInvalidRequests()
{
    CaptureEndpoint sinkEp;
    aoo::isource::pointer source(aoo::isource::create(kSourceId));

    constexpr int32_t kRate = 48000;
    constexpr int32_t kBlock = 128;
    constexpr int32_t kChans = 2;

    source->setup(kRate, kBlock, kChans);
    source->set_respect_codec_change_requests(1);
    aoo_format_pcm initialFmt{{AOO_CODEC_PCM, kChans, kRate, kBlock}, AOO_PCM_FLOAT32};
    source->set_format(initialFmt.header);
    source->add_sink(&sinkEp, kSinkId, &CaptureEndpoint::replyFn);
    source->start();

    const std::vector<char> validAltSettings(12, 0);
    const std::vector<char> shortAltSettings(4, 0);
    const std::vector<char> shortPcmSettings(2, 0);
    const auto validPcmSettings = makePcmSettings(AOO_PCM_INT16);

    // 1. Switch to different codec with invalid bsize <= 0, huge bsize, or truncated settings blob.
    const std::vector<std::vector<char>> invalidPackets = {
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 0, kAltCodecName, validAltSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, -128, kAltCodecName, validAltSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, AOO_MAX_BLOCKSIZE + 1, kAltCodecName,
                              validAltSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, INT32_MAX, kAltCodecName, validAltSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 256, kAltCodecName, shortAltSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 256, "nonexistent_codec", validAltSettings),
        // Same codec (PCM) with invalid bsize or truncated settings blob.
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 0, AOO_CODEC_PCM, validPcmSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, AOO_MAX_BLOCKSIZE + 1, AOO_CODEC_PCM,
                              validPcmSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, INT32_MAX, AOO_CODEC_PCM, validPcmSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 0x40000000, AOO_CODEC_PCM, validPcmSettings),
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 256, AOO_CODEC_PCM, shortPcmSettings),
    };

    for (const auto& pkt : invalidPackets) {
        source->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &sinkEp, &CaptureEndpoint::replyFn);
    }

    if (!require(drainCodecChangeEvents(*source) == 0,
                 "invalid codecchange requests must not emit AOO_CHANGECODEC_EVENT"))
        return false;

    aoo_format_storage currentFmt{};
    if (!require(source->get_format(currentFmt) != 0, "source lost encoder after invalid codecchange"))
        return false;
    const auto* pcmFmt = reinterpret_cast<const aoo_format_pcm*>(&currentFmt);
    if (!require(std::strcmp(pcmFmt->header.codec, AOO_CODEC_PCM) == 0 && pcmFmt->header.blocksize == kBlock &&
                     pcmFmt->header.samplerate == kRate && pcmFmt->header.nchannels == kChans &&
                     pcmFmt->bitdepth == AOO_PCM_FLOAT32,
                 "invalid codecchange modified existing PCM encoder format"))
        return false;

    // Processing and sending audio must continue working without crashing.
    sinkEp.packetCount = 0;
    for (int i = 0; i < 4; ++i)
        pumpSource(*source, kChans, kBlock);
    if (!require(sinkEp.packetCount > 0, "source stopped emitting packets after rejected codecchange"))
        return false;

    return true;
}

bool testSourceHandleCodecChangeValidSwitching()
{
    CaptureEndpoint sinkEp;
    aoo::isource::pointer source(aoo::isource::create(kSourceId));

    constexpr int32_t kRate = 96000;
    constexpr int32_t kBlock = 512;
    constexpr int32_t kChans = 2;

    source->setup(kRate, kBlock, kChans);
    source->set_respect_codec_change_requests(1);
    aoo_format_pcm initialFmt{{AOO_CODEC_PCM, kChans, kRate, kBlock}, AOO_PCM_FLOAT32};
    source->set_format(initialFmt.header);
    source->add_sink(&sinkEp, kSinkId, &CaptureEndpoint::replyFn);
    source->start();

    // 1. Valid switch from PCM -> altcodec.
    const std::vector<char> validAltSettings(12, 1);
    const auto toAlt = makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 480, kAltCodecName, validAltSettings);
    source->handle_message(toAlt.data(), static_cast<int32_t>(toAlt.size()), &sinkEp, &CaptureEndpoint::replyFn);

    if (!require(drainCodecChangeEvents(*source) == 1,
                 "valid switch to altcodec should emit one AOO_CHANGECODEC_EVENT"))
        return false;

    aoo_format_storage fmt{};
    if (!require(source->get_format(fmt) != 0 && std::strcmp(fmt.header.codec, kAltCodecName) == 0 &&
                     fmt.header.blocksize == 480,
                 "source did not switch to altcodec with blocksize 480"))
        return false;

    // 2. Invalid switch from altcodec -> PCM with truncated settings must preserve altcodec.
    const std::vector<char> shortPcmSettings(2, 0);
    const auto badToPcm =
        makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, 256, AOO_CODEC_PCM, shortPcmSettings);
    source->handle_message(badToPcm.data(), static_cast<int32_t>(badToPcm.size()), &sinkEp, &CaptureEndpoint::replyFn);

    if (!require(drainCodecChangeEvents(*source) == 0, "failed switch from altcodec to PCM must not emit event"))
        return false;
    if (!require(source->get_format(fmt) != 0 && std::strcmp(fmt.header.codec, kAltCodecName) == 0 &&
                     fmt.header.blocksize == 480,
                 "failed switch from altcodec to PCM did not preserve altcodec encoder"))
        return false;

    // 3. Valid switch from altcodec -> PCM with high sample rate (96 kHz) and large legal blocksizes (2048, 4096).
    const auto int24Settings = makePcmSettings(AOO_PCM_INT24);
    for (int32_t targetBlock : {2048, 4096}) {
        const auto toPcm =
            makeCodecChangePacket(kSourceId, kSinkId, kChans, kRate, targetBlock, AOO_CODEC_PCM, int24Settings);
        source->handle_message(toPcm.data(), static_cast<int32_t>(toPcm.size()), &sinkEp, &CaptureEndpoint::replyFn);

        if (!require(drainCodecChangeEvents(*source) == 1,
                     "valid switch to high-rate PCM should emit one AOO_CHANGECODEC_EVENT"))
            return false;

        if (!require(source->get_format(fmt) != 0, "get_format failed after valid PCM switch"))
            return false;
        const auto* pcmFmt = reinterpret_cast<const aoo_format_pcm*>(&fmt);
        if (!require(std::strcmp(pcmFmt->header.codec, AOO_CODEC_PCM) == 0 && pcmFmt->header.blocksize == targetBlock &&
                         pcmFmt->header.samplerate == kRate && pcmFmt->bitdepth == AOO_PCM_INT24,
                     "source did not apply valid high-rate PCM codec change"))
            return false;

        sinkEp.packetCount = 0;
        for (int i = 0; i < 16; ++i)
            pumpSource(*source, kChans, kBlock);
        if (!require(sinkEp.packetCount > 0, "source failed to send after valid PCM codec change"))
            return false;
    }

#if USE_CODEC_OPUS
    // 4. Real Opus codec change verification when compiled with USE_CODEC_OPUS=1.
    aoo_format_opus opusFmt{};
    opusFmt.header.codec = AOO_CODEC_OPUS;
    opusFmt.header.nchannels = kChans;
    opusFmt.header.samplerate = 48000;
    opusFmt.header.blocksize = 960;
    opusFmt.bitrate = 128000;
    opusFmt.complexity = 8;
    opusFmt.signal_type = OPUS_SIGNAL_MUSIC;
    opusFmt.application_type = OPUS_APPLICATION_AUDIO;

    const auto* opusCodec = aoo::find_codec(AOO_CODEC_OPUS);
    if (!require(opusCodec != nullptr, "Opus codec must be registered when USE_CODEC_OPUS=1"))
        return false;
    char opusBuf[64] = {};
    const int32_t opusLen = opusCodec->serialize_format(opusFmt.header, opusBuf, sizeof(opusBuf));
    if (!require(opusLen >= 16, "Opus serialize_format failed"))
        return false;
    std::vector<char> opusSettings(opusBuf, opusBuf + opusLen);

    // Truncated Opus settings must fail and keep PCM.
    std::vector<char> badOpusSettings(4, 0);
    const auto badToOpus =
        makeCodecChangePacket(kSourceId, kSinkId, kChans, 48000, 960, AOO_CODEC_OPUS, badOpusSettings);
    source->handle_message(badToOpus.data(), static_cast<int32_t>(badToOpus.size()), &sinkEp,
                           &CaptureEndpoint::replyFn);
    if (!require(drainCodecChangeEvents(*source) == 0, "truncated Opus codecchange must not emit event"))
        return false;
    if (!require(source->get_format(fmt) != 0 && std::strcmp(fmt.header.codec, AOO_CODEC_PCM) == 0,
                 "truncated Opus codecchange must preserve PCM"))
        return false;

    // Valid switch to Opus must succeed.
    const auto toOpus = makeCodecChangePacket(kSourceId, kSinkId, kChans, 48000, 960, AOO_CODEC_OPUS, opusSettings);
    source->handle_message(toOpus.data(), static_cast<int32_t>(toOpus.size()), &sinkEp, &CaptureEndpoint::replyFn);
    if (!require(drainCodecChangeEvents(*source) == 1, "valid switch to Opus should emit event"))
        return false;
    if (!require(source->get_format(fmt) != 0 && std::strcmp(fmt.header.codec, AOO_CODEC_OPUS) == 0,
                 "source did not switch to Opus"))
        return false;
#endif

    return true;
}

} // namespace

int main()
{
    aoo_initialize();
    aoo_register_codec(kAltCodecName, &kAltCodecClass);

    if (!testPcmCodecBounds())
        return 1;
    if (!testSourceHandleCodecChangeInvalidRequests())
        return 1;
    if (!testSourceHandleCodecChangeValidSwitching())
        return 1;

    std::cout << "PASS: aoo_codec_change_test\n";
    return 0;
}
