#include "aoo/aoo.h"
#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_utils.hpp"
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

constexpr int32_t kSinkId = 0;
constexpr int32_t kSampleRate = 48000;
constexpr int32_t kSinkBlockSize = 64;
constexpr float kTolerance = 1e-3f;

struct CaptureEndpoint {
    std::vector<std::vector<char>> packets;

    void clear() { packets.clear(); }

    static int32_t replyFn(void* user, const char* data, int32_t bytes)
    {
        if (user && data && bytes > 0) {
            auto* self = static_cast<CaptureEndpoint*>(user);
            self->packets.emplace_back(data, data + bytes);
        }
        return 1;
    }
};

struct EventCounter {
    int32_t formatEvents = 0;

    static int32_t handleEvents(void* user, const aoo_event** events, int32_t n)
    {
        auto* self = static_cast<EventCounter*>(user);
        for (int32_t i = 0; i < n; ++i) {
            if (events[i] && events[i]->type == AOO_SOURCE_FORMAT_EVENT) {
                ++self->formatEvents;
            }
        }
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

std::vector<char> buildFormatPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t nchannels, int32_t samplerate,
                                    int32_t blocksize, int32_t bitdepth, int32_t settingsBytes = 4)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_FORMAT);

    char settings[4] = {};
    aoo::to_bytes<int32_t>(bitdepth, settings);
    const int32_t clampedSettingsBytes = std::clamp(settingsBytes, 0, 4);

    const int32_t version = static_cast<int32_t>((static_cast<uint32_t>(AOO_VERSION_MAJOR) << 24) |
                                                 (static_cast<uint32_t>(AOO_VERSION_MINOR) << 16) |
                                                 (static_cast<uint32_t>(AOO_VERSION_BUGFIX) << 8));

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << srcId << version << salt << nchannels << samplerate << blocksize
        << AOO_CODEC_PCM << osc::Blob(settings, static_cast<osc::osc_bundle_element_size_t>(clampedSettingsBytes))
        << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

std::vector<char> buildDataPacket(int32_t sinkId, int32_t srcId, int32_t salt, int32_t seq, double samplerate,
                                  int32_t totalsize, const char* payload, int32_t payloadSize)
{
    char address[128];
    std::snprintf(address, sizeof(address), "%s%s/%d%s", AOO_MSG_DOMAIN, AOO_MSG_SINK, sinkId, AOO_MSG_DATA);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    msg << osc::BeginMessage(address) << srcId << salt << seq << samplerate << int32_t{0} // channel onset
        << totalsize << int32_t{1}                                                        // nframes
        << int32_t{0}                                                                     // framenum
        << osc::Blob(payload, static_cast<osc::osc_bundle_element_size_t>(payloadSize)) << osc::EndMessage;
    return std::vector<char>(msg.Data(), msg.Data() + msg.Size());
}

bool isSilent(const std::array<aoo_sample, kSinkBlockSize>& buf)
{
    return std::all_of(buf.begin(), buf.end(),
                       [](aoo_sample sample) { return std::fabs(static_cast<float>(sample)) <= 1e-6f; });
}

bool isSteadyLevel(const std::array<aoo_sample, kSinkBlockSize>& buf, float expected, float tol = kTolerance)
{
    return std::all_of(buf.begin(), buf.end(),
                       [&](aoo_sample sample) { return std::fabs(static_cast<float>(sample) - expected) <= tol; });
}

