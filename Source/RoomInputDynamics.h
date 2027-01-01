// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Zero-latency built-in JUCE DSP input dynamics processor (Noise Gate + Compressor)
// for the SonoRoom local input chain.
// - Strictly 0 samples algorithmic lookahead latency.
// - Pre-allocates all DSP state and crossfade scratch buffers in prepare().
// - Lock-free atomic parameter publishing; zero allocations or locks in processBlock().
// - Click-free wet/dry crossfade on enable/bypass transitions and smooth makeup gain ramp.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace roominput
{

enum class InputDynamicsPreset { Bypass = 0, Vocal = 1, Instrument = 2 };

struct InputDynamicsParams {
    bool gateEnabled = false;
    float gateThresholdDb = -42.0f;
    float gateRatio = 6.0f;
    float gateAttackMs = 5.0f;
    float gateReleaseMs = 120.0f;

    bool compEnabled = false;
    float compThresholdDb = -18.0f;
    float compRatio = 3.0f;
    float compAttackMs = 10.0f;
    float compReleaseMs = 100.0f;
    float compMakeupDb = 0.0f;

    static InputDynamicsParams clamped(InputDynamicsParams p) noexcept
    {
        const auto safe = [](float v, float lo, float hi, float fallback) noexcept {
            if (!std::isfinite(v))
                return fallback;
            return std::clamp(v, lo, hi);
        };
        p.gateThresholdDb = safe(p.gateThresholdDb, -80.0f, 0.0f, -42.0f);
        p.gateRatio = safe(p.gateRatio, 1.0f, 20.0f, 6.0f);
        p.gateAttackMs = safe(p.gateAttackMs, 0.5f, 100.0f, 5.0f);
        p.gateReleaseMs = safe(p.gateReleaseMs, 10.0f, 1000.0f, 120.0f);

        p.compThresholdDb = safe(p.compThresholdDb, -60.0f, 0.0f, -18.0f);
        p.compRatio = safe(p.compRatio, 1.0f, 20.0f, 3.0f);
        p.compAttackMs = safe(p.compAttackMs, 0.5f, 200.0f, 10.0f);
        p.compReleaseMs = safe(p.compReleaseMs, 10.0f, 1000.0f, 100.0f);
        p.compMakeupDb = safe(p.compMakeupDb, 0.0f, 18.0f, 0.0f);
        return p;
    }

    static InputDynamicsParams forPreset(InputDynamicsPreset preset) noexcept
    {
        InputDynamicsParams p;
        switch (preset) {
        case InputDynamicsPreset::Vocal:
            p.gateEnabled = true;
            p.gateThresholdDb = -42.0f;
            p.gateRatio = 6.0f;
            p.gateAttackMs = 4.0f;
            p.gateReleaseMs = 120.0f;
            p.compEnabled = true;
            p.compThresholdDb = -18.0f;
            p.compRatio = 3.5f;
            p.compAttackMs = 8.0f;
            p.compReleaseMs = 100.0f;
            p.compMakeupDb = 0.0f;
            break;
        case InputDynamicsPreset::Instrument:
            p.gateEnabled = true;
            p.gateThresholdDb = -50.0f;
            p.gateRatio = 4.0f;
            p.gateAttackMs = 2.0f;
            p.gateReleaseMs = 180.0f;
            p.compEnabled = true;
            p.compThresholdDb = -14.0f;
            p.compRatio = 2.5f;
            p.compAttackMs = 15.0f;
            p.compReleaseMs = 140.0f;
            p.compMakeupDb = 0.0f;
            break;
        case InputDynamicsPreset::Bypass:
        default:
            p.gateEnabled = false;
            p.compEnabled = false;
            break;
        }
        return p;
    }

    bool operator==(const InputDynamicsParams& o) const noexcept
    {
        return gateEnabled == o.gateEnabled && gateThresholdDb == o.gateThresholdDb && gateRatio == o.gateRatio &&
               gateAttackMs == o.gateAttackMs && gateReleaseMs == o.gateReleaseMs && compEnabled == o.compEnabled &&
               compThresholdDb == o.compThresholdDb && compRatio == o.compRatio && compAttackMs == o.compAttackMs &&
               compReleaseMs == o.compReleaseMs && compMakeupDb == o.compMakeupDb;
    }

    bool operator!=(const InputDynamicsParams& o) const noexcept { return !(*this == o); }
};

class InputDynamicsProcessor
{
public:
    static constexpr int getLatencySamples() noexcept { return 0; }

    InputDynamicsProcessor() { setParams(InputDynamicsParams{}); }

    // Non-RT thread: pre-allocates DSP processors and crossfade scratch buffer.
    void prepare(double sampleRate, int maxBlockSize, int numChannels)
    {
        const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        const int block = std::max(64, maxBlockSize);
        const int chans = std::max(1, numChannels);

        preparedSampleRate = sr;
        preparedBlockSize = block;
        preparedChannels = chans;

        juce::dsp::ProcessSpec spec;
        spec.sampleRate = sr;
        spec.maximumBlockSize = static_cast<juce::uint32>(block);
        spec.numChannels = static_cast<juce::uint32>(chans);

        noiseGate.prepare(spec);
        compressor.prepare(spec);
        wetScratch.setSize(chans, block, false, false, true);
        wetScratch.clear();

        lastGateMix = gateEnabled.load(std::memory_order_acquire) ? 1.0f : 0.0f;
        lastCompMix = compEnabled.load(std::memory_order_acquire) ? 1.0f : 0.0f;
        lastMakeupGain = juce::Decibels::decibelsToGain(compMakeupDb.load(std::memory_order_acquire));
        appliedGeneration = 0;
        smoothedGrDb = 0.0f;
        gainReductionDb.store(0.0f, std::memory_order_relaxed);
    }

    void reset() noexcept
    {
        noiseGate.reset();
        compressor.reset();
        smoothedGrDb = 0.0f;
        gainReductionDb.store(0.0f, std::memory_order_relaxed);
    }

    // UI / control thread: lock-free parameter publishing.
    void setParams(const InputDynamicsParams& raw) noexcept
    {
        const auto p = InputDynamicsParams::clamped(raw);
        gateEnabled.store(p.gateEnabled, std::memory_order_relaxed);
        gateThresholdDb.store(p.gateThresholdDb, std::memory_order_relaxed);
        gateRatio.store(p.gateRatio, std::memory_order_relaxed);
        gateAttackMs.store(p.gateAttackMs, std::memory_order_relaxed);
        gateReleaseMs.store(p.gateReleaseMs, std::memory_order_relaxed);

        compEnabled.store(p.compEnabled, std::memory_order_relaxed);
        compThresholdDb.store(p.compThresholdDb, std::memory_order_relaxed);
        compRatio.store(p.compRatio, std::memory_order_relaxed);
        compAttackMs.store(p.compAttackMs, std::memory_order_relaxed);
        compReleaseMs.store(p.compReleaseMs, std::memory_order_relaxed);
        compMakeupDb.store(p.compMakeupDb, std::memory_order_relaxed);
        paramGeneration.fetch_add(1, std::memory_order_release);
    }

    InputDynamicsParams getParams() const noexcept
    {
        InputDynamicsParams p;
        p.gateEnabled = gateEnabled.load(std::memory_order_acquire);
        p.gateThresholdDb = gateThresholdDb.load(std::memory_order_relaxed);
        p.gateRatio = gateRatio.load(std::memory_order_relaxed);
        p.gateAttackMs = gateAttackMs.load(std::memory_order_relaxed);
        p.gateReleaseMs = gateReleaseMs.load(std::memory_order_relaxed);

        p.compEnabled = compEnabled.load(std::memory_order_acquire);
        p.compThresholdDb = compThresholdDb.load(std::memory_order_relaxed);
        p.compRatio = compRatio.load(std::memory_order_relaxed);
        p.compAttackMs = compAttackMs.load(std::memory_order_relaxed);
        p.compReleaseMs = compReleaseMs.load(std::memory_order_relaxed);
        p.compMakeupDb = compMakeupDb.load(std::memory_order_relaxed);
        return p;
    }

    bool isAnyEnabled() const noexcept
    {
        return gateEnabled.load(std::memory_order_acquire) || compEnabled.load(std::memory_order_acquire);
    }

    float getGainReductionDb() const noexcept { return gainReductionDb.load(std::memory_order_relaxed); }

    int getPreparedChannels() const noexcept { return preparedChannels; }
    int getPreparedBlockSize() const noexcept { return preparedBlockSize; }

    // Audio thread: zero allocations, zero locks, zero lookahead latency.
    void processBlock(juce::AudioBuffer<float>& buffer, int numChannels, int numSamples) noexcept
    {
        if (numChannels <= 0 || numSamples <= 0 || preparedChannels <= 0 || preparedBlockSize <= 0)
            return;

        const int activeChans = std::min({numChannels, buffer.getNumChannels(), preparedChannels});
        if (activeChans <= 0)
            return;

        const uint32_t gen = paramGeneration.load(std::memory_order_acquire);
        const bool gateOn = gateEnabled.load(std::memory_order_relaxed);
        const bool compOn = compEnabled.load(std::memory_order_relaxed);
        const float targetGateMix = gateOn ? 1.0f : 0.0f;
        const float targetCompMix = compOn ? 1.0f : 0.0f;
        const float targetMakeup =
            compOn ? juce::Decibels::decibelsToGain(compMakeupDb.load(std::memory_order_relaxed)) : 1.0f;

        if (gen != appliedGeneration) {
            noiseGate.setThreshold(gateThresholdDb.load(std::memory_order_relaxed));
            noiseGate.setRatio(gateRatio.load(std::memory_order_relaxed));
            noiseGate.setAttack(gateAttackMs.load(std::memory_order_relaxed));
            noiseGate.setRelease(gateReleaseMs.load(std::memory_order_relaxed));

            compressor.setThreshold(compThresholdDb.load(std::memory_order_relaxed));
            compressor.setRatio(compRatio.load(std::memory_order_relaxed));
            compressor.setAttack(compAttackMs.load(std::memory_order_relaxed));
            compressor.setRelease(compReleaseMs.load(std::memory_order_relaxed));
            appliedGeneration = gen;
        }

        const bool gateActiveOrFading = (targetGateMix > 0.0f || lastGateMix > 0.0f);
        const bool compActiveOrFading = (targetCompMix > 0.0f || lastCompMix > 0.0f);
        const bool makeupActiveOrFading =
            (std::abs(targetMakeup - 1.0f) > 1e-5f || std::abs(lastMakeupGain - 1.0f) > 1e-5f);

        if (!gateActiveOrFading && !compActiveOrFading && !makeupActiveOrFading) {
            if (smoothedGrDb > 0.0f) {
                smoothedGrDb = 0.0f;
                gainReductionDb.store(0.0f, std::memory_order_relaxed);
            }
            return;
        }

        float inPeak = 0.0f;
        for (int ch = 0; ch < activeChans; ++ch) {
            const float* src = buffer.getReadPointer(ch);
            for (int s = 0; s < numSamples; ++s)
                inPeak = std::max(inPeak, std::abs(src[s]));
        }

        // Process in chunks <= preparedBlockSize so oversized callbacks never allocate.
        int offset = 0;
        while (offset < numSamples) {
            const int chunk = std::min(preparedBlockSize, numSamples - offset);
            const bool isFirstChunk = (offset == 0);
            const float chunkGateStart = isFirstChunk ? lastGateMix : targetGateMix;
            const float chunkGateEnd = targetGateMix;
            const float chunkCompStart = isFirstChunk ? lastCompMix : targetCompMix;
            const float chunkCompEnd = targetCompMix;

            if (gateActiveOrFading) {
                if (isFirstChunk && lastGateMix == 0.0f && targetGateMix == 1.0f)
                    noiseGate.reset();
                processStage(noiseGate, buffer, activeChans, offset, chunk, chunkGateStart, chunkGateEnd);
            }

            if (compActiveOrFading) {
                if (isFirstChunk && lastCompMix == 0.0f && targetCompMix == 1.0f)
                    compressor.reset();
                processStage(compressor, buffer, activeChans, offset, chunk, chunkCompStart, chunkCompEnd);
            }

            offset += chunk;
        }

        lastGateMix = targetGateMix;
        lastCompMix = targetCompMix;

        float postDynPeak = 0.0f;
        for (int ch = 0; ch < activeChans; ++ch) {
            const float* src = buffer.getReadPointer(ch);
            for (int s = 0; s < numSamples; ++s)
                postDynPeak = std::max(postDynPeak, std::abs(src[s]));
        }

        // Apply compressor makeup gain smoothly after measuring GR.
        if (makeupActiveOrFading) {
            if (std::abs(targetMakeup - lastMakeupGain) <= 1e-6f) {
                for (int ch = 0; ch < activeChans; ++ch)
                    buffer.applyGain(ch, 0, numSamples, targetMakeup);
            } else {
                for (int ch = 0; ch < activeChans; ++ch)
                    buffer.applyGainRamp(ch, 0, numSamples, lastMakeupGain, targetMakeup);
            }
            lastMakeupGain = targetMakeup;
        }

        float blockGrDb = 0.0f;
        if (inPeak > 1e-5f && postDynPeak < inPeak) {
            const float ratio = inPeak / std::max(postDynPeak, 1e-6f);
            blockGrDb = std::clamp(juce::Decibels::gainToDecibels(ratio), 0.0f, 36.0f);
        }
        const float blockSec = static_cast<float>(numSamples) / static_cast<float>(std::max(1.0, preparedSampleRate));
        const float decay = 24.0f * blockSec;
        smoothedGrDb = std::max(blockGrDb, std::max(0.0f, smoothedGrDb - decay));
        gainReductionDb.store(smoothedGrDb, std::memory_order_relaxed);
    }

private:
    template <typename DspStage>
    void processStage(DspStage& stage, juce::AudioBuffer<float>& buffer, int activeChans, int sampleOffset,
                      int numSamples, float startMix, float endMix) noexcept
    {
        if (startMix == 1.0f && endMix == 1.0f) {
            auto block = juce::dsp::AudioBlock<float>(buffer)
                             .getSubsetChannelBlock(0, static_cast<size_t>(activeChans))
                             .getSubBlock(static_cast<size_t>(sampleOffset), static_cast<size_t>(numSamples));
            stage.process(juce::dsp::ProcessContextReplacing<float>(block));
            return;
        }
        if (startMix == 0.0f && endMix == 0.0f)
            return;

        // Click-free wet/dry crossfade using pre-allocated wetScratch.
        for (int ch = 0; ch < activeChans; ++ch)
            wetScratch.copyFrom(ch, 0, buffer, ch, sampleOffset, numSamples);

        auto wetBlock = juce::dsp::AudioBlock<float>(wetScratch)
                            .getSubsetChannelBlock(0, static_cast<size_t>(activeChans))
                            .getSubBlock(0, static_cast<size_t>(numSamples));
        stage.process(juce::dsp::ProcessContextReplacing<float>(wetBlock));

        const float step = (endMix - startMix) / static_cast<float>(numSamples);
        for (int ch = 0; ch < activeChans; ++ch) {
            float* dst = buffer.getWritePointer(ch, sampleOffset);
            const float* wet = wetScratch.getReadPointer(ch);
            for (int s = 0; s < numSamples; ++s) {
                const float mix = startMix + step * static_cast<float>(s);
                dst[s] = dst[s] * (1.0f - mix) + wet[s] * mix;
            }
        }
    }

    juce::dsp::NoiseGate<float> noiseGate;
    juce::dsp::Compressor<float> compressor;
    juce::AudioBuffer<float> wetScratch;

    double preparedSampleRate = 48000.0;
    int preparedBlockSize = 0;
    int preparedChannels = 0;

    float lastGateMix = 0.0f;
    float lastCompMix = 0.0f;
    float lastMakeupGain = 1.0f;
    uint32_t appliedGeneration = 0;
    float smoothedGrDb = 0.0f;

    std::atomic<uint32_t> paramGeneration{1};
    std::atomic<bool> gateEnabled{false};
    std::atomic<float> gateThresholdDb{-42.0f};
    std::atomic<float> gateRatio{6.0f};
    std::atomic<float> gateAttackMs{5.0f};
    std::atomic<float> gateReleaseMs{120.0f};

    std::atomic<bool> compEnabled{false};
    std::atomic<float> compThresholdDb{-18.0f};
    std::atomic<float> compRatio{3.0f};
    std::atomic<float> compAttackMs{10.0f};
    std::atomic<float> compReleaseMs{100.0f};
    std::atomic<float> compMakeupDb{0.0f};

    std::atomic<float> gainReductionDb{0.0f};
};

} // namespace roominput
