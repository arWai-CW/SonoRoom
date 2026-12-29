// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace roomstream
{
class Bridge
{
public:
    // Only call while the consumer is stopped; the producer may still be running.
    void prepare (double sourceRate, double outputRate, int sourceBlock, int outputBlock)
    {
        if (! std::isfinite (sourceRate) || sourceRate <= 0.0)
            sourceRate = 48000.0;
        if (! std::isfinite (outputRate) || outputRate <= 0.0)
            outputRate = 48000.0;
        sourceBlock = std::max (0, sourceBlock);
        outputBlock = std::max (0, outputBlock);

        nominalStep = sourceRate / outputRate;
        secondsPerSample = 1.0 / sourceRate;
        secondsPerOutputSample = 1.0 / outputRate;
        if (! std::isfinite (nominalStep) || nominalStep <= 0.0
            || ! std::isfinite (secondsPerSample) || ! std::isfinite (secondsPerOutputSample))
        {
            sourceRate = 48000.0;
            outputRate = 48000.0;
            nominalStep = 1.0;
            secondsPerSample = 1.0 / sourceRate;
            secondsPerOutputSample = 1.0 / outputRate;
        }
        nominalStep = std::clamp (nominalStep, minNominalStep, maxNominalStep);

        const auto needed = std::ceil (outputBlock * nominalStep * (1.0 + maxCorrection)) + taps;
        const auto maxTarget = std::max (0.0, static_cast<double> (capacity) - needed / 2.0);
        const auto upperTarget = std::min (static_cast<double> (capacity / 4), maxTarget);
        const auto minTarget = std::min (sourceRate * 0.04, upperTarget);
        target = std::clamp (2.0 * (sourceBlock + outputBlock * nominalStep), minTarget, upperTarget);

        constexpr auto pi = 3.14159265358979323846;
        const auto cutoff = 0.96 / std::max (1.0, nominalStep * (1.0 + maxCorrection));
        for (int phase = 0; phase <= phases; ++phase)
        {
            auto& weights = kernel[phase];
            const auto delay = static_cast<double> (phase) / phases;
            double sum = 0.0;
            for (int tap = 0; tap < taps; ++tap)
            {
                const auto distance = tap - (half - 1) - delay;
                const auto angle = pi * distance / half;
                const auto window = 0.42 + 0.5 * std::cos (angle) + 0.08 * std::cos (2 * angle);
                const auto x = pi * cutoff * distance;
                const auto weight = cutoff * window * (x == 0.0 ? 1.0 : std::sin (x) / x);
                weights[tap] = static_cast<float> (weight);
                sum += weight;
            }
            if (sum > 0.0 && std::isfinite (sum))
                for (auto& weight : weights)
                    weight = static_cast<float> (weight / sum);
        }
        discard();
        fadeOut = 0;
        last = {};
    }

    bool push (const float* left, const float* right, int frames) noexcept
    {
        const auto end = written.load (std::memory_order_relaxed);
        const auto used = end - read.load (std::memory_order_acquire);
        if (static_cast<unsigned> (frames) > capacity - used)
        {
            overruns.fetch_add (1, std::memory_order_relaxed);
            return false;
        }
        for (int i = 0; i < frames; ++i)
            samples[(end + i) & mask] = {left[i], right[i]};
        written.store (end + frames, std::memory_order_release);
        return true;
    }

    // Consumer only: also used when the source device restarts.
    void discard() noexcept
    {
        read.store (written.load (std::memory_order_acquire), std::memory_order_release);
        observedOverruns = overruns.load (std::memory_order_relaxed);
        resetClock();
    }

    enum class Result { playing, buffering, interrupted };

    Result render (float* left, float* right, int frames) noexcept
    {
        if (frames <= 0)
            return Result::playing;

        if (overruns.load (std::memory_order_relaxed) != observedOverruns)
        {
            discard();
            silence (left, right, frames);
            return Result::interrupted;
        }

        const auto start = read.load (std::memory_order_relaxed);
        const auto available = written.load (std::memory_order_acquire) - start;
        const auto needed = std::ceil (frames * nominalStep * (1.0 + maxCorrection)) + taps;
        const auto primeThreshold = std::min (target + needed / 2.0, static_cast<double> (capacity));
        if (! primed)
        {
            if (available < primeThreshold)
            {
                silence (left, right, frames);
                return Result::buffering;
            }
            primed = true;
        }

        // The FIFO is a clock phase detector. Smooth callback-sized steps before
        // steering the resampling ratio; the integral term removes steady drift.
        const auto dt = frames * secondsPerOutputSample;
        const auto error = (available - primeThreshold) * secondsPerSample;
        filteredError += dt / (0.7 + dt) * (error - filteredError);
        integral = std::clamp (integral + 0.045 * filteredError * dt, -maxCorrection, maxCorrection);
        const auto correction = std::clamp (0.35 * filteredError + integral, -maxCorrection, maxCorrection);
        const auto step = nominalStep * (1.0 + correction);

        unsigned offset = 0;
        int i = 0;
        for (; i < frames && offset + taps <= available; ++i)
        {
            const auto phase = fraction * phases;
            const auto index = std::clamp (static_cast<int> (phase), 0, phases - 1);
            const auto blend = static_cast<float> (std::clamp (phase - index, 0.0, 1.0));
            Stereo value {};
            for (int tap = 0; tap < taps; ++tap)
            {
                const auto a = kernel[index][tap];
                const auto weight = a + blend * (kernel[index + 1][tap] - a);
                const auto sample = samples[(start + offset + tap) & mask];
                value.left += weight * sample.left;
                value.right += weight * sample.right;
            }

            fadeIn = std::min (fadeIn + 1, fadeLength);
            const auto gain = fadeIn * (1.0f / fadeLength);
            last = {value.left * gain, value.right * gain};
            left[i] = last.left;
            right[i] = last.right;
            fadeOut = fadeLength;

            fraction += step;
            const auto advance = static_cast<unsigned> (fraction);
            offset += advance;
            fraction -= advance;
        }

        read.store (start + std::min (offset, available), std::memory_order_release);
        if (i == frames)
            return Result::playing;

        resetClock();
        silence (left + i, right + i, frames - i);
        return Result::interrupted;
    }

    void silence (float* left, float* right, int frames) noexcept
    {
        for (int i = 0; i < frames; ++i)
        {
            fadeOut = std::max (0, fadeOut - 1);
            const auto gain = fadeOut * (1.0f / fadeLength);
            left[i] = last.left * gain;
            right[i] = last.right * gain;
        }
    }

private:
    void resetClock() noexcept
    {
        primed = false;
        fraction = filteredError = integral = 0.0;
        fadeIn = 0;
    }

    struct Stereo { float left, right; };
    static constexpr unsigned capacity = 65536, mask = capacity - 1;
    static constexpr int taps = 96, half = taps / 2, phases = 512, fadeLength = 128;
    static constexpr double maxCorrection = 0.0025;
    static constexpr double minNominalStep = 1.0 / 64.0, maxNominalStep = 64.0;
    static_assert (std::atomic<std::uint32_t>::is_always_lock_free);

    std::array<Stereo, capacity> samples;
    std::atomic<std::uint32_t> written {0}, overruns {0};
    [[maybe_unused]] std::array<std::uint8_t, 64> indexPadding {};
    std::atomic<std::uint32_t> read {0};
    std::array<std::array<float, taps>, phases + 1> kernel;
    std::uint32_t observedOverruns = 0;
    double nominalStep = 1.0, secondsPerSample = 0.0, secondsPerOutputSample = 0.0, target = 0.0;
    double fraction = 0.0, filteredError = 0.0, integral = 0.0;
    int fadeIn = 0, fadeOut = 0;
    bool primed = false;
    Stereo last {};
};
}
