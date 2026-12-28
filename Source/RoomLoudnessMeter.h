#pragma once

// RoomLoudnessMeter.h
//
// Header-only ITU-R BS.1770-4 / EBU R128 integrated loudness meter.
// Pure C++17, stdlib only (no JUCE dependency). Designed for real-time audio
// thread use: no locks, no heap allocation, no blocking calls, O(1) memory.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>

namespace roomloudness
{

class IntegratedLoudnessMeter
{
public:
    IntegratedLoudnessMeter() noexcept
    {
        prepare(48000.0);
    }

    // Computes a deterministic, well-distributed hop phase offset in samples
    // for the given bus/peer slot index so concurrent meters do not execute
    // finishHop() / publishIntegrated() on the same audio callback.
    static int staggeredHopOffset(double sampleRate, int slotIndex) noexcept
    {
        if (slotIndex <= 0)
            return 0;
        if (!(sampleRate > 0.0) || !std::isfinite(sampleRate))
            sampleRate = 48000.0;
        const long long hop = std::llround(sampleRate * 0.1);
        const int hopSamples = hop > 1 ? static_cast<int>(hop) : 1;
        constexpr double kGoldenConjugate = 0.6180339887498949;
        const double frac = std::fmod(static_cast<double>(slotIndex) * kGoldenConjugate, 1.0);
        const int offset = static_cast<int>(std::llround(frac * static_cast<double>(hopSamples)));
        return offset % hopSamples;
    }

    // Recomputes the K-weighting coefficients for the given sample rate and
    // clears all measurement state. Optional initialHopOffsetSamples staggers
    // the 100 ms hop phase modulo hopSamples_.
    void prepare(double sampleRate, int initialHopOffsetSamples = 0) noexcept
    {
        if (!(sampleRate > 0.0) || !std::isfinite(sampleRate))
            sampleRate = 48000.0;
        sampleRate_ = sampleRate;
        const long long hop = std::llround(sampleRate * 0.1);
        hopSamples_ = hop > 1 ? static_cast<int>(hop) : 1;
        const int64_t mod = static_cast<int64_t>(initialHopOffsetSamples) % static_cast<int64_t>(hopSamples_);
        initialHopOffsetSamples_ = static_cast<int>(mod < 0 ? mod + hopSamples_ : mod);
        computeCoefficients();
        resetState();
    }

    // Feeds interleaved-free channel pointers (1 channel mono, or >= 2 channels
    // using the first two channels as L/R). Null pointers or non-positive
    // sample counts are treated safely as silence / no-op.
    void processBlock(const float* const* channels, int numChannels, int numSamples) noexcept
    {
        consumeResetIfRequested();
        if (numSamples <= 0)
            return;
        const float* left = (channels != nullptr && numChannels >= 1) ? channels[0] : nullptr;
        const float* right = (channels != nullptr && numChannels >= 2) ? channels[1] : nullptr;
        if (left == nullptr && right == nullptr) {
            processSilenceUnchecked(numSamples);
            return;
        }
        settledSilence_ = false;
        processSamples(left, right, numSamples, right != nullptr);
    }

    void processSilence(int numSamples) noexcept
    {
        consumeResetIfRequested();
        if (numSamples <= 0)
            return;
        processSilenceUnchecked(numSamples);
    }

    bool isSettledSilence() const noexcept
    {
        return settledSilence_;
    }

    float getIntegratedLufs() const noexcept
    {
        return integratedLufs_.load(std::memory_order_relaxed);
    }

    // Called from the UI thread: marks a reset request and immediately reports
    // -inf until the audio thread consumes the request and re-integrates.
    void requestReset() noexcept
    {
        resetRequested_.store(true, std::memory_order_release);
        integratedLufs_.store(-std::numeric_limits<float>::infinity(), std::memory_order_relaxed);
    }

    // Synchronous reset (message thread / tests / prepare paths).
    void resetImmediate() noexcept
    {
        resetRequested_.store(false, std::memory_order_release);
        resetState();
    }

private:
    struct BiquadCoeffs
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };

    struct FilterState
    {
        double s1 = 0.0;
        double s2 = 0.0;
    };

    struct HistogramBin
    {
        uint64_t count = 0;
        double linearSum = 0.0;
    };

    static constexpr int kNumBins = 800;
    static constexpr double kMinLufs = -70.0;
    static constexpr double kBinWidth = 0.1;
    static constexpr double kDenormalFlushThreshold = 1e-18;

    static double sanitize(float sample) noexcept
    {
        return std::isfinite(sample) ? static_cast<double>(sample) : 0.0;
    }

    static double flushDenormal(double value) noexcept
    {
        return !(std::abs(value) >= kDenormalFlushThreshold) ? 0.0 : value;
    }

