#pragma once

#include <algorithm>
#include <cmath>

namespace RoomJitterTuning
{
    inline float jitterFloor(float minimumMs, float roundTripVarianceMsSquared)
    {
        const auto allowance = std::isfinite(roundTripVarianceMsSquared)
            ? std::min(std::sqrt(std::max(0.0f, roundTripVarianceMsSquared)) * 1.5f, 80.0f) : 0.0f;
        return minimumMs + allowance;
    }

    inline float afterLoss(float currentMs, float blockMs, float floorMs,
                           double secondsSinceAdjustment, float dropsPerSecond, float threshold)
    {
        if (secondsSinceAdjustment < 0.5 || dropsPerSecond <= threshold)
            return currentMs;
        return std::max(currentMs, std::min(std::max(120.0f, floorMs),
                                           std::max(currentMs + blockMs, floorMs)));
    }

    inline float probe(float currentMs, float blockMs, float floorMs,
                       double secondsSinceLoss, double secondsSinceProbe, double cooldown)
    {
        if (floorMs > currentMs + blockMs)
            return floorMs;
        if (currentMs > floorMs && secondsSinceLoss > 10.0 && secondsSinceProbe > cooldown)
            return std::max(floorMs, currentMs - blockMs);
        return currentMs;
    }
}
