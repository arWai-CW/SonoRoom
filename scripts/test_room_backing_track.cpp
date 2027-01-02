// Standalone C++17 unit tests for Source/RoomBackingTrackCore.h
// Covers lock-free SPSC PlaybackRingBuffer, generation-counter seek/reset,
// 44.1kHz<->48kHz & 96kHz->48kHz resampling accuracy, loop/EOF handling,
// anti-click fade ramps, invalid source error handling, and TSan concurrency stress.

#include "../Source/RoomBackingPlaylist.h"
#include "../Source/RoomBackingTrackCore.h"

#include <atomic>
#include <chrono>
#include <cmath>
#if !defined(_WIN32)
#include <sys/resource.h>
#endif
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{

int gFailures = 0;

bool check(bool cond, const char* msg)
{
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
        return false;
    }
    return true;
}

class SineDecodeSource final : public roombacking::IDecodeSource
{
public:
    SineDecodeSource(double sr, int ch, int64_t lenFrames, double freqHz, float amp = 0.5f)
        : sr_(sr), ch_(ch), len_(lenFrames), freq_(freqHz), amp_(amp)
    {
    }

    double sampleRate() const noexcept override { return sr_; }
    int numChannels() const noexcept override { return ch_; }
    int64_t totalLengthFrames() const noexcept override { return len_; }

    int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) override
    {
        if (startFrame < 0 || startFrame >= len_ || numFrames <= 0)
            return 0;
        const int n = static_cast<int>(std::min<int64_t>(numFrames, len_ - startFrame));
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i < n; ++i) {
            const double phase = kTwoPi * freq_ * static_cast<double>(startFrame + i) / sr_;
            const float s = amp_ * static_cast<float>(std::sin(phase));
            outL[i] = s;
            outR[i] = (ch_ >= 2) ? -s : s;
        }
        return n;
    }

private:
    double sr_;
    int ch_;
    int64_t len_;
    double freq_;
    float amp_;
};

class RampDecodeSource final : public roombacking::IDecodeSource
{
public:
    RampDecodeSource(double sr, int64_t lenFrames) : sr_(sr), len_(lenFrames) {}

    double sampleRate() const noexcept override { return sr_; }
    int numChannels() const noexcept override { return 2; }
    int64_t totalLengthFrames() const noexcept override { return len_; }

    int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) override
    {
        if (startFrame < 0 || startFrame >= len_ || numFrames <= 0)
            return 0;
        const int n = static_cast<int>(std::min<int64_t>(numFrames, len_ - startFrame));
        for (int i = 0; i < n; ++i) {
            const float v = static_cast<float>(startFrame + i) / static_cast<float>(len_);
            outL[i] = v;
            outR[i] = 1.0f - v;
        }
        return n;
    }

private:
    double sr_;
    int64_t len_;
};

class ConstantDecodeSource final : public roombacking::IDecodeSource
{
public:
    ConstantDecodeSource(double sr, int64_t lenFrames, float valL, float valR)
        : sr_(sr), len_(lenFrames), valL_(valL), valR_(valR)
    {
    }

    double sampleRate() const noexcept override { return sr_; }
    int numChannels() const noexcept override { return 2; }
    int64_t totalLengthFrames() const noexcept override { return len_; }

    int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) override
    {
        if (startFrame < 0 || startFrame >= len_ || numFrames <= 0)
            return 0;
        const int n = static_cast<int>(std::min<int64_t>(numFrames, len_ - startFrame));
        for (int i = 0; i < n; ++i) {
            outL[i] = valL_;
            outR[i] = valR_;
        }
        return n;
    }

private:
    double sr_;
    int64_t len_;
    float valL_;
    float valR_;
};

