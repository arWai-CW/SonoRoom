#pragma once

#include <cstdint>

namespace RoomDeviceBuffer
{
    constexpr std::uint32_t recoveryDelayMs = 120000;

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

        int desired = current;
        for (auto size : sortedSizes)
            if (size >= 128 && size < current)
            {
                desired = size;
                if (!needsIncrease && probeDelayMs == 1000)
                    break;
            }
        return desired;
    }
}