// 1. Truncated, oversized, and misaligned PCM data packets must not OOB-read and must output silence.
bool testDataPacketBounds()
{
    aoo_sink* sink = aoo_sink_new(kSinkId);
    if (!require(sink != nullptr, "aoo_sink_new failed"))
        return false;

    aoo_sink_setup(sink, kSampleRate, kSinkBlockSize, 1);
    aoo_sink_set_buffersize(sink, 10);
    int32_t dynResample = 0;
    aoo_sink_set_option(sink, aoo_opt_dynamic_resampling, &dynResample, sizeof(dynResample));

    CaptureEndpoint ep;
    const auto fmt = buildFormatPacket(kSinkId, 0, 1, 1, kSampleRate, 256, AOO_PCM_FLOAT32);
    if (!require(aoo_sink_handle_message(sink, fmt.data(), static_cast<int32_t>(fmt.size()), &ep,
                                         &CaptureEndpoint::replyFn) == 1,
                 "valid PCM FLOAT32 format packet should be accepted")) {
        aoo_sink_free(sink);
        return false;
    }

    // Reproducer from security report: claims 256 FLOAT32 samples (1024 bytes), sends only 4 bytes.
    const char inertPayload[4] = {0x3f, 0x00, 0x00, 0x00};
    const auto dat1 = buildDataPacket(kSinkId, 0, 1, 1, static_cast<double>(kSampleRate), 4, inertPayload, 4);
    const auto dat2 = buildDataPacket(kSinkId, 0, 1, 2, static_cast<double>(kSampleRate), 4, inertPayload, 4);

    aoo_sink_handle_message(sink, dat1.data(), static_cast<int32_t>(dat1.size()), &ep, &CaptureEndpoint::replyFn);

    std::array<aoo_sample, kSinkBlockSize> outBuf{};
    aoo_sample* outPtrs[1] = {outBuf.data()};
    for (int i = 0; i < 8; ++i) {
        outBuf.fill(1.0f);
        if (aoo_sink_process(sink, outPtrs, kSinkBlockSize, aoo_osctime_get()) > 0) {
            if (!require(isSilent(outBuf), "truncated PCM packet must decode to silence")) {
                aoo_sink_free(sink);
                return false;
            }
        }
    }

    aoo_sink_handle_message(sink, dat2.data(), static_cast<int32_t>(dat2.size()), &ep, &CaptureEndpoint::replyFn);

    // Oversized payload (1028 bytes vs expected 1024) and misaligned payload (1025 bytes, 3 bytes).
    std::vector<char> oversized(1028, 0x3f);
    std::vector<char> misaligned(1025, 0x3f);
    const char threeBytes[3] = {0x11, 0x22, 0x33};

    const auto datOver =
        buildDataPacket(kSinkId, 0, 1, 3, static_cast<double>(kSampleRate), static_cast<int32_t>(oversized.size()),
                        oversized.data(), static_cast<int32_t>(oversized.size()));
    const auto datMisaligned =
        buildDataPacket(kSinkId, 0, 1, 4, static_cast<double>(kSampleRate), static_cast<int32_t>(misaligned.size()),
                        misaligned.data(), static_cast<int32_t>(misaligned.size()));
    const auto datThree = buildDataPacket(kSinkId, 0, 1, 5, static_cast<double>(kSampleRate), 3, threeBytes, 3);

    aoo_sink_handle_message(sink, datOver.data(), static_cast<int32_t>(datOver.size()), &ep, &CaptureEndpoint::replyFn);
    aoo_sink_handle_message(sink, datMisaligned.data(), static_cast<int32_t>(datMisaligned.size()), &ep,
                            &CaptureEndpoint::replyFn);
    aoo_sink_handle_message(sink, datThree.data(), static_cast<int32_t>(datThree.size()), &ep,
                            &CaptureEndpoint::replyFn);

    for (int i = 0; i < 16; ++i) {
        outBuf.fill(1.0f);
        if (aoo_sink_process(sink, outPtrs, kSinkBlockSize, aoo_osctime_get()) > 0) {
            if (!require(isSilent(outBuf), "oversized/misaligned PCM packets must decode to silence")) {
                aoo_sink_free(sink);
                return false;
            }
        }
    }

    aoo_sink_free(sink);
    return true;
}