void waitForGeneration(const roombacking::BackingTrackEngine& engine, uint64_t targetGen, int timeoutMs = 1000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (engine.acknowledgedGeneration() < targetGen && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void waitForBuffered(const roombacking::BackingTrackEngine& engine, std::size_t minSamples, int timeoutMs = 1000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (engine.bufferedSamples() < minSamples && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void testRingBufferWrapAroundAndDiscard()
{
    roombacking::PlaybackRingBuffer ring;
    ring.prepare(4096);
    check(ring.capacitySamples() == 4096, "ring capacity is 4096");
    check(ring.availableToRead() == 0, "ring starts empty");
    check(ring.freeSpace() == 4096, "ring freeSpace equals capacity");

    std::vector<float> inL(3000), inR(3000), outL(3000), outR(3000);
    for (int i = 0; i < 3000; ++i) {
        inL[static_cast<std::size_t>(i)] = static_cast<float>(i);
        inR[static_cast<std::size_t>(i)] = -static_cast<float>(i);
    }

    check(ring.pushPlanar(inL.data(), inR.data(), 3000) == 3000, "push 3000 frames");
    check(ring.popPlanar(outL.data(), outR.data(), 2000) == 2000, "pop 2000 frames");
    check(outL[0] == 0.0f && outL[1999] == 1999.0f, "first pop values match");
    check(outR[1999] == -1999.0f, "first pop right channel matches");

    // Push 2500 more to force wrap-around across capacity 4096
    check(ring.pushPlanar(inL.data(), inR.data(), 2500) == 2500, "wrap-around push 2500 frames");
    check(ring.availableToRead() == 3500, "available after wrap is 3500");

    // Pop remaining 1000 from first batch
    check(ring.popPlanar(outL.data(), outR.data(), 1000) == 1000, "pop remaining 1000");
    check(outL[0] == 2000.0f && outL[999] == 2999.0f, "tail of first batch intact");

    // Test lock-free discard handshake
    ring.publishDiscardAndStart(12345);
    int64_t newStart = 0;
    check(ring.syncConsumerDiscard(newStart), "syncConsumerDiscard detects pending discard");
    check(newStart == 12345, "syncConsumerDiscard delivers new start frame");
    check(ring.availableToRead() == 0, "ring empty after discard");
    check(!ring.syncConsumerDiscard(newStart), "second syncConsumerDiscard is false");
}

void testResamplerAccuracy()
{
    // Test 44.1 kHz -> 48 kHz sine wave frequency preservation (440 Hz)
    const double srcSr = 44100.0;
    const double dstSr = 48000.0;
    const double freq = 440.0;
    const int srcLen = 44100; // 1.0 second
    std::vector<float> inL(static_cast<std::size_t>(srcLen)), inR(static_cast<std::size_t>(srcLen));
    constexpr double kTwoPi = 6.28318530717958647692;
    for (int i = 0; i < srcLen; ++i) {
        inL[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(kTwoPi * freq * i / srcSr));
        inR[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::cos(kTwoPi * freq * i / srcSr));
    }

    roombacking::StreamingResampler resampler;
    resampler.reset(srcSr, dstSr);
    check(!resampler.isBypass(), "44.1k->48k is not bypass");

    std::vector<float> outL, outR;
    outL.reserve(50000);
    outR.reserve(50000);

    std::vector<float> stageL, stageR;
    std::vector<float> chunkOutL(2048), chunkOutR(2048);
    int cursor = 0;
    while (cursor < srcLen) {
        const int take = std::min(1024, srcLen - cursor);
        stageL.insert(stageL.end(), inL.begin() + cursor, inL.begin() + cursor + take);
        stageR.insert(stageR.end(), inR.begin() + cursor, inR.begin() + cursor + take);
        cursor += take;

        int consumed = 0;
        const int produced = resampler.process(stageL.data(), stageR.data(), static_cast<int>(stageL.size()), consumed,
                                               chunkOutL.data(), chunkOutR.data(), static_cast<int>(chunkOutL.size()));
        if (produced > 0) {
            outL.insert(outL.end(), chunkOutL.begin(), chunkOutL.begin() + produced);
            outR.insert(outR.end(), chunkOutR.begin(), chunkOutR.begin() + produced);
        }
        if (consumed > 0) {
            stageL.erase(stageL.begin(), stageL.begin() + consumed);
            stageR.erase(stageR.begin(), stageR.begin() + consumed);
        }
    }

    check(outL.size() > 47000 && outL.size() <= 48100, "44.1k->48k output length matches ~1s at 48kHz");

    // Measure frequency via positive zero-crossings in steady region [1000, 46000)
    int crossings = 0;
    bool allFinite = true;
    for (std::size_t i = 1000; i < 46000; ++i) {
        if (!std::isfinite(outL[i]) || !std::isfinite(outR[i]))
            allFinite = false;
        if (outL[i - 1] <= 0.0f && outL[i] > 0.0f)
            ++crossings;
    }
    check(allFinite, "resampled output contains only finite samples");
    const double measuredHz = static_cast<double>(crossings) * dstSr / 45000.0;
    check(std::abs(measuredHz - freq) < 2.0, "44.1k->48k resampled sine frequency within 2 Hz of 440 Hz");

    // Also test 96 kHz -> 48 kHz downsampling
    roombacking::StreamingResampler down;
    down.reset(96000.0, 48000.0);
    std::vector<float> hiL(4096), hiR(4096), loL(4096), loR(4096);
    for (int i = 0; i < 4096; ++i) {
        hiL[static_cast<std::size_t>(i)] = 0.5f * static_cast<float>(std::sin(kTwoPi * 1000.0 * i / 96000.0));
        hiR[static_cast<std::size_t>(i)] = hiL[static_cast<std::size_t>(i)];
    }
    int consumed = 0;
    const int produced = down.process(hiL.data(), hiR.data(), 4096, consumed, loL.data(), loR.data(), 4096);
    check(produced > 2000 && produced <= 2050, "96k->48k produces ~half the frames");
}

void testEnginePlaybackSeekLoopAndEof()
{
    roombacking::BackingTrackEngine engine;
    engine.prepare(48000.0, 256);

    // Invalid sources should be rejected cleanly
    check(!engine.setSource(nullptr), "null source rejected");
    check(!engine.setSource(std::make_shared<SineDecodeSource>(0.0, 2, 1000, 440.0)), "zero sample rate rejected");
    check(!engine.setSource(std::make_shared<SineDecodeSource>(48000.0, 0, 1000, 440.0)), "zero channels rejected");
    check(!engine.setSource(std::make_shared<SineDecodeSource>(48000.0, 2, 0, 440.0)), "zero length rejected");
    check(!engine.hasTrack(), "no track after invalid loads");

    // Load a 0.5s ramp at 48 kHz
    auto ramp = std::make_shared<RampDecodeSource>(48000.0, 24000);
    check(engine.setSource(ramp), "valid ramp source accepted");
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 16000);
    check(std::abs(engine.getDurationSeconds() - 0.5) < 1e-4, "duration is 0.5s");

    engine.play();
    std::vector<float> bufL(256), bufR(256);
    check(engine.processBlock(bufL.data(), bufR.data(), 256), "processBlock returns active while playing");
    // Anti-click fade-in: first sample starts at 0.0f
    check(std::abs(bufL[0]) < 1e-5f, "first sample after start ramps from 0");

    // Seek to 0.25s (halfway => ramp value ~0.5)
    engine.seekToSeconds(0.25);
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 4096);

    // Run 2 blocks (512 samples > 240 samples 5ms ramp) so ramp reaches 1.0
    engine.processBlock(bufL.data(), bufR.data(), 256);
    engine.processBlock(bufL.data(), bufR.data(), 256);
    check(std::abs(bufL[255] - 0.521f) < 0.02f, "seeked audio values match middle of ramp");
    check(engine.getCurrentSeconds() > 0.25 && engine.getCurrentSeconds() < 0.30,
          "current seconds tracks seek position");

    // Drain to EOF with looping OFF
    int safety = 0;
    while (engine.isPlaying() && safety++ < 200)
        engine.processBlock(bufL.data(), bufR.data(), 256);
    check(!engine.isPlaying(), "playback stops automatically at EOF when loop is off");

    // Enable loop and press play (should restart from 0 and keep playing past 0.5s)
    engine.setLooping(true);
    engine.play();
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 4096);
    for (int b = 0; b < 150; ++b) {
        engine.processBlock(bufL.data(), bufR.data(), 256);
        if (b % 20 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(engine.isPlaying(), "playback continues past 0.5s when loop is on");

    // Pause should smoothly ramp down and return false once silent
    engine.pause();
    engine.processBlock(bufL.data(), bufR.data(), 256); // 256 > 240 (5ms ramp)
    const bool activeAfterFade = engine.processBlock(bufL.data(), bufR.data(), 256);
    check(!activeAfterFade, "processBlock returns false after pause fade-out completes");
}

void testDeclickRampsOnSeekTrackChangeAndEof()
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    // 5 ms ramp at 48 kHz = 240 samples -> max single-sample step for 0.8 amplitude is ~0.00333.
    constexpr float kMaxAllowedStep = 0.02f;

    auto checkSmoothStream = [&](const std::vector<float>& samples, const char* label) {
        float maxStep = 0.0f;
        for (std::size_t i = 1; i < samples.size(); ++i)
            maxStep = std::max(maxStep, std::abs(samples[i] - samples[i - 1]));
        check(maxStep < kMaxAllowedStep, label);
    };

    // 1. Seek while playing steady +0.8/-0.8 DC -> crossfade should have no hard cut
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 48000, 0.8f, -0.8f);
        check(engine.setSource(src), "declick seek: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 8192);
        engine.play();

        std::vector<float> l(kBlock), r(kBlock), streamL, streamR;
        for (int b = 0; b < 4; ++b) {
            engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }
        check(std::abs(streamL.back() - 0.8f) < 1e-3f, "declick seek: reached steady 0.8 before seek");

        engine.seekToSeconds(0.5);
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 4096);

        for (int b = 0; b < 4; ++b) {
            engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }
        checkSmoothStream(streamL, "declick seek: L channel has no hard cut");
        checkSmoothStream(streamR, "declick seek: R channel has no hard cut");
    }

    // 2. Track change (setSource) while playing -> smooth fade-out to 0 with no hard cut
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src1 = std::make_shared<ConstantDecodeSource>(kSr, 48000, 0.8f, -0.8f);
        check(engine.setSource(src1), "declick track change: src1 loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 8192);
        engine.play();

        std::vector<float> l(kBlock), r(kBlock), streamL, streamR;
        for (int b = 0; b < 4; ++b) {
            engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }

        auto src2 = std::make_shared<ConstantDecodeSource>(kSr, 48000, -0.5f, 0.5f);
        check(engine.setSource(src2), "declick track change: src2 loaded");
        waitForGeneration(engine, engine.requestedGeneration());

        bool activeAfter = false;
        for (int b = 0; b < 4; ++b) {
            activeAfter = engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }
        checkSmoothStream(streamL, "declick track change: L channel has no hard cut");
        checkSmoothStream(streamR, "declick track change: R channel has no hard cut");
        check(!activeAfter && std::abs(streamL.back()) < 1e-6f, "declick track change: fades cleanly to silence");
    }

    // 3. Mid-block EOF (len = 256 * 4 + 100) -> smooth fade-out to 0 with no hard cut
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, kBlock * 4 + 100, 0.8f, -0.8f);
        check(engine.setSource(src), "declick mid-block EOF: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, static_cast<std::size_t>(kBlock * 4 + 100));
        engine.play();

        std::vector<float> l(kBlock), r(kBlock), streamL, streamR;
        for (int b = 0; b < 10; ++b) {
            engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }
        checkSmoothStream(streamL, "declick mid-block EOF: L channel has no hard cut");
        checkSmoothStream(streamR, "declick mid-block EOF: R channel has no hard cut");
        check(!engine.isPlaying() && std::abs(streamL.back()) < 1e-6f, "declick mid-block EOF: stops and reaches 0");
    }

    // 4. Exact block-boundary EOF (len = 256 * 4) -> smooth fade-out to 0 with no hard cut
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, kBlock * 4, 0.8f, -0.8f);
        check(engine.setSource(src), "declick block-boundary EOF: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, static_cast<std::size_t>(kBlock * 4));
        engine.play();

        std::vector<float> l(kBlock), r(kBlock), streamL, streamR;
        for (int b = 0; b < 10; ++b) {
            engine.processBlock(l.data(), r.data(), kBlock);
            streamL.insert(streamL.end(), l.begin(), l.end());
            streamR.insert(streamR.end(), r.begin(), r.end());
        }
        checkSmoothStream(streamL, "declick block-boundary EOF: L channel has no hard cut");
        checkSmoothStream(streamR, "declick block-boundary EOF: R channel has no hard cut");
        check(!engine.isPlaying() && std::abs(streamL.back()) < 1e-6f,
              "declick block-boundary EOF: stops and reaches 0");
    }
}

