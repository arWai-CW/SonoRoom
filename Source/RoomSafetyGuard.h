#pragma once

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

    // Lightweight pre-FX guard: replaces only NaN/Inf samples with zero,
    // leaving all finite values (including headroom above 1.0) untouched.
    inline void sanitizeNonFiniteBlock(float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* data = channels[ch];
            if (data == nullptr)
                continue;
            for (int i = 0; i < numSamples; ++i)
                if (!std::isfinite(data[i]))
                    data[i] = 0.0f;
        }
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
}