// 2. Malformed PCM format packets must be rejected at handle_format without crashing or dividing by zero.
bool testMalformedFormatPackets()
{
    struct BadFormatCase {
        const char* name;
        int32_t nchannels;
        int32_t samplerate;
        int32_t blocksize;
        int32_t bitdepth;
        int32_t settingsBytes;
    };

    const BadFormatCase cases[] = {
        {"bitdepth=99", 1, kSampleRate, 128, 99, 4},
        {"bitdepth=AOO_PCM_BITDEPTH_SIZE", 1, kSampleRate, 128, AOO_PCM_BITDEPTH_SIZE, 4},
        {"bitdepth=-1", 1, kSampleRate, 128, -1, 4},
        {"bitdepth=INT32_MAX", 1, kSampleRate, 128, std::numeric_limits<int32_t>::max(), 4},
        {"nchannels=0", 0, kSampleRate, 128, AOO_PCM_FLOAT32, 4},
        {"nchannels=-1", -1, kSampleRate, 128, AOO_PCM_FLOAT32, 4},
        {"nchannels=256", 256, kSampleRate, 128, AOO_PCM_FLOAT32, 4},
        {"blocksize=0", 1, kSampleRate, 0, AOO_PCM_FLOAT32, 4},
        {"blocksize=-64", 1, kSampleRate, -64, AOO_PCM_FLOAT32, 4},
        {"blocksize=65537", 1, kSampleRate, 65537, AOO_PCM_FLOAT32, 4},
        {"samplerate=0", 1, 0, 128, AOO_PCM_FLOAT32, 4},
        {"samplerate=-48000", 1, -48000, 128, AOO_PCM_FLOAT32, 4},
        {"settings_too_short", 1, kSampleRate, 128, AOO_PCM_FLOAT32, 2},
    };

    const char dummyPayload[16] = {};

    for (const auto& tc : cases) {
        aoo_sink* sink = aoo_sink_new(kSinkId);
        if (!require(sink != nullptr, "aoo_sink_new failed"))
            return false;

        aoo_sink_setup(sink, kSampleRate, kSinkBlockSize, 1);
        aoo_sink_set_buffersize(sink, 10);
        int32_t dynResample = 0;
        aoo_sink_set_option(sink, aoo_opt_dynamic_resampling, &dynResample, sizeof(dynResample));

        CaptureEndpoint ep;
        const auto fmt =
            buildFormatPacket(kSinkId, 0, 1, tc.nchannels, tc.samplerate, tc.blocksize, tc.bitdepth, tc.settingsBytes);
        const int32_t res =
            aoo_sink_handle_message(sink, fmt.data(), static_cast<int32_t>(fmt.size()), &ep, &CaptureEndpoint::replyFn);
        if (res != 0) {
            std::cerr << "FAIL: malformed format case '" << tc.name << "' was not rejected (returned " << res << ")\n";
            aoo_sink_free(sink);
            return false;
        }

        EventCounter counter;
        aoo_sink_handle_events(sink, &EventCounter::handleEvents, &counter);
        if (counter.formatEvents != 0) {
            std::cerr << "FAIL: malformed format case '" << tc.name << "' unexpectedly emitted format event\n";
            aoo_sink_free(sink);
            return false;
        }

        // Subsequent data + process must not crash, divide by zero, or trigger ASan/UBSan.
        const auto dat = buildDataPacket(kSinkId, 0, 1, 1, static_cast<double>(kSampleRate), 16, dummyPayload, 16);
        aoo_sink_handle_message(sink, dat.data(), static_cast<int32_t>(dat.size()), &ep, &CaptureEndpoint::replyFn);

        std::array<aoo_sample, kSinkBlockSize> outBuf{};
        aoo_sample* outPtrs[1] = {outBuf.data()};
        for (int i = 0; i < 4; ++i) {
            aoo_sink_process(sink, outPtrs, kSinkBlockSize, aoo_osctime_get());
        }

        aoo_sink_free(sink);
    }

    return true;
}