class GatedDecodeSource final : public roombacking::IDecodeSource
{
public:
    GatedDecodeSource(double sr, int64_t lenFrames, float valL, float valR)
        : sr_(sr), len_(lenFrames), valL_(valL), valR_(valR), ownerThread_(std::this_thread::get_id())
    {
    }

    // Blocks the decode loader thread before it can publish the generation acknowledgement.
    double sampleRate() const noexcept override
    {
        if (std::this_thread::get_id() != ownerThread_) {
            decodeEntered_.store(true, std::memory_order_release);
            while (!releaseDecode_.load(std::memory_order_acquire))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return sr_;
    }
    int numChannels() const noexcept override { return 2; }
    int64_t totalLengthFrames() const noexcept override { return len_; }
    int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) override
    {
        if (startFrame < 0 || startFrame >= len_ || numFrames <= 0)
            return 0;
        const int n = static_cast<int>(std::min<int64_t>(numFrames, len_ - startFrame));
        for (int i = 0; i < n; ++i) {
            outL[i] = valL_;
            outR[i] = valR_;
        }
        return n;
    }

    void waitUntilDecodeEntered() const noexcept
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (!decodeEntered_.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void releaseDecode() noexcept { releaseDecode_.store(true, std::memory_order_release); }

private:
    double sr_;
    int64_t len_;
    float valL_;
    float valR_;
    std::thread::id ownerThread_;
    mutable std::atomic<bool> decodeEntered_{false};
    mutable std::atomic<bool> releaseDecode_{false};
};

void testGenerationGateBlocksOldTrackRemnants()
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    roombacking::BackingTrackEngine engine;
    engine.prepare(kSr, kBlock);

