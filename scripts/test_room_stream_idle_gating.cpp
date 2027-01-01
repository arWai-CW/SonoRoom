// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Processor-level integration, regression, and micro-benchmark test for dual-layer
// consumer-demand gating of idle SelfStream and StreamMix DSP pipelines.

#include "../Source/SonobusPluginProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <vector>

#if JUCE_MAC
namespace juce
{
extern void initialiseNSApplication();
}
#endif

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

struct TimingStats {
    double meanUs = 0.0;
    double p50Us = 0.0;
    double p95Us = 0.0;
    double p99Us = 0.0;
};

double percentile(const std::vector<double>& sorted, double p) noexcept
{
    if (sorted.empty())
        return 0.0;
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(idx));
    const std::size_t hi = std::min(lo + 1, sorted.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

TimingStats benchmarkProcessBlock(SonobusAudioProcessor& processor, int blockSize, bool externalConsumerActive,
                                  int warmupIters, int measureIters)
{
    processor.setRateAndBufferSizeDetails(48000.0, blockSize);
    processor.prepareToPlay(48000.0, blockSize);
    processor.setMasterInsertTarget(SonobusAudioProcessor::MasterInsertTarget::StreamMix);
    processor.setMasterMonitorStreamMixEnabled(false);
    processor.setSelfStreamAudition(false);
    processor.setSelfStreamMuted(false);
    processor.setSelfStreamGain(1.0f);
    processor.setSelfStreamPan(0.0f);

    const int channels = juce::jmax(processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels());
    const int inChannels = processor.getMainBusNumInputChannels();
    juce::AudioBuffer<float> source(channels, blockSize);
    juce::AudioBuffer<float> audio(channels, blockSize);
    juce::MidiBuffer midi;

    constexpr double kTwoPi = 6.28318530717958647692;
    source.clear();
    for (int ch = 0; ch < inChannels; ++ch) {
        auto* dst = source.getWritePointer(ch);
        for (int i = 0; i < blockSize; ++i)
            dst[i] =
                0.35f * static_cast<float>(std::sin(kTwoPi * (440.0 + 110.0 * ch) * static_cast<double>(i) / 48000.0));
    }

    const auto runOne = [&] {
        for (int ch = 0; ch < channels; ++ch)
            audio.copyFrom(ch, 0, source, ch, 0, blockSize);
        processor.beginStreamOutputBlock(externalConsumerActive);
        processor.processBlock(audio, midi);
        if (externalConsumerActive)
            processor.consumeStreamMix(blockSize, [](auto) {});
    };

    for (int i = 0; i < warmupIters; ++i)
        runOne();

    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(measureIters));
    double sumUs = 0.0;
    for (int i = 0; i < measureIters; ++i) {
        for (int ch = 0; ch < channels; ++ch)
            audio.copyFrom(ch, 0, source, ch, 0, blockSize);
        processor.beginStreamOutputBlock(externalConsumerActive);
        const auto t0 = std::chrono::steady_clock::now();
        processor.processBlock(audio, midi);
        const auto t1 = std::chrono::steady_clock::now();
        if (externalConsumerActive)
            processor.consumeStreamMix(blockSize, [](auto) {});
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        samples.push_back(us);
        sumUs += us;
    }

    std::sort(samples.begin(), samples.end());
    TimingStats stats;
    stats.meanUs = sumUs / static_cast<double>(measureIters);
    stats.p50Us = percentile(samples, 0.50);
    stats.p95Us = percentile(samples, 0.95);
    stats.p99Us = percentile(samples, 0.99);
    return stats;
}