// 3. Valid PCM round-trip across all bitdepths + malformed format rejection on an active stream.
bool testValidPcmAndActiveStreamProtection()
{
    const aoo_pcm_bitdepth bitdepths[] = {
        AOO_PCM_INT16,
        AOO_PCM_INT24,
        AOO_PCM_FLOAT32,
        AOO_PCM_FLOAT64,
    };

    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kSinkBlockSize) / kSampleRate);
    uint64_t now = aoo_osctime_get();

    for (const auto bd : bitdepths) {
        constexpr float kLevel = 0.5f;
        CaptureEndpoint sinkOut;
        CaptureEndpoint srcOut;

        aoo::isink::pointer sink(aoo::isink::create(kSinkId));
        sink->setup(kSampleRate, kSinkBlockSize, 1);
        sink->set_buffersize(10);
        sink->set_dynamic_resampling(0);

        aoo::isource::pointer source(aoo::isource::create(1));
        aoo_format_pcm fmt{{AOO_CODEC_PCM, 1, kSampleRate, kSinkBlockSize}, bd};
        source->setup(kSampleRate, kSinkBlockSize, 1);
        source->set_packetsize(1024);
        source->set_format(fmt.header);
        source->add_sink(&srcOut, kSinkId, &CaptureEndpoint::replyFn);
        source->start();

        bool gotSteady = false;
        std::array<aoo_sample, kSinkBlockSize> inBuf{};
        inBuf.fill(kLevel);
        const aoo_sample* inPtrs[1] = {inBuf.data()};

        std::array<aoo_sample, kSinkBlockSize> outBuf{};
        aoo_sample* outPtrs[1] = {outBuf.data()};

        for (int block = 0; block < 24; ++block, now += tick) {
            srcOut.clear();
            source->process(inPtrs, kSinkBlockSize, now);
            source->send();
            for (const auto& pkt : srcOut.packets) {
                sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &sinkOut, &CaptureEndpoint::replyFn);
            }
            sink->send();
            for (const auto& pkt : sinkOut.packets) {
                source->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &srcOut,
                                       &CaptureEndpoint::replyFn);
            }
            sinkOut.clear();

            outBuf.fill(0.0f);
            if (sink->process(outPtrs, kSinkBlockSize, now) > 0 && isSteadyLevel(outBuf, kLevel)) {
                gotSteady = true;
            }
        }

        if (!require(gotSteady, "valid PCM bitdepth failed to decode steady audio"))
            return false;

        // Inject malformed format packets into the already-active valid stream; must be rejected and preserve stream.
        const auto badBdFmt = buildFormatPacket(kSinkId, 1, 999, 1, kSampleRate, kSinkBlockSize, 99);
        const auto badChFmt = buildFormatPacket(kSinkId, 1, 1000, 0, kSampleRate, kSinkBlockSize, AOO_PCM_FLOAT32);
        if (!require(sink->handle_message(badBdFmt.data(), static_cast<int32_t>(badBdFmt.size()), &sinkOut,
                                          &CaptureEndpoint::replyFn) == 0,
                     "malformed bitdepth format on active stream must be rejected"))
            return false;
        if (!require(sink->handle_message(badChFmt.data(), static_cast<int32_t>(badChFmt.size()), &sinkOut,
                                          &CaptureEndpoint::replyFn) == 0,
                     "malformed nchannels format on active stream must be rejected"))
            return false;

        // Verify the active stream still produces clean audio after the rejected format packets.
        bool stillSteady = false;
        for (int block = 0; block < 8; ++block, now += tick) {
            srcOut.clear();
            source->process(inPtrs, kSinkBlockSize, now);
            source->send();
            for (const auto& pkt : srcOut.packets) {
                sink->handle_message(pkt.data(), static_cast<int32_t>(pkt.size()), &sinkOut, &CaptureEndpoint::replyFn);
            }
            outBuf.fill(0.0f);
            if (sink->process(outPtrs, kSinkBlockSize, now) > 0 && isSteadyLevel(outBuf, kLevel)) {
                stillSteady = true;
            }
        }
        if (!require(stillSteady, "active PCM stream was disrupted by rejected malformed format packet"))
            return false;
    }

    return true;
}

// 4. Verify codec_setformat clamps AOO_PCM_BITDEPTH_SIZE (off-by-one fix) to AOO_PCM_FLOAT32.
bool testSetFormatBitdepthClamp()
{
    aoo::isource::pointer source(aoo::isource::create(1));
    aoo_format_pcm fmt{{AOO_CODEC_PCM, 1, kSampleRate, kSinkBlockSize}, AOO_PCM_BITDEPTH_SIZE};
    if (!require(source->set_format(fmt.header) != 0, "source->set_format failed"))
        return false;
    if (!require(fmt.bitdepth == AOO_PCM_FLOAT32, "codec_setformat must clamp AOO_PCM_BITDEPTH_SIZE to FLOAT32"))
        return false;

    aoo_format_storage stored{};
    if (!require(source->get_format(stored) != 0, "source->get_format failed"))
        return false;
    const auto* storedPcm = reinterpret_cast<const aoo_format_pcm*>(&stored);
    if (!require(storedPcm->bitdepth == AOO_PCM_FLOAT32, "stored PCM bitdepth must be FLOAT32 after clamp"))
        return false;

    return true;
}

} // namespace

int main()
{
    aoo_initialize();
    const bool ok = testDataPacketBounds() && testMalformedFormatPackets() && testValidPcmAndActiveStreamProtection() &&
                    testSetFormatBitdepthClamp();
    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: test_aoo_pcm_validation\n";
    return 0;
}