    auto oldSrc = std::make_shared<ConstantDecodeSource>(kSr, static_cast<int64_t>(kSr * 4), 0.8f, 0.8f);
    check(engine.setSource(oldSrc), "gate: old source loaded");
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 8192);
    engine.play();

    std::vector<float> l(kBlock), r(kBlock);
    for (int b = 0; b < 4; ++b)
        engine.processBlock(l.data(), r.data(), kBlock);
    check(std::abs(l.back() - 0.8f) < 1e-3f, "gate: old track reached steady state");

    auto newSrc = std::make_shared<GatedDecodeSource>(kSr, static_cast<int64_t>(kSr * 2), -0.5f, -0.5f);
    check(engine.setSource(newSrc), "gate: new source accepted");
    newSrc->waitUntilDecodeEntered();
    check(engine.acknowledgedGeneration() != engine.requestedGeneration(),
          "gate: generation is unaligned while decode blocked");
    const uint64_t eosBefore = engine.eosGeneration();

    // While unaligned, processBlock must fade the previous sample to silence via declick and
    // must NOT pop stale old-track samples from the playback ring.
    const bool active = engine.processBlock(l.data(), r.data(), kBlock);
    check(active, "gate: declick tail reports active");
    check(std::abs(l[0] - 0.8f) < 0.02f, "gate: fade starts from previous old sample");
    float maxStep = 0.0f;
    float maxAbsTail = 0.0f;
    for (int i = 1; i < kBlock; ++i) {
        maxStep = std::max(maxStep, std::abs(l[static_cast<std::size_t>(i)] - l[static_cast<std::size_t>(i - 1)]));
        if (i >= 300)
            maxAbsTail = std::max(maxAbsTail, std::abs(l[static_cast<std::size_t>(i)]));
    }
    check(maxStep < 0.02f, "gate: fade has no hard cut");
    check(maxAbsTail < 1e-6f, "gate: output is silent after declick completes");
    check(std::abs(l[kBlock - 1]) < 1e-6f && std::abs(r[kBlock - 1]) < 1e-6f, "gate: block ends in silence");
    check(engine.eosGeneration() == eosBefore, "gate: blocked generation does not bump EOS");

    // Release the decode thread; once acknowledged and buffered, the new track plays cleanly.
    newSrc->releaseDecode();
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 4096);
    engine.play();
    for (int b = 0; b < 4; ++b)
        engine.processBlock(l.data(), r.data(), kBlock);
    check(std::abs(l.back() + 0.5f) < 0.02f, "gate: new track plays after acknowledgement");
}