void runFunctionalAndRegressionTests(SonobusAudioProcessor& processor)
{
    constexpr int kBlockSize = 128;
    processor.setRateAndBufferSizeDetails(48000.0, kBlockSize);
    processor.prepareToPlay(48000.0, kBlockSize);

    const int channels = juce::jmax(processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels());
    juce::AudioBuffer<float> audio(channels, kBlockSize);
    juce::MidiBuffer midi;

    const auto fillAndRun = [&](float level, bool externalConsumer, bool callBeginBlock = true) {
        audio.clear();
        for (int ch = 0; ch < processor.getMainBusNumInputChannels(); ++ch)
            for (int i = 0; i < kBlockSize; ++i)
                audio.setSample(ch, i, level);
        if (callBeginBlock)
            processor.beginStreamOutputBlock(externalConsumer);
        processor.processBlock(audio, midi);
    };

    // Default DAW plugin behavior: beginStreamOutputBlock is never called -> external consumer defaults to false.
    require(!processor.isExternalStreamConsumerActive(), "Default externalStreamConsumerActive must be false");
    processor.setMasterInsertTarget(SonobusAudioProcessor::MasterInsertTarget::StreamMix);
    processor.setMasterMonitorStreamMixEnabled(false);
    processor.setSelfStreamAudition(false);
    processor.setSelfStreamMuted(false);
    processor.setSelfStreamGain(1.0f);
    processor.setSelfStreamPan(0.0f);
    processor.resetSelfStreamLoudness();

    // 1. Idle DAW plugin: no SelfStream DSP, no LUFS update, no StreamMix published.
    for (int i = 0; i < 8; ++i) {
        fillAndRun(0.3f, false, false);
        require(!processor.consumeStreamMix(kBlockSize, [](auto) {}),
                "Idle DAW plugin must not publish streamMixBuffer");
        float peakL = -1.0f, peakR = -1.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL == 0.0f && peakR == 0.0f, "Idle DAW plugin must report zero SelfStream peaks");
    }
    require(std::isinf(processor.getSelfStreamIntegratedLufs()) && processor.getSelfStreamIntegratedLufs() < 0.0f,
            "Idle DAW plugin must not advance SelfStream LUFS meter");

    // 2. Wake up via external stream consumer (OBS Direct / virtual output).
    fillAndRun(0.3f, true, true);
    require(processor.isExternalStreamConsumerActive(), "beginStreamOutputBlock(true) must set consumer active");
    float firstSample = 0.0f;
    float lastSample = 0.0f;
    float maxSample = 0.0f;
    const bool gotMix = processor.consumeStreamMix(kBlockSize, [&](float* const* ch) {
        firstSample = std::abs(ch[0][0]);
        lastSample = std::abs(ch[0][kBlockSize - 1]);
        for (int i = 0; i < kBlockSize; ++i)
            maxSample = std::max(maxSample, std::abs(ch[0][i]));
    });
    require(gotMix, "Active external consumer must publish streamMixBuffer");
    require(maxSample > 0.05f, "Active external consumer streamMixBuffer must contain audio");
    require(firstSample < lastSample, "SelfStream wakeup must smoothly ramp gain from zero");
    {
        float peakL = 0.0f, peakR = 0.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL > 0.05f && peakR > 0.05f, "Active external consumer must report non-zero SelfStream peaks");
    }

    // 3. External consumer active + SelfStream muted -> StreamMix still published, SelfStream skipped.
    processor.setSelfStreamMuted(true);
    fillAndRun(0.3f, true, true);
    require(processor.consumeStreamMix(kBlockSize, [](auto) {}),
            "External consumer must still publish streamMixBuffer when SelfStream is muted");
    {
        float peakL = -1.0f, peakR = -1.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL == 0.0f && peakR == 0.0f, "Muted SelfStream must report zero peaks");
    }
    processor.setSelfStreamMuted(false);

    // 4. Return to idle after external consumer stops.
    fillAndRun(0.3f, false, true);
    require(!processor.consumeStreamMix(kBlockSize, [](auto) {}),
            "Stopping external consumer must return StreamMix to idle");
    {
        float peakL = -1.0f, peakR = -1.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL == 0.0f && peakR == 0.0f, "Stopping external consumer must return SelfStream to idle");
    }

    // 5. SelfStream Audition only -> SelfStream active, StreamMix still idle.
    processor.setSelfStreamAudition(true);
    fillAndRun(0.3f, false, true);
    require(!processor.consumeStreamMix(kBlockSize, [](auto) {}), "SelfStream Audition alone must keep StreamMix idle");
    {
        float peakL = 0.0f, peakR = 0.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL > 0.05f && peakR > 0.05f, "SelfStream Audition must wake SelfStream DSP");
    }
    processor.setSelfStreamAudition(false);

    // 6. Monitor StreamMix on StreamMix target vs LocalOutput target.
    processor.setMasterMonitorStreamMixEnabled(true);
    processor.setMasterInsertTarget(SonobusAudioProcessor::MasterInsertTarget::LocalOutput);
    fillAndRun(0.3f, false, true);
    require(!processor.consumeStreamMix(kBlockSize, [](auto) {}),
            "Monitor StreamMix on LocalOutput target must keep StreamMix idle");
    {
        float peakL = -1.0f, peakR = -1.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL == 0.0f && peakR == 0.0f, "Monitor StreamMix on LocalOutput target must keep SelfStream idle");
    }

    processor.setMasterInsertTarget(SonobusAudioProcessor::MasterInsertTarget::StreamMix);
    fillAndRun(0.3f, false, true);
    require(processor.consumeStreamMix(kBlockSize, [](auto) {}),
            "Monitor StreamMix on StreamMix target must wake StreamMix");
    {
        float peakL = 0.0f, peakR = 0.0f;
        processor.getSelfStreamPeaks(peakL, peakR);
        require(peakL > 0.05f && peakR > 0.05f, "Monitor StreamMix on StreamMix target must wake SelfStream");
    }
    processor.setMasterMonitorStreamMixEnabled(false);

    // 7. Cleanly return to idle.
    fillAndRun(0.3f, false, true);
    require(!processor.consumeStreamMix(kBlockSize, [](auto) {}), "Final idle check must not publish StreamMix");
}
} // namespace

