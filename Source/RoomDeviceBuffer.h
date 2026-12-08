#pragma once

#include <cstdint>

namespace RoomDeviceBuffer
{
    constexpr std::uint32_t recoveryDelayMs = 120000;
    constexpr int lowLatencyFloor = 64;
    constexpr int safeInitialFloor = 128;

    template <typename Sizes>
    int desiredSize(const Sizes& sortedSizes, int current, std::uint32_t elapsedMs,
                    std::uint32_t quietMs, std::uint32_t probeDelayMs, bool needsIncrease)
    {
        if (needsIncrease)
        {
            if (elapsedMs < 2000)
                return current;
            for (auto size : sortedSizes)
                if (size > current)
                    return size;
            if (quietMs < recoveryDelayMs)
                return current;
        }
        else if (elapsedMs < probeDelayMs)
            return current;

        // The initial probe jumps straight to the safe 128-sample baseline so that
        // startup never risks xruns at very small buffers. Once past that stage,
        // probing steps down one size at a time and may reach 64 samples after
        // sustained clean stability.
        const bool initialJump = !needsIncrease && probeDelayMs == 1000 && current > safeInitialFloor;
        const int minSize = initialJump ? safeInitialFloor : lowLatencyFloor;

        int desired = current;
        for (auto size : sortedSizes)
            if (size >= minSize && size < current)
            {
                desired = size;
                if (initialJump)
                    break;
            }
        return desired;
    }
}