    void flushFilterDenormals() noexcept
    {
        for (int ch = 0; ch < 2; ++ch) {
            shelfState_[ch].s1 = flushDenormal(shelfState_[ch].s1);
            shelfState_[ch].s2 = flushDenormal(shelfState_[ch].s2);
            rlbState_[ch].s1 = flushDenormal(rlbState_[ch].s1);
            rlbState_[ch].s2 = flushDenormal(rlbState_[ch].s2);
        }
    }

    bool computeIsSettledSilence() const noexcept
    {
        return shelfState_[0].s1 == 0.0 && shelfState_[0].s2 == 0.0
            && shelfState_[1].s1 == 0.0 && shelfState_[1].s2 == 0.0
            && rlbState_[0].s1 == 0.0 && rlbState_[0].s2 == 0.0
            && rlbState_[1].s1 == 0.0 && rlbState_[1].s2 == 0.0
            && hopAccum_ == 0.0
            && hopRing_[0] == 0.0 && hopRing_[1] == 0.0
            && hopRing_[2] == 0.0 && hopRing_[3] == 0.0;
    }

    void advanceSettledSilence(int numSamples) noexcept
    {
        const int64_t total = static_cast<int64_t>(hopCounter_) + static_cast<int64_t>(numSamples);
        const int64_t completedHops = total / static_cast<int64_t>(hopSamples_);
        hopCounter_ = static_cast<int>(total % static_cast<int64_t>(hopSamples_));
        if (completedHops > 0) {
            ringPos_ = static_cast<int>((static_cast<int64_t>(ringPos_) + completedHops) & 3);
            if (ringFilled_ < 4) {
                const int64_t filled = static_cast<int64_t>(ringFilled_) + completedHops;
                ringFilled_ = filled >= 4 ? 4 : static_cast<int>(filled);
            }
        }
    }

    void processSilenceUnchecked(int numSamples) noexcept
    {
        if (settledSilence_) {
            advanceSettledSilence(numSamples);
            return;
        }
        processSamples(nullptr, nullptr, numSamples, true);
        settledSilence_ = computeIsSettledSilence();
    }

    void computeCoefficients() noexcept
    {
        // Stage 1: high-shelf pre-filter (ITU-R BS.1770-4).
        {
            const double f0 = 1681.974450955533;
            const double gainDb = 3.999843853973347;
            const double q = 0.7071752369554196;
            const double k = std::tan(3.14159265358979323846 * f0 / sampleRate_);
            const double vh = std::pow(10.0, gainDb / 20.0);
            const double vb = std::pow(vh, 0.4996667741545416);
            const double a0 = 1.0 + k / q + k * k;
            shelf_.b0 = (vh + vb * k / q + k * k) / a0;
            shelf_.b1 = 2.0 * (k * k - vh) / a0;
            shelf_.b2 = (vh - vb * k / q + k * k) / a0;
            shelf_.a1 = 2.0 * (k * k - 1.0) / a0;
            shelf_.a2 = (1.0 - k / q + k * k) / a0;
        }
        // Stage 2: RLB high-pass weighting.
        {
            const double f0 = 38.13547087602444;
            const double q = 0.5003270373238773;
            const double k = std::tan(3.14159265358979323846 * f0 / sampleRate_);
            const double a0 = 1.0 + k / q + k * k;
            rlb_.b0 = 1.0;
            rlb_.b1 = -2.0;
            rlb_.b2 = 1.0;
            rlb_.a1 = 2.0 * (k * k - 1.0) / a0;
            rlb_.a2 = (1.0 - k / q + k * k) / a0;
        }
    }

    void resetState() noexcept
    {
        for (int ch = 0; ch < 2; ++ch) {
            shelfState_[ch] = {};
            rlbState_[ch] = {};
        }
        hopAccum_ = 0.0;
        hopCounter_ = initialHopOffsetSamples_;
        ringPos_ = 0;
        ringFilled_ = 0;
        for (double& slot : hopRing_)
            slot = 0.0;
        if (minPopulatedBin_ <= maxPopulatedBin_) {
            for (int i = minPopulatedBin_; i <= maxPopulatedBin_; ++i) {
                bins_[i].count = 0;
                bins_[i].linearSum = 0.0;
            }
        }
        minPopulatedBin_ = kNumBins;
        maxPopulatedBin_ = -1;
        absCount_ = 0;
        absLinearSum_ = 0.0;
        settledSilence_ = true;
        integratedLufs_.store(-std::numeric_limits<float>::infinity(), std::memory_order_relaxed);
    }

    void consumeResetIfRequested() noexcept
    {
        if (resetRequested_.exchange(false, std::memory_order_acq_rel))
            resetState();
    }

    static double processBiquad(const BiquadCoeffs& c, FilterState& s, double x) noexcept
    {
        const double y = c.b0 * x + s.s1;
        s.s1 = c.b1 * x - c.a1 * y + s.s2;
        s.s2 = c.b2 * x - c.a2 * y;
        return y;
    }

