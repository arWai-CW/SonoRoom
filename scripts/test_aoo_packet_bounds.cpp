#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "src/common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace
{

constexpr int32_t kSampleRate = 48000;
constexpr int32_t kBlockSize = 64;
constexpr int32_t kChannels = 1;
constexpr int32_t kBufferSizeMs = 10;
constexpr int32_t kSourceId = 0;
constexpr int32_t kSalt = 1;
constexpr int32_t kSinkId = 10;

int32_t noopReply(void*, const char*, int32_t)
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

std::vector<char> makeFormatPacket(const char* address, int32_t srcId, int32_t salt, int32_t nchannels,
                                   int32_t samplerate, int32_t blocksize)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream p(buf, sizeof(buf));
    const int32_t version = static_cast<int32_t>(aoo::make_version(AOO_PROTOCOL_FLAG_COMPACT_DATA));
    aoo_format_pcm fmt{{AOO_CODEC_PCM, nchannels, samplerate, blocksize}, AOO_PCM_FLOAT32};
    char settings[64]{};
    const auto* codec = aoo::find_codec(AOO_CODEC_PCM);
    const int32_t settingsSize = codec->serialize_format(fmt.header, settings, static_cast<int32_t>(sizeof(settings)));
    p << osc::BeginMessage(address) << srcId << version << salt << nchannels << samplerate << blocksize << AOO_CODEC_PCM
      << osc::Blob(settings, static_cast<osc::osc_bundle_element_size_t>(settingsSize)) << osc::EndMessage;
    return std::vector<char>(p.Data(), p.Data() + p.Size());
}

std::vector<char> makeDataPacket(const char* address, int32_t srcId, int32_t salt, int32_t seq, double samplerate,
                                 int32_t channel, int32_t totalsize, int32_t nframes, int32_t framenum,
                                 const void* blobData, int32_t blobSize)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream p(buf, sizeof(buf));
    p << osc::BeginMessage(address) << srcId << salt << seq << samplerate << channel << totalsize << nframes << framenum
      << osc::Blob(blobData, static_cast<osc::osc_bundle_element_size_t>(blobSize)) << osc::EndMessage;
    return std::vector<char>(p.Data(), p.Data() + p.Size());
}

std::vector<char> makeCompactDataPacket(int32_t salt, int32_t seq, const void* blobData, int32_t blobSize)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream p(buf, sizeof(buf));
    p << osc::BeginMessage(AOO_MSG_COMPACT_DATA) << salt << seq
      << osc::Blob(blobData, static_cast<osc::osc_bundle_element_size_t>(blobSize)) << osc::EndMessage;
    return std::vector<char>(p.Data(), p.Data() + p.Size());
}

std::vector<char> encodePcmFloat32Block(float sampleValue)
{
    std::array<aoo_sample, kBlockSize> samples{};
    samples.fill(sampleValue);

    const auto* codec = aoo::find_codec(AOO_CODEC_PCM);
    auto enc = codec->create_encoder();
    aoo_format_pcm fmt{{AOO_CODEC_PCM, kChannels, kSampleRate, kBlockSize}, AOO_PCM_FLOAT32};
    enc->set_format(fmt.header);

    std::vector<char> encoded(static_cast<size_t>(kBlockSize) * sizeof(float));
    const int32_t nbytes =
        enc->encode(samples.data(), kBlockSize, encoded.data(), static_cast<int32_t>(encoded.size()));
    encoded.resize(nbytes > 0 ? static_cast<size_t>(nbytes) : 0);
    return encoded;
}

