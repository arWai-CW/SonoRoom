// Standalone C++17 unit tests for Source/RoomBackingTrackCore.h
// Covers lock-free SPSC PlaybackRingBuffer, generation-counter seek/reset,
// 44.1kHz<->48kHz & 96kHz->48kHz resampling accuracy, loop/EOF handling,
// anti-click fade ramps, invalid source error handling, and TSan concurrency stress.

#include "../Source/RoomBackingTrackCore.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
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

} // namespace

int main()
{
    testRingBufferWrapAroundAndDiscard();
    testResamplerAccuracy();
    testEnginePlaybackSeekLoopAndEof();
    testDeclickRampsOnSeekTrackChangeAndEof();
    testConcurrentSeekStressTSan();

    if (gFailures > 0) {
        std::cerr << "test_room_backing_track: " << gFailures << " failure(s)\n";
        return 1;
    }
    std::cout << "test_room_backing_track: all tests passed\n";
    return 0;
}