int main(int argc, char** argv)
{
    bool runBench = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--bench") == 0)
            runBench = true;
    }

    juce::ScopedJuceInitialiser_GUI juceInitialiser;
#if JUCE_MAC
    juce::initialiseNSApplication();
#endif

    auto ownedProcessor = std::make_unique<SonobusAudioProcessor>();
    auto& processor = *ownedProcessor;

    runFunctionalAndRegressionTests(processor);

    if (runBench) {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "SonobusAudioProcessor::processBlock() idle vs active stream benchmark (@ 48 kHz)\n";
        for (const int blockSize : {64, 128}) {
            const auto idle = benchmarkProcessBlock(processor, blockSize, false, 200, 4000);
            const auto active = benchmarkProcessBlock(processor, blockSize, true, 200, 4000);
            const double meanReductionPct = active.meanUs > 0.0 ? (1.0 - idle.meanUs / active.meanUs) * 100.0 : 0.0;
            const double p99ReductionPct = active.p99Us > 0.0 ? (1.0 - idle.p99Us / active.p99Us) * 100.0 : 0.0;
            std::cout << "  block=" << blockSize << ":\n"
                      << "    idle   (gated): mean=" << idle.meanUs << " us, p50=" << idle.p50Us
                      << " us, p95=" << idle.p95Us << " us, p99=" << idle.p99Us << " us\n"
                      << "    active (full) : mean=" << active.meanUs << " us, p50=" << active.p50Us
                      << " us, p95=" << active.p95Us << " us, p99=" << active.p99Us << " us\n"
                      << "    reduction     : mean=" << meanReductionPct << "%, p99=" << p99ReductionPct << "%\n";
        }
    }

    processor.releaseResources();
    std::cout << "test_room_stream_idle_gating passed\n";
    return 0;
}