bool testDirectBlockBounds()
{
    aoo::block b;

    if (!require(!b.set(1, 48000.0, 0, 0, 1), "block::set must reject nbytes == 0"))
        return false;
    if (!require(!b.set(1, 48000.0, 0, -16, 1), "block::set must reject negative nbytes"))
        return false;
    if (!require(!b.set(1, 48000.0, 0, 64, 0), "block::set must reject nframes == 0"))
        return false;
    if (!require(!b.set(1, 48000.0, 0, 64, -2), "block::set must reject negative nframes"))
        return false;
    if (!require(!b.set(1, 48000.0, 0, 64, 65), "block::set must reject nframes > 64"))
        return false;
    if (!require(!b.complete(), "uninitialized/invalid block must not report complete()"))
        return false;
    if (!require(!b.has_frame(-1) && !b.has_frame(0) && !b.has_frame(64),
                 "has_frame must reject out-of-range indices safely"))
        return false;

    // 64-frame maximum boundary (must not trigger shift UB on 64-bit bitmask)
    if (!require(b.set(2, 48000.0, 0, 64, 64), "block::set must accept nframes == 64"))
        return false;
    if (!require(!b.has_frame(-1) && !b.has_frame(64) && !b.has_frame(0) && !b.has_frame(63),
                 "fresh 64-frame block must have no received frames and guard out-of-range"))
        return false;
    const char oneByte = 'x';
    for (int32_t i = 0; i < 64; ++i) {
        if (!require(b.add_frame(i, &oneByte, 1), "64-frame block add_frame should succeed"))
            return false;
    }
    if (!require(b.complete(), "64-frame block must be complete after all 64 frames"))
        return false;

    // Multi-frame bounds checks (totalsize=4, nframes=2)
    std::array<char, 64> payload{};
    payload.fill('A');
    if (!require(b.set(3, 48000.0, 0, 4, 2), "block::set(4, 2) should succeed"))
        return false;
    if (!require(!b.add_frame(0, payload.data(), 64), "add_frame must reject forward overflow"))
        return false;
    if (!require(!b.add_frame(1, payload.data(), 64), "add_frame must reject last-frame underflow"))
        return false;
    if (!require(!b.add_frame(-1, payload.data(), 2), "add_frame must reject negative frame index"))
        return false;
    if (!require(!b.add_frame(2, payload.data(), 2), "add_frame must reject frame index == numframes"))
        return false;
    if (!require(!b.add_frame(0, payload.data(), 0), "add_frame must reject zero-length frame"))
        return false;
    if (!require(!b.add_frame(0, payload.data(), -4), "add_frame must reject negative-length frame"))
        return false;
    if (!require(!b.add_frame(0, nullptr, 2), "add_frame must reject null data"))
        return false;

    // Out-of-order arrival: last frame first, then inconsistent non-last frame, then valid non-last frame
    if (!require(b.set(4, 48000.0, 0, 256, 3), "block::set(256, 3) should succeed"))
        return false;
    std::vector<char> lastFrame(56, 'L');
    std::vector<char> badFirst(120, 'B');
    std::vector<char> goodFrame(100, 'G');
    if (!require(b.add_frame(2, lastFrame.data(), 56), "last frame arriving first should succeed"))
        return false;
    if (!require(!b.add_frame(0, badFirst.data(), 120),
                 "non-last frame conflicting with already-received last frame must be rejected"))
        return false;
    if (!require(b.add_frame(0, goodFrame.data(), 100), "consistent frame 0 should succeed"))
        return false;
    if (!require(!b.add_frame(1, badFirst.data(), 80), "mismatched framesize on frame 1 must be rejected"))
        return false;
    if (!require(b.add_frame(1, goodFrame.data(), 100), "consistent frame 1 should succeed"))
        return false;
    if (!require(b.complete(), "block must be complete after all 3 consistent frames"))
        return false;

    return true;
}