void testPreparePreservesTimestampOnSampleRateChange()
{
    roombacking::BackingTrackEngine engine;
    engine.prepare(48000.0, 256);
    auto src = std::make_shared<ConstantDecodeSource>(48000.0, 48000 * 10, 0.5f, 0.5f);
    check(engine.setSource(src), "sr change: source loaded");
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 8192);
    engine.play();

    std::vector<float> l(256), r(256);
    for (int b = 0; b < 50; ++b) {
        if (engine.bufferedSamples() < 256)
            waitForBuffered(engine, 4096);
        engine.processBlock(l.data(), r.data(), 256);
    }
    const double before = engine.getCurrentSeconds();
    check(before > 0.2 && before < 0.35, "sr change: played ~0.27s at 48 kHz");

    engine.prepare(44100.0, 256);
    const double after = engine.getCurrentSeconds();
    check(std::abs(after - before) < 0.002,
          "sr change: timestamp preserved using previous sample rate before exchange");
    waitForGeneration(engine, engine.requestedGeneration());
    check(std::abs(engine.getCurrentSeconds() - before) < 0.002,
          "sr change: seek target remains at preserved timestamp after generation ack");
}

void testEosGenerationOnlyOnTrueEof()
{
    roombacking::BackingTrackEngine engine;
    engine.prepare(48000.0, 256);
    auto shortSrc = std::make_shared<ConstantDecodeSource>(48000.0, 512, 0.5f, 0.5f);
    check(engine.setSource(shortSrc), "eos: short source loaded");
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 512);
    check(engine.eosGeneration() == 0, "eos: starts at zero");
    engine.play();

    std::vector<float> l(256), r(256);
    int guard = 0;
    while (engine.isPlaying() && guard++ < 20)
        engine.processBlock(l.data(), r.data(), 256);
    check(!engine.isPlaying(), "eos: short track stopped at true EOF");
    check(engine.eosGeneration() == 1, "eos: generation bumped exactly once at true EOF");
    for (int b = 0; b < 4; ++b)
        engine.processBlock(l.data(), r.data(), 256);
    check(engine.eosGeneration() == 1, "eos: no repeat bump after EOF drain");

    auto longSrc = std::make_shared<ConstantDecodeSource>(48000.0, 48000 * 5, 0.5f, 0.5f);
    check(engine.setSource(longSrc), "eos: long source loaded");
    waitForGeneration(engine, engine.requestedGeneration());
    waitForBuffered(engine, 4096);
    engine.play();
    for (int b = 0; b < 2; ++b)
        engine.processBlock(l.data(), r.data(), 256);

    engine.pause();
    for (int b = 0; b < 4; ++b)
        engine.processBlock(l.data(), r.data(), 256);
    check(engine.eosGeneration() == 1, "eos: pause never bumps generation");

    engine.play();
    engine.processBlock(l.data(), r.data(), 256);
    engine.releaseResources();
    for (int b = 0; b < 4; ++b)
        engine.processBlock(l.data(), r.data(), 256);
    check(engine.eosGeneration() == 1, "eos: releaseResources never bumps generation");
    check(!engine.isPlaying(), "eos: releaseResources stops playback");
    engine.shutdown();
}

