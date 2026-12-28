#pragma once

#include <algorithm>
#include <cmath>

namespace RoomJitterTuning
{
    inline float jitterFloor(float minimumMs, float roundTripVarianceMsSquared,
                             float fillRatio = 1.0f, float maxAllowanceMs = 60.0f)
    {
        // RTT variance covers both directions, so approximate one-way jitter with 0.75x
        // of its standard deviation (capped at maxAllowanceMs) instead of the more conservative 1.5x/80 ms.
        const auto allowance = std::isfinite(roundTripVarianceMsSquared)
            ? std::min(std::sqrt(std::max(0.0f, roundTripVarianceMsSquared)) * 0.75f, maxAllowanceMs) : 0.0f;
        // Predictive cushion: when the buffer fill ratio drops low, packets are arriving late
        // even before any loss is counted, so pre-empt underruns with up to 4 ms of slack.
        auto cushion = 0.0f;
        if (std::isfinite(fillRatio) && fillRatio >= 0.0f && fillRatio < 0.25f)
            cushion = (0.25f - fillRatio) * 16.0f;
        return minimumMs + allowance + cushion;
    }

    inline float afterLoss(float currentMs, float blockMs, float floorMs,
                           double secondsSinceAdjustment, float dropsPerSecond, float threshold,
                           float maxAutoMs = 120.0f)
    {
        if (secondsSinceAdjustment < 0.5 || dropsPerSecond <= threshold)
            return currentMs;
        return std::max(currentMs, std::min(std::max(maxAutoMs, floorMs),
                                           std::max(currentMs + blockMs, floorMs)));
    }

    inline float probe(float currentMs, float blockMs, float floorMs,
                       double secondsSinceLoss, double secondsSinceProbe, double cooldown,
                       bool allowProbeDown = true)
    {
        if (!allowProbeDown)
            return currentMs;
        if (currentMs > floorMs && secondsSinceLoss > 5.0 && secondsSinceProbe > cooldown)
            return std::max(floorMs, currentMs - blockMs);
        return currentMs;
    }
}