bool testSinkMalformedPackets()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, kChannels);
    sink->set_buffersize(kBufferSizeMs);
    sink->set_dynamic_resampling(0);

    int dummyEndpoint = 0;

    // 1. Send valid /aoo/sink/*/format to create PCM source_desc
    const auto fmtPkt = makeFormatPacket("/aoo/sink/*/format", kSourceId, kSalt, kChannels, kSampleRate, kBlockSize);
    if (!require(aoo_sink_handle_message(sink.get(), fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &dummyEndpoint,
                                         noopReply) == 1,
                 "valid /aoo/sink/*/format must be accepted")) {
        return false;
    }

    std::array<char, 64> inertMarker{};
    inertMarker.fill('A');

    // 2. Exact reproducer: totalsize=4, nframes=2, framenum=0, blob=64 bytes (previously heap-buffer-overflow)
    {
        const auto pkt = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, 1, static_cast<double>(kSampleRate), 0, 4,
                                        2, 0, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 0,
                     "totalsize < blobsize forward overflow must be rejected")) {
            return false;
        }
    }

    // 3. Last-frame underflow (totalsize=4, nframes=2, framenum=1, blob=64; and nframes=1, framenum=0, blob=64)
    {
        const auto pkt1 = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, 2, static_cast<double>(kSampleRate), 0,
                                         4, 2, 1, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        const auto pkt2 = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, 3, static_cast<double>(kSampleRate), 0,
                                         4, 1, 0, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        if (!require(aoo_sink_handle_message(sink.get(), pkt1.data(), static_cast<int32_t>(pkt1.size()), &dummyEndpoint,
                                             noopReply) == 0 &&
                         aoo_sink_handle_message(sink.get(), pkt2.data(), static_cast<int32_t>(pkt2.size()),
                                                 &dummyEndpoint, noopReply) == 0,
                     "last-frame underflow packets must be rejected")) {
            return false;
        }
    }

    // 4. Negative and oversized totalsize
    const int32_t badTotalSizes[] = {-1, std::numeric_limits<int32_t>::min(), AOO_MAXPACKETSIZE * 64 + 1,
                                     std::numeric_limits<int32_t>::max()};
    int32_t seq = 10;
    for (int32_t ts : badTotalSizes) {
        const auto pkt = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, seq++, static_cast<double>(kSampleRate),
                                        0, ts, 1, 0, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 0,
                     "negative or oversized totalsize must be rejected")) {
            return false;
        }
    }

    // 5. Invalid nframes (<= 0 or > 64)
    const int32_t badNFrames[] = {0, -1, 65, 1000};
    for (int32_t nf : badNFrames) {
        const auto pkt = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, seq++, static_cast<double>(kSampleRate),
                                        0, 64, nf, 0, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 0,
                     "nframes <= 0 or > 64 must be rejected")) {
            return false;
        }
    }

    // 6. Negative or out-of-range framenum
    const int32_t badFrameNums[] = {-1, 2, 64, std::numeric_limits<int32_t>::max()};
    for (int32_t fn : badFrameNums) {
        const auto pkt = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, seq++, static_cast<double>(kSampleRate),
                                        0, 128, 2, fn, inertMarker.data(), static_cast<int32_t>(inertMarker.size()));
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 0,
                     "negative or out-of-range framenum must be rejected")) {
            return false;
        }
    }

    // 7. Single-frame packet with blobsize < totalsize
    {
        const auto pkt = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, seq++, static_cast<double>(kSampleRate),
                                        0, 256, 1, 0, inertMarker.data(), 64);
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 0,
                     "single-frame packet with blobsize < totalsize must be rejected")) {
            return false;
        }
    }

    // 8. Multi-frame inconsistency on an existing block (mismatched totalsize, nframes, or frame size)
    {
        const int32_t multiSeq = seq++;
        std::vector<char> frame100(100, 'X');
        std::vector<char> frame80(80, 'Y');
        const auto f0 = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, multiSeq, static_cast<double>(kSampleRate),
                                       0, 256, 3, 0, frame100.data(), 100);
        if (!require(aoo_sink_handle_message(sink.get(), f0.data(), static_cast<int32_t>(f0.size()), &dummyEndpoint,
                                             noopReply) == 1,
                     "valid initial multi-frame packet must be accepted")) {
            return false;
        }

        const auto badTotalsize = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, multiSeq,
                                                 static_cast<double>(kSampleRate), 0, 512, 3, 1, frame100.data(), 100);
        const auto badNframes = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, multiSeq,
                                               static_cast<double>(kSampleRate), 0, 256, 2, 1, frame100.data(), 100);
        const auto badFrameSize = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, multiSeq,
                                                 static_cast<double>(kSampleRate), 0, 256, 3, 1, frame80.data(), 80);
        const auto badLastSize = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, multiSeq,
                                                static_cast<double>(kSampleRate), 0, 256, 3, 2, frame100.data(), 100);

        if (!require(
                aoo_sink_handle_message(sink.get(), badTotalsize.data(), static_cast<int32_t>(badTotalsize.size()),
                                        &dummyEndpoint, noopReply) == 0 &&
                    aoo_sink_handle_message(sink.get(), badNframes.data(), static_cast<int32_t>(badNframes.size()),
                                            &dummyEndpoint, noopReply) == 0 &&
                    aoo_sink_handle_message(sink.get(), badFrameSize.data(), static_cast<int32_t>(badFrameSize.size()),
                                            &dummyEndpoint, noopReply) == 0 &&
                    aoo_sink_handle_message(sink.get(), badLastSize.data(), static_cast<int32_t>(badLastSize.size()),
                                            &dummyEndpoint, noopReply) == 0,
                "inconsistent multi-frame metadata or frame sizes must be rejected")) {
            return false;
        }
    }

    // 9. totalsize == 0 skipped block semantics preserved safely (must not enter add_packet or crash)
    {
        const auto skipped = makeDataPacket("/aoo/sink/*/data", kSourceId, kSalt, seq++,
                                            static_cast<double>(kSampleRate), 0, 0, 0, 0, inertMarker.data(), 0);
        if (!require(aoo_sink_handle_message(sink.get(), skipped.data(), static_cast<int32_t>(skipped.size()),
                                             &dummyEndpoint, noopReply) == 0,
                     "totalsize == 0 skipped block must be handled cleanly and return 0")) {
            return false;
        }
    }

    return true;
}