void testPlaylistPersistenceModesAndMissingSkip()
{
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() / ("sonoroom_backing_pl_test_" + std::to_string(stamp));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string pathA = (dir / "a.wav").string();
    const std::string pathB = (dir / "b.wav").string();
    const std::string pathC = (dir / "c.wav").string();
    const std::string missing = (dir / "missing.wav").string();
    for (const auto& p : {pathA, pathB, pathC}) {
        std::ofstream f(fs::u8path(p), std::ios::binary);
        f << "seg";
    }
    const std::string jsonPath = (dir / "backing_playlist.json").string();

    roombacking::BackingPlaylistModel model;
    check(model.addTrack(pathA) == 0, "playlist: add A");
    check(model.addTracks({pathB, pathC}) == 1, "playlist: multi-add B,C");
    check(model.trackCount() == 3, "playlist: three tracks");
    model.setSelectedIndex(1);
    model.setPlaybackMode(roombacking::BackingPlaybackMode::RepeatPlaylist);
    model.setVolume(0.45);
    check(model.moveTrackUp(2), "playlist: move C up");
    check(model.trackPath(0) == pathA && model.trackPath(1) == pathC && model.trackPath(2) == pathB,
          "playlist: reorder keeps track entries");
    check(model.selectedIndex() == 2 && model.trackPath(model.selectedIndex()) == pathB,
          "playlist: selected index follows moved track");
    check(model.saveToFile(jsonPath), "playlist: save to json");

    roombacking::BackingPlaylistModel loaded;
    check(loaded.loadFromFile(jsonPath), "playlist: load from json");
    check(loaded.trackCount() == 3, "playlist: loaded count");
    check(loaded.trackPath(0) == pathA && loaded.trackPath(1) == pathC && loaded.trackPath(2) == pathB,
          "playlist: loaded order");
    check(loaded.selectedIndex() == 2 && loaded.trackPath(loaded.selectedIndex()) == pathB,
          "playlist: loaded selected index");
    check(loaded.playbackMode() == roombacking::BackingPlaybackMode::RepeatPlaylist, "playlist: loaded mode");
    check(std::abs(loaded.volume() - 0.45) < 1e-6, "playlist: loaded volume");

    roombacking::BackingPlaylistModel skip;
    skip.addTrack(missing);
    skip.addTrack(pathB);
    skip.addTrack(pathC);
    check(skip.isMissing(0) && !skip.isMissing(1) && !skip.isMissing(2), "playlist: missing file detection");
    check(skip.firstPlayableIndex() == 1, "playlist: first playable skips missing file");
    check(skip.nextIndexForMode(0, roombacking::BackingPlaybackMode::StopAtEnd) == -1, "playlist: StopAtEnd stops");
    check(skip.nextIndexForMode(0, roombacking::BackingPlaybackMode::Continue) == 1,
          "playlist: Continue skips missing file");
    check(skip.nextIndexForMode(1, roombacking::BackingPlaybackMode::Continue) == 2,
          "playlist: Continue advances to next");
    check(skip.nextIndexForMode(2, roombacking::BackingPlaybackMode::Continue) == -1,
          "playlist: Continue stops at end");
    check(skip.nextIndexForMode(1, roombacking::BackingPlaybackMode::RepeatOne) == 1,
          "playlist: RepeatOne repeats current track");
    check(skip.nextIndexForMode(0, roombacking::BackingPlaybackMode::RepeatOne) == -1,
          "playlist: RepeatOne does not repeat missing track");
    check(skip.nextIndexForMode(0, roombacking::BackingPlaybackMode::RepeatPlaylist) == 1,
          "playlist: RepeatPlaylist skips missing first track");
    check(skip.nextIndexForMode(2, roombacking::BackingPlaybackMode::RepeatPlaylist) == 1,
          "playlist: RepeatPlaylist wraps while skipping missing file");
    skip.clear();
    check(skip.trackCount() == 0 && skip.selectedIndex() == -1, "playlist: clear resets tracks and selection");

    fs::remove_all(dir, ec);
}

