#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace RoomSafetyGuard
{
    struct Stats
    {
        std::uint64_t nonFiniteSamples = 0;
        std::uint64_t softClippedSamples = 0;
    };

    // Transparent below -1.0 dBFS, C1-continuous tanh soft ceiling at -0.2 dBFS.
    constexpr float kLinearThreshold = 0.89125094f; // 10^(-1.0 / 20)
    constexpr float kSoftCeiling     = 0.97723722f; // 10^(-0.2 / 20)
    constexpr float kHeadroom        = kSoftCeiling - kLinearThreshold;

    inline float sanitizeSample(float x, Stats* stats = nullptr) noexcept
    {
        if (!std::isfinite(x))
        {
            if (stats != nullptr)
                ++stats->nonFiniteSamples;
            return 0.0f;
        }

        const float ax = std::fabs(x);
        if (ax <= kLinearThreshold)
            return x;

        if (stats != nullptr)
            ++stats->softClippedSamples;

        const float excess = ax - kLinearThreshold;
        const float shaped = kLinearThreshold + kHeadroom * std::tanh(excess / kHeadroom);
        return std::copysign(shaped, x);
    }

    inline Stats sanitizeBlock(float* const* channels, int numChannels, int numSamples) noexcept
    {
        Stats stats;
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return stats;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channels[ch];
            if (data == nullptr)
                continue;
            for (int i = 0; i < numSamples; ++i)
                data[i] = sanitizeSample(data[i], &stats);
        }
        return stats;
    }

    // Smoothly fades a block in or out (linear ramp) to avoid click discontinuities.
    inline void applyLinearRamp(float* const* channels, int numChannels, int numSamples,
                                float startGain, float endGain) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;

        const float step = (endGain - startGain) / static_cast<float>(numSamples);
        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channels[ch];
            if (data == nullptr)
                continue;
            float gain = startGain;
            for (int i = 0; i < numSamples; ++i)
            {
                data[i] *= gain;
                gain += step;
            }
        }
    }

    // Zeroes only non-finite samples. Finite samples above 0 dBFS pass through untouched.
    inline std::uint64_t sanitizeNonFiniteBlock(float* const* channels, int numChannels,
                                                int numSamples) noexcept
    {
        std::uint64_t nonFiniteSamples = 0;
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return nonFiniteSamples;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channels[ch];
            if (data == nullptr)
                continue;
            for (int i = 0; i < numSamples; ++i)
            {
                if (!std::isfinite(data[i]))
                {
                    data[i] = 0.0f;
                    ++nonFiniteSamples;
                }
            }
        }
        return nonFiniteSamples;
    }

    struct SoftLimiterParams
    {
        bool enabled = true;
        float thresholdDb = -1.0f;
        float ceilingDb = -0.2f;
    };

    struct SoftLimiterResult
    {
        float prePeakLinear = 0.0f;
        float postPeakLinear = 0.0f;
        float maxGainReductionDb = 0.0f; // >= 0.0f magnitude in dB (e.g. 3.2f means 3.2 dB reduction)
        std::uint64_t softClippedSamples = 0;
        std::uint64_t nonFiniteSamples = 0;
    };

    class SoftLimiter
    {
    public:
        static constexpr float kMinThresholdDb = -12.0f;
        static constexpr float kMaxThresholdDb = -0.1f;
        static constexpr float kMinCeilingDb = -6.0f;
        static constexpr float kMaxCeilingDb = 0.0f;
        static constexpr float kMinHeadroomDb = 0.1f;

        static SoftLimiterParams clampParams(SoftLimiterParams p) noexcept
        {
            constexpr SoftLimiterParams kDefaults;
            if (!std::isfinite(p.thresholdDb))
                p.thresholdDb = kDefaults.thresholdDb;
            if (!std::isfinite(p.ceilingDb))
                p.ceilingDb = kDefaults.ceilingDb;
            p.thresholdDb = std::clamp(p.thresholdDb, kMinThresholdDb, kMaxThresholdDb);
            p.ceilingDb = std::clamp(p.ceilingDb, kMinCeilingDb, kMaxCeilingDb);
            if (p.ceilingDb < p.thresholdDb + kMinHeadroomDb)
                p.thresholdDb = p.ceilingDb - kMinHeadroomDb;
            return p;
        }

        void reset() noexcept
        {
            cachedThresholdDb = 0.0f;
            cachedCeilingDb = 0.0f;
            cachedThresholdLin = 0.0f;
            cachedHeadroom = 1.0e-5f;
            cacheValid = false;
        }

        SoftLimiterResult processBlock(float* const* channels, int numChannels, int numSamples,
                                       SoftLimiterParams params) noexcept
        {
            SoftLimiterResult result;
            if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
                return result;

            if (!params.enabled) {
                for (int ch = 0; ch < numChannels; ++ch) {
                    float* data = channels[ch];
                    if (data == nullptr)
                        continue;
                    for (int i = 0; i < numSamples; ++i) {
                        const float x = data[i];
                        if (!std::isfinite(x)) {
                            data[i] = 0.0f;
                            ++result.nonFiniteSamples;
                            continue;
                        }

                        const float ax = std::fabs(x);
                        result.prePeakLinear = std::max(result.prePeakLinear, ax);
                    }
                }
                result.postPeakLinear = result.prePeakLinear;
                return result;
            }

            params = clampParams(params);
            if (!cacheValid || params.thresholdDb != cachedThresholdDb || params.ceilingDb != cachedCeilingDb) {
                const float thresholdLin = std::pow(10.0f, params.thresholdDb / 20.0f);
                const float ceilingLin = std::pow(10.0f, params.ceilingDb / 20.0f);
                cachedThresholdDb = params.thresholdDb;
                cachedCeilingDb = params.ceilingDb;
                cachedThresholdLin = thresholdLin;
                cachedHeadroom = std::max(1.0e-5f, ceilingLin - thresholdLin);
                cacheValid = true;
            }

            const float thresholdLin = cachedThresholdLin;
            const float headroom = cachedHeadroom;
            float maxRatio = 1.0f;

            for (int ch = 0; ch < numChannels; ++ch)
            {
                float* data = channels[ch];
                if (data == nullptr)
                    continue;
                for (int i = 0; i < numSamples; ++i)
                {
                    const float x = data[i];
                    if (!std::isfinite(x))
                    {
                        data[i] = 0.0f;
                        ++result.nonFiniteSamples;
                        continue;
                    }

                    const float ax = std::fabs(x);
                    result.prePeakLinear = std::max(result.prePeakLinear, ax);

                    if (ax > thresholdLin)
                    {
                        const float excess = ax - thresholdLin;
                        const float shaped = thresholdLin + headroom * std::tanh(excess / headroom);
                        data[i] = std::copysign(shaped, x);
                        ++result.softClippedSamples;
                        if (shaped > 0.0f)
                            maxRatio = std::max(maxRatio, ax / shaped);
                        result.postPeakLinear = std::max(result.postPeakLinear, shaped);
                    }
                    else
                    {
                        result.postPeakLinear = std::max(result.postPeakLinear, ax);
                    }
                }
            }

            if (maxRatio > 1.0f)
                result.maxGainReductionDb = 20.0f * std::log10(maxRatio);

            return result;
        }

    private:
        float cachedThresholdDb = 0.0f;
        float cachedCeilingDb = 0.0f;
        float cachedThresholdLin = 0.0f;
        float cachedHeadroom = 1.0e-5f;
        bool cacheValid = false;
    };
}
