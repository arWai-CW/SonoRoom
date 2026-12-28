// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Pure RT-safe per-input channel mute controller for the SonoRoom mixer.
// - UI/control thread: atomic mute mask manipulation (lock-free, noexcept).
// - Audio thread: click-free per-channel gain ramping (zero allocations,
//   no locks, no logging, RTSan-safe).

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace roominput
{

static constexpr int maxChannels = 64;

class ChannelMuteController
{
public:
    // UI / control thread API

    bool isMuted(int ch) const noexcept
    {
        if (ch < 0 || ch >= maxChannels)
            return false;
        const uint64_t mask = muteMask.load(std::memory_order_acquire);
        return ((mask >> ch) & 1ULL) != 0;
    }

    void setMuted(int ch, bool muted) noexcept
    {
        if (ch < 0 || ch >= maxChannels)
            return;
        const uint64_t bit = uint64_t { 1 } << ch;
        if (muted)
            muteMask.fetch_or(bit, std::memory_order_acq_rel);
        else
            muteMask.fetch_and(~bit, std::memory_order_acq_rel);
    }

    void toggleMuted(int ch) noexcept
    {
        if (ch < 0 || ch >= maxChannels)
            return;
        muteMask.fetch_xor(uint64_t { 1 } << ch, std::memory_order_acq_rel);
    }

    void unmuteAll() noexcept
    {
        muteMask.store(0, std::memory_order_release);
    }

    uint64_t getMuteMask() const noexcept
    {
        return muteMask.load(std::memory_order_acquire);
    }

    void setMuteMask(uint64_t mask) noexcept
    {
        muteMask.store(mask, std::memory_order_release);
    }

    void clearAbove(int activeCount) noexcept
    {
        if (activeCount <= 1) {
            // Dropping to a single input must never leave the user trapped
            // muted while the multi-input UI is hidden.
            muteMask.store(0, std::memory_order_release);
            return;
        }
        if (activeCount < maxChannels) {
            const uint64_t keepMask = (uint64_t { 1 } << activeCount) - 1ULL;
            muteMask.fetch_and(keepMask, std::memory_order_acq_rel);
        }
    }

    bool isOnlyUnmuted(int ch, int activeCount) const noexcept
    {
        const int count = std::min(activeCount, maxChannels);
        if (count <= 1 || ch < 0 || ch >= count)
            return false;
        const uint64_t activeMask = maskForCount(count);
        const uint64_t onlyMask = activeMask & ~(uint64_t { 1 } << ch);
        const uint64_t mask = muteMask.load(std::memory_order_acquire);
        return (mask & activeMask) == onlyMask;
    }

    void toggleOnlyChannel(int ch, int activeCount) noexcept
    {
        const int count = std::min(activeCount, maxChannels);
        if (count <= 1 || ch < 0 || ch >= count)
            return;
        const uint64_t activeMask = maskForCount(count);
        const uint64_t onlyMask = activeMask & ~(uint64_t { 1 } << ch);
        uint64_t cur = muteMask.load(std::memory_order_acquire);
        for (;;) {
            const uint64_t next = ((cur & activeMask) == onlyMask)
                ? (cur & ~activeMask)
                : ((cur & ~activeMask) | onlyMask);
            if (muteMask.compare_exchange_weak(cur, next,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire))
                break;
        }
    }

    int countActive(int activeCount) const noexcept
    {
        const int count = std::min(activeCount, maxChannels);
        if (count <= 0)
            return 0;
        const uint64_t activeMask = maskForCount(count);
        const uint64_t unmuted = (~muteMask.load(std::memory_order_acquire)) & activeMask;
        int active = 0;
        for (int ch = 0; ch < count; ++ch)
            if (((unmuted >> ch) & 1ULL) != 0)
                ++active;
        return active;
    }

    bool anyMuted(int activeCount) const noexcept
    {
        if (activeCount <= 1)
            return false;
        const int count = std::min(activeCount, maxChannels);
        const uint64_t activeMask = maskForCount(count);
        return (muteMask.load(std::memory_order_acquire) & activeMask) != 0;
    }

    // Audio thread API

    void resetRamps(int activeCount) noexcept
    {
        for (int ch = 0; ch < maxChannels; ++ch)
            lastGain[ch] = (activeCount > 1 && ch < activeCount && isMuted(ch)) ? 0.0f : 1.0f;
    }

    void applyToBlock(float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (channels == nullptr || numChannels <= 0 || numSamples <= 0)
            return;
        const int count = std::min(numChannels, maxChannels);
        if (count <= 1) {
            // Single-input safety bypass: never mute the only input channel.
            if (lastGain[0] != 1.0f && channels[0] != nullptr) {
                const float prev = lastGain[0];
                const float step = (1.0f - prev) / static_cast<float>(numSamples);
                for (int s = 0; s < numSamples; ++s)
                    channels[0][s] *= prev + step * static_cast<float>(s);
                lastGain[0] = 1.0f;
            }
            return;
        }
        const uint64_t mask = muteMask.load(std::memory_order_acquire);
        for (int ch = 0; ch < count; ++ch) {
            const float target = ((mask >> ch) & 1ULL) != 0 ? 0.0f : 1.0f;
            const float prev = lastGain[ch];
            if (channels[ch] == nullptr) {
                lastGain[ch] = target;
                continue;
            }
            if (prev == 0.0f && target == 0.0f) {
                std::fill_n(channels[ch], numSamples, 0.0f);
            } else if (prev == 1.0f && target == 1.0f) {
                // already fully open: no-op
            } else {
                const float step = (target - prev) / static_cast<float>(numSamples);
                for (int s = 0; s < numSamples; ++s)
                    channels[ch][s] *= prev + step * static_cast<float>(s);
                lastGain[ch] = target;
            }
        }
    }

    std::atomic<uint64_t> muteMask { 0 };
    std::array<float, maxChannels> lastGain;

    ChannelMuteController() noexcept
    {
        lastGain.fill(1.0f);
    }

private:
    static uint64_t maskForCount(int count) noexcept
    {
        return count >= maxChannels ? ~uint64_t { 0 } : ((uint64_t { 1 } << count) - 1ULL);
    }
};

} // namespace roominput