void testConcurrentSeekStressTSan()
{
    // Exercise concurrent UI seeks/play/pause/rate changes against a live audio consumer thread
    // to verify 100% TSan cleanliness.
    roombacking::BackingTrackEngine engine;
    engine.prepare(48000.0, 256);
    auto src = std::make_shared<SineDecodeSource>(44100.0, 2, 44100 * 3, 440.0);
    check(engine.setSource(src), "loaded 44.1kHz stereo source for TSan stress");
    engine.setLooping(true);
    engine.play();

    std::atomic<bool> stopConsumer{false};
    std::thread audioThread([&] {
        std::vector<float> l(256), r(256);
        while (!stopConsumer.load(std::memory_order_acquire)) {
            engine.processBlock(l.data(), r.data(), 256);
            for (int i = 0; i < 256; ++i) {
                if (!std::isfinite(l[static_cast<std::size_t>(i)]) || !std::isfinite(r[static_cast<std::size_t>(i)]))
                    ++gFailures;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });

    for (int i = 0; i < 40; ++i) {
        engine.seekToNormalized(static_cast<double>(i % 10) * 0.1);
        if (i % 7 == 0)
            engine.pause();
        else if (i % 7 == 2)
            engine.play();
        if (i == 20)
            engine.prepare(44100.0, 256);
        if (i == 30)
            engine.prepare(48000.0, 256);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }

    stopConsumer.store(true, std::memory_order_release);
    audioThread.join();
    engine.shutdown();
}

long long readVoluntaryContextSwitches()
{
#if defined(_WIN32)
    return -1;
#else
    struct rusage usage = {};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return -1;
    return static_cast<long long>(usage.ru_nvcsw);
#endif
}

void testLazyThreadStartAndIdleTransitions()
{
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    std::vector<float> l(kBlock), r(kBlock);

    // Unloaded engine: the background decode thread is never created; destruction must not hang.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        check(!engine.hasTrack(), "lazy: unloaded engine has no track");
        check(!engine.processBlock(l.data(), r.data(), kBlock), "lazy: unloaded processBlock stays silent");
        engine.setLooping(true);
        engine.setLooping(false);
        engine.stop();
        engine.clearSource();
    }

    // Paused with a full ring: play() must wake the idle decoder so it keeps refilling while consuming.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 48000 * 10, 0.5f, -0.5f);
        check(engine.setSource(src), "idle wake: long source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 250000, 3000);
        check(engine.bufferedSamples() >= 250000, "idle wake: preloaded ring fills while paused");

        engine.play();
        for (int b = 0; b < 200; ++b)
            engine.processBlock(l.data(), r.data(), kBlock);
        check(std::abs(l.back() - 0.5f) < 1e-3f, "idle wake: resumed playback renders steady audio");
        // 200 blocks drain ~51200 frames; without a wake/refill the ring stays below 240000.
        waitForBuffered(engine, 240000, 2000);
        check(engine.bufferedSamples() >= 240000, "idle wake: play() woke decoder to refill ring");
    }

    // Decoding to EOF then calling only setLooping(true) must wake the idle decoder.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 4096, 0.5f, 0.5f);
        check(engine.setSource(src), "loop resume: short source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 4096);
        engine.play();
        int guard = 0;
        while (engine.isPlaying() && guard++ < 20)
            engine.processBlock(l.data(), r.data(), kBlock);
        check(!engine.isPlaying() && engine.eosGeneration() == 1, "loop resume: reached playback EOF");
        const uint64_t eosBefore = engine.eosGeneration();

        engine.setLooping(true); // no play(), no seek(): must wake the EOF-idle decode thread
        waitForBuffered(engine, 8192, 2000);
        check(engine.bufferedSamples() >= 8192, "loop resume: setLooping(true) alone resumed decoding");
        check(engine.eosGeneration() == eosBefore, "loop resume: resuming decode does not bump EOS");

        engine.play();
        waitForGeneration(engine, engine.requestedGeneration());
        // Sync the consumer-side discard so the producer can see the freed ring space and refill.
        engine.processBlock(l.data(), r.data(), kBlock);
        waitForBuffered(engine, 4096, 2000);
        for (int b = 0; b < 8; ++b)
            engine.processBlock(l.data(), r.data(), kBlock);
        check(std::abs(l.back() - 0.5f) < 0.02f, "loop resume: playback works after loop resume");
    }

    // clearSource() followed by setSource() reuses the lazily-started thread cleanly.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto srcA = std::make_shared<ConstantDecodeSource>(kSr, 48000 * 4, 0.5f, 0.5f);
        check(engine.setSource(srcA), "clear/set: source A loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 8192);
        engine.play();

        engine.clearSource();
        check(!engine.hasTrack() && !engine.isPlaying(), "clear/set: clearSource clears playback state");
        waitForGeneration(engine, engine.requestedGeneration());
        check(!engine.hasTrack() && engine.bufferedSamples() == 0, "clear/set: decoder discards buffered audio");

        auto srcB = std::make_shared<ConstantDecodeSource>(kSr, 48000 * 4, -0.5f, -0.5f);
        check(engine.setSource(srcB), "clear/set: source B loaded on same engine");
        waitForGeneration(engine, engine.requestedGeneration());
        engine.play();
        // Sync the consumer-side discard so the producer can see the freed ring space and refill.
        engine.processBlock(l.data(), r.data(), kBlock);
        waitForBuffered(engine, 8192, 2000);
        for (int b = 0; b < 8; ++b)
            engine.processBlock(l.data(), r.data(), kBlock);
        check(std::abs(l.back() + 0.5f) < 0.02f, "clear/set: source B plays after clear+set");
    }
}

void testIdleWakeupRegression()
{
#if defined(_WIN32)
    std::cout << "test_room_backing_track: ru_nvcsw idle-wake regression skipped on Windows\n";
#else
    constexpr double kSr = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kWindowMs = 500;
    constexpr long long kMaxIdleSwitches = 10;

    auto measureIdleSwitches = [](const char* label, int windowMs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25)); // let the decode loop enter its idle wait
        const long long before = readVoluntaryContextSwitches();
        std::this_thread::sleep_for(std::chrono::milliseconds(windowMs));
        const long long after = readVoluntaryContextSwitches();
        const long long diff = after - before;
        std::cout << "idle wake [" << label << "]: " << diff << " voluntary context switches in " << windowMs
                  << " ms\n";
        return diff;
    };

    // 1. Unloaded engine: no decode thread exists at all.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        check(measureIdleSwitches("unloaded", kWindowMs) < kMaxIdleSwitches,
              "idle wake: unloaded engine does not poll");
    }

    // 2. Paused with a full ring.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 48000 * 10, 0.5f, 0.5f);
        check(engine.setSource(src), "idle wake paused-full: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 250000, 3000);
        check(measureIdleSwitches("paused-full", kWindowMs) < kMaxIdleSwitches,
              "idle wake: paused full ring does not poll");
    }

    // 3. EOF idle.
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 4096, 0.5f, 0.5f);
        check(engine.setSource(src), "idle wake EOF: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 4096);
        check(measureIdleSwitches("eof", kWindowMs) < kMaxIdleSwitches, "idle wake: EOF idle state does not poll");
    }

    // 4. After clearSource().
    {
        roombacking::BackingTrackEngine engine;
        engine.prepare(kSr, kBlock);
        auto src = std::make_shared<ConstantDecodeSource>(kSr, 48000 * 10, 0.5f, 0.5f);
        check(engine.setSource(src), "idle wake cleared: source loaded");
        waitForGeneration(engine, engine.requestedGeneration());
        waitForBuffered(engine, 8192);
        engine.clearSource();
        waitForGeneration(engine, engine.requestedGeneration());
        check(measureIdleSwitches("cleared", kWindowMs) < kMaxIdleSwitches, "idle wake: cleared engine does not poll");
    }
#endif
}

} // namespace

int main()
{
    testRingBufferWrapAroundAndDiscard();
    testResamplerAccuracy();
    testEnginePlaybackSeekLoopAndEof();
    testDeclickRampsOnSeekTrackChangeAndEof();
    testGenerationGateBlocksOldTrackRemnants();
    testPreparePreservesTimestampOnSampleRateChange();
    testEosGenerationOnlyOnTrueEof();
    testPlaylistPersistenceModesAndMissingSkip();
    testLazyThreadStartAndIdleTransitions();
    testIdleWakeupRegression();
    testConcurrentSeekStressTSan();

    if (gFailures > 0) {
        std::cerr << "test_room_backing_track: " << gFailures << " failure(s)\n";
        return 1;
    }
    std::cout << "test_room_backing_track: all tests passed\n";
    return 0;
}
