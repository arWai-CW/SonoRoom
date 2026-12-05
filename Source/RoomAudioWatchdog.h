#pragma once

#include <cstdint>

namespace RoomAudioWatchdog
{
    struct State
    {
        std::int64_t lastSeenHeartbeatMs = 0;
        std::int64_t lastRestartMs = 0;
        int consecutiveRestarts = 0;
    };

    constexpr std::int64_t kStallThresholdMs = 2000;
    constexpr std::int64_t kRestartCooldownMs = 5000;
    constexpr int kMaxConsecutiveRestarts = 5;

    inline bool checkAndAdvance(State& state, bool devicePlaying, bool settingsOpen,
                                std::int64_t nowMs, std::int64_t processorHeartbeatMs) noexcept
    {
        if (!devicePlaying || settingsOpen)
            return false;

        if (processorHeartbeatMs > state.lastSeenHeartbeatMs)
        {
            state.lastSeenHeartbeatMs = processorHeartbeatMs;
            state.consecutiveRestarts = 0;
            return false;
        }

        // Wait until we have observed at least one heartbeat from the active session.
        if (state.lastSeenHeartbeatMs <= 0)
            return false;

        const std::int64_t stalledMs = nowMs - state.lastSeenHeartbeatMs;
        if (stalledMs < kStallThresholdMs)
            return false;

        if (state.lastRestartMs > 0 && (nowMs - state.lastRestartMs) < kRestartCooldownMs)
            return false;

        if (state.consecutiveRestarts >= kMaxConsecutiveRestarts)
            return false;

        state.lastRestartMs = nowMs;
        ++state.consecutiveRestarts;
        return true;
    }

    inline void reset(State& state) noexcept
    {
        state = State {};
    }
}