bool testValidSingleAndMultiFramePcmAssembly()
{
    aoo::isink::pointer sink(aoo::isink::create(kSinkId));
    sink->setup(kSampleRate, kBlockSize, kChannels);
    sink->set_buffersize(kBufferSizeMs);
    sink->set_dynamic_resampling(0);

    int dummyEndpoint = 0;
    const auto fmtPkt = makeFormatPacket("/aoo/sink/10/format", kSourceId, kSalt, kChannels, kSampleRate, kBlockSize);
    if (!require(aoo_sink_handle_message(sink.get(), fmtPkt.data(), static_cast<int32_t>(fmtPkt.size()), &dummyEndpoint,
                                         noopReply) == 1,
                 "format setup for valid PCM stream failed")) {
        return false;
    }

    const auto blockA = encodePcmFloat32Block(0.25f);
    const auto blockB = encodePcmFloat32Block(0.50f);
    const auto blockC = encodePcmFloat32Block(0.75f);
    if (!require(blockA.size() == 256 && blockB.size() == 256 && blockC.size() == 256,
                 "encoded 64-sample float32 PCM block must be 256 bytes")) {
        return false;
    }

    uint64_t now = aoo_osctime_get();
    const uint64_t tick = aoo_osctime_fromseconds(static_cast<double>(kBlockSize) / kSampleRate);
    bool sawA = false;
    bool sawB = false;
    bool sawC = false;

    auto pumpSink = [&](int steps) {
        for (int step = 0; step < steps; ++step) {
            std::array<aoo_sample, kBlockSize> out{};
            aoo_sample* outPtrs[] = {out.data()};
            if (aoo_sink_process(sink.get(), outPtrs, kBlockSize, now)) {
                const float peak = *std::max_element(out.begin(), out.end());
                if (std::fabs(peak - 0.25f) < 0.02f)
                    sawA = true;
                if (std::fabs(peak - 0.50f) < 0.02f)
                    sawB = true;
                if (std::fabs(peak - 0.75f) < 0.02f)
                    sawC = true;
            }
            now += tick;
        }
    };

    // Seq 0: single-frame full data packet
    {
        const auto pkt = makeDataPacket("/aoo/sink/10/data", kSourceId, kSalt, 0, static_cast<double>(kSampleRate), 0,
                                        256, 1, 0, blockA.data(), 256);
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 1,
                     "valid single-frame PCM packet must be accepted")) {
            return false;
        }
        pumpSink(2);
    }

    // Seq 1: single-frame compact data packet (/d)
    {
        const auto pkt = makeCompactDataPacket(kSalt, 1, blockB.data(), 256);
        if (!require(aoo_sink_handle_message(sink.get(), pkt.data(), static_cast<int32_t>(pkt.size()), &dummyEndpoint,
                                             noopReply) == 1,
                     "valid compact PCM packet must be accepted")) {
            return false;
        }
        pumpSink(2);
    }

    // Seq 2: multi-frame PCM block arriving out of order (frame 2 last [56B], frame 0 [100B], frame 1 [100B])
    {
        const auto f2 = makeDataPacket("/aoo/sink/10/data", kSourceId, kSalt, 2, static_cast<double>(kSampleRate), 0,
                                       256, 3, 2, blockC.data() + 200, 56);
        const auto f0 = makeDataPacket("/aoo/sink/10/data", kSourceId, kSalt, 2, static_cast<double>(kSampleRate), 0,
                                       256, 3, 0, blockC.data(), 100);
        const auto f1 = makeDataPacket("/aoo/sink/10/data", kSourceId, kSalt, 2, static_cast<double>(kSampleRate), 0,
                                       256, 3, 1, blockC.data() + 100, 100);
        if (!require(aoo_sink_handle_message(sink.get(), f2.data(), static_cast<int32_t>(f2.size()), &dummyEndpoint,
                                             noopReply) == 1 &&
                         aoo_sink_handle_message(sink.get(), f0.data(), static_cast<int32_t>(f0.size()), &dummyEndpoint,
                                                 noopReply) == 1 &&
                         aoo_sink_handle_message(sink.get(), f1.data(), static_cast<int32_t>(f1.size()), &dummyEndpoint,
                                                 noopReply) == 1,
                     "valid out-of-order multi-frame PCM packets must be accepted")) {
            return false;
        }
    }

    pumpSink(24);

    if (!require(sawA, "sink must decode valid single-frame full PCM block"))
        return false;
    if (!require(sawB, "sink must decode valid compact PCM block"))
        return false;
    if (!require(sawC, "sink must decode valid out-of-order multi-frame PCM block"))
        return false;

    return true;
}