    double filterChannel(int ch, double x) noexcept
    {
        const double shelfOut = processBiquad(shelf_, shelfState_[ch], x);
        return processBiquad(rlb_, rlbState_[ch], shelfOut);
    }

    void processSamples(const float* left, const float* right, int numSamples, bool stereo) noexcept
    {
        for (int i = 0; i < numSamples; ++i) {
            const double xL = left != nullptr ? sanitize(left[i]) : 0.0;
            const double xR = (stereo && right != nullptr) ? sanitize(right[i]) : 0.0;
            const double yL = filterChannel(0, xL);
            const double yR = stereo ? filterChannel(1, xR) : 0.0;
            hopAccum_ += yL * yL + yR * yR;
            if (++hopCounter_ >= hopSamples_)
                finishHop();
        }
        flushFilterDenormals();
    }

    void finishHop() noexcept
    {
        flushFilterDenormals();
        hopCounter_ = 0;
        hopRing_[ringPos_] = hopAccum_;
        hopAccum_ = 0.0;
        ringPos_ = (ringPos_ + 1) & 3;
        if (ringFilled_ < 4)
            ++ringFilled_;
        if (ringFilled_ < 4)
            return;

        double total = 0.0;
        for (double slot : hopRing_)
            total += slot;
        const double z = total / (4.0 * static_cast<double>(hopSamples_));
        if (!(z > 0.0) || !std::isfinite(z))
            return;

        const double loudness = -0.691 + 10.0 * std::log10(z);
        if (!std::isfinite(loudness) || loudness <= kMinLufs)
            return; // absolute gate

        int binIndex = static_cast<int>(std::floor((loudness - kMinLufs) / kBinWidth));
        binIndex = std::min(kNumBins - 1, std::max(0, binIndex));
        bins_[binIndex].count++;
        bins_[binIndex].linearSum += z;
        if (binIndex < minPopulatedBin_)
            minPopulatedBin_ = binIndex;
        if (binIndex > maxPopulatedBin_)
            maxPopulatedBin_ = binIndex;
        absCount_++;
        absLinearSum_ += z;

        publishIntegrated();
    }

    void publishIntegrated() noexcept
    {
        // Never overwrite a reset that the UI thread requested concurrently.
        if (resetRequested_.load(std::memory_order_acquire))
            return;
        if (absCount_ == 0 || !(absLinearSum_ > 0.0)) {
            integratedLufs_.store(-std::numeric_limits<float>::infinity(), std::memory_order_relaxed);
            return;
        }
        const double absMean = absLinearSum_ / static_cast<double>(absCount_);
        const double relativeThreshold = -0.691 + 10.0 * std::log10(absMean) - 10.0;

        const double rawStart = (relativeThreshold - kMinLufs) / kBinWidth - 0.5;
        int startBin = 0;
        if (std::isfinite(rawStart) && rawStart >= 0.0) {
            if (rawStart >= static_cast<double>(kNumBins))
                startBin = kNumBins;
            else
                startBin = static_cast<int>(std::floor(rawStart));
        }
        while (startBin < kNumBins
               && (kMinLufs + (static_cast<double>(startBin) + 0.5) * kBinWidth) <= relativeThreshold) {
            ++startBin;
        }

        const int beginBin = std::max(startBin, minPopulatedBin_);
        const int endBin = maxPopulatedBin_;
        double sum = 0.0;
        uint64_t count = 0;
        for (int i = beginBin; i <= endBin; ++i) {
            if (bins_[i].count == 0)
                continue;
            sum += bins_[i].linearSum;
            count += bins_[i].count;
        }
        if (count == 0 || !(sum > 0.0)) {
            sum = absLinearSum_;
            count = absCount_;
        }
        const double integrated = -0.691 + 10.0 * std::log10(sum / static_cast<double>(count));
        if (std::isfinite(integrated))
            integratedLufs_.store(static_cast<float>(integrated), std::memory_order_relaxed);
    }

    double sampleRate_ = 48000.0;
    int hopSamples_ = 4800;
    int initialHopOffsetSamples_ = 0;

    BiquadCoeffs shelf_, rlb_;
    FilterState shelfState_[2];
    FilterState rlbState_[2];

    double hopAccum_ = 0.0;
    int hopCounter_ = 0;
    double hopRing_[4] = { 0.0, 0.0, 0.0, 0.0 };
    int ringPos_ = 0;
    int ringFilled_ = 0;
    bool settledSilence_ = true;

    HistogramBin bins_[kNumBins];
    int minPopulatedBin_ = kNumBins;
    int maxPopulatedBin_ = -1;
    uint64_t absCount_ = 0;
    double absLinearSum_ = 0.0;

    std::atomic<float> integratedLufs_ { -std::numeric_limits<float>::infinity() };
    std::atomic<bool> resetRequested_ { false };
};

} // namespace roomloudness
