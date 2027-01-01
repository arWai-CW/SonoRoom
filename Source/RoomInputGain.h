// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Pure RT-safe per-input channel gain controller for the SonoRoom mixer.
// - UI/control thread: lock-free atomic gain updates with NaN/Inf clamping and
//   compact serialization for session persistence.
// - Audio thread: click-free per-channel linear gain ramping (zero allocations,
//   no locks, no logging, RTSan-safe).

#include "RoomInputMute.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace roominput
{

class ChannelGainController
{
public:
    static constexpr float minGain = 0.0f;
    static constexpr float maxGain = 4.0f; // +12 dB
    static constexpr float defaultGain = 1.0f;

    ChannelGainController() noexcept
    {
        for (int ch = 0; ch < maxChannels; ++ch) {
            targetGain[ch].store(defaultGain, std::memory_order_relaxed);
            lastGain[ch] = defaultGain;
        }
    }

    static float clampGain(float gain) noexcept
    {
        if (!std::isfinite(gain))
            return defaultGain;
        return std::clamp(gain, minGain, maxGain);
    }

    // UI / control thread API

    float getGain(int ch) const noexcept
    {
        if (ch < 0 || ch >= maxChannels)
            return defaultGain;
        return targetGain[static_cast<size_t>(ch)].load(std::memory_order_acquire);
    }

    void setGain(int ch, float gain) noexcept
    {
        if (ch < 0 || ch >= maxChannels)
            return;
        targetGain[static_cast<size_t>(ch)].store(clampGain(gain), std::memory_order_release);
    }

    void resetAll() noexcept
    {
        for (int ch = 0; ch < maxChannels; ++ch)
            targetGain[static_cast<size_t>(ch)].store(defaultGain, std::memory_order_release);
    }

    std::string serialize(int activeCount = maxChannels) const
    {
        const int limit = std::clamp(activeCount, 0, maxChannels);
        int lastNonDefault = -1;
        for (int ch = 0; ch < limit; ++ch) {
            if (std::abs(getGain(ch) - defaultGain) > 1e-5f)
                lastNonDefault = ch;
        }
        if (lastNonDefault < 0)
            return {};
        std::string out;
        char buf[32];
        for (int ch = 0; ch <= lastNonDefault; ++ch) {
            if (ch > 0)
                out.push_back(',');
            std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(getGain(ch)));
            out += buf;
        }
        return out;
    }

    void deserialize(const std::string& text) noexcept
    {
        resetAll();
        if (text.empty())
            return;
        const char* p = text.c_str();
        int ch = 0;
        while (*p != '\0' && ch < maxChannels) {
            char* end = nullptr;
            const float val = std::strtof(p, &end);
            if (end != p)
                setGain(ch, val);
            ++ch;
            while (*end != '\0' && *end != ',')
                ++end;
            if (*end == ',')
                ++end;
            p = end;
        }
    }

    // Audio thread API

    void resetRamps() noexcept
    {
        for (int ch = 0; ch < maxChannels; ++ch)
            lastGain[static_cast<size_t>(ch)] = targetGain[static_cast<size_t>(ch)].load(std::memory_order_acquire);
    }

    void applyToChannel(float* samples, int channelIndex, int numSamples) noexcept
    {
        if (samples == nullptr || channelIndex < 0 || channelIndex >= maxChannels || numSamples <= 0)
            return;
        const size_t idx = static_cast<size_t>(channelIndex);
        const float target = targetGain[idx].load(std::memory_order_acquire);
        const float prev = lastGain[idx];
        if (std::abs(target - prev) <= 1e-6f) {
            if (std::abs(target - 1.0f) <= 1e-6f)
                return;
            if (target == 0.0f) {
                std::fill_n(samples, numSamples, 0.0f);
            } else {
                for (int s = 0; s < numSamples; ++s)
                    samples[s] *= target;
            }
            lastGain[idx] = target;
            return;
        }
        const float step = (target - prev) / static_cast<float>(numSamples);
        for (int s = 0; s < numSamples; ++s)
            samples[s] *= prev + step * static_cast<float>(s);
        lastGain[idx] = target;
    }

    void applyToBlock(float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;
        const int count = std::min(numChannels, maxChannels);
        for (int ch = 0; ch < count; ++ch)
            applyToChannel(channels[ch], ch, numSamples);
    }

    std::array<std::atomic<float>, maxChannels> targetGain;
    std::array<float, maxChannels> lastGain;
};

} // namespace roominput