bool testDoReceiveDataEndpointGuard()
{
    const auto repoRoot = std::filesystem::path(__FILE__).parent_path().parent_path();
    const auto networkPath = repoRoot / "Source" / "SonobusPluginProcessorNetwork.cpp";
    std::ifstream in(networkPath);
    if (!require(in.is_open(), "unable to open Source/SonobusPluginProcessorNetwork.cpp"))
        return false;

    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string content = ss.str();

    const auto fnStart = content.find("void SonobusAudioProcessor::doReceiveData()");
    const auto sinkStart = content.find("if (type == AOO_TYPE_SINK)", fnStart);
    const auto sourceStart = content.find("else if (type == AOO_TYPE_SOURCE)", sinkStart);
    if (!require(fnStart != std::string::npos && sinkStart != std::string::npos && sourceStart != std::string::npos &&
                     sourceStart > sinkStart,
                 "failed to locate AOO_TYPE_SINK dispatch block in doReceiveData()")) {
        return false;
    }

    const std::string sinkBlock = content.substr(sinkStart, sourceStart - sinkStart);
    if (!require(sinkBlock.find("remote->endpoint != endpoint.get()") != std::string::npos,
                 "doReceiveData() AOO_TYPE_SINK loop must verify remote->endpoint == endpoint.get()")) {
        return false;
    }

    return true;
}

} // namespace

int main()
{
    aoo_initialize();
    const bool ok = testDirectBlockBounds() && testSinkMalformedPackets() &&
                    testValidSingleAndMultiFramePcmAssembly() && testDoReceiveDataEndpointGuard();
    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: aoo_packet_bounds_test\n";
    return 0;
}
