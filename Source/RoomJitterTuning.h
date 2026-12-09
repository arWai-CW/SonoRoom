#pragma once

#include <algorithm>
#include <cmath>

namespace RoomJitterTuning
{
    // The receive jitter buffer should sit just above what the network actually
    // demands: the minimum buffer (one or two audio blocks) plus an allowance
    // for one-way packet arrival jitter, plus a predictive cushion when the
    // sink's queue keeps draining low.
    //
    // jitterMs is the sink-measured p99 of packet arrival jitter (milliseconds),
    // or a negative value when no measurement exists yet. When available it is
    // preferred over the RTT-variance estimator because it measures the actual
    // arrival process at the sink instead of inferring jitter from ping times.
    inline float jitterFloor(float minimumMs, float roundTripVarianceMsSquared,
                             float fillRatio = 1.0f, float jitterMs = -1.0f)
    {
        float allowance;
        if (jitterMs >= 0.0f) {
            // Measured p99 jitter plus one extra 25% headroom: the buffer must
            // absorb the jitter itself, not just brush against it.
            allowance = std::min(jitterMs * 1.25f, 80.0f);
        } else {
            // Fallback estimator: RTT variance covers both directions, so approximate
            // one-way jitter with 0.75x of its standard deviation (capped at 60 ms).
            allowance = std::isfinite(roundTripVarianceMsSquared)
                ? std::min(std::sqrt(std::max(0.0f, roundTripVarianceMsSquared)) * 0.75f, 60.0f) : 0.0f;
        }
        // Predictive cushion: when the buffer fill ratio drops low, packets are arriving late
        // even before any loss is counted, so pre-empt underruns with up to 4 ms of slack.
        auto cushion = 0.0f;
        if (std::isfinite(fillRatio) && fillRatio >= 0.0f && fillRatio < 0.25f)
            cushion = (0.25f - fillRatio) * 16.0f;
        return minimumMs + allowance + cushion;
    }

    // Hard cap on the auto-grown buffer, matching the existing max network
    // buffer limit (mMaxBufferTime = 1.0 s in SonobusPluginProcessor.h).
    // Prevents unbounded growth under sustained loss on a bad link.
    constexpr float maxAutoBufferMs = 1000.0f;

    // After a loss burst, grow by exactly one audio block per qualifying event
    // (and no further than that), but never below the jitter-derived floor.
    // When the floor itself is above the current buffer, we jump straight to
    // the floor in one step instead of crawling there +1 block at a time
    // (each undersized step means another audible dropout).
    // The old rule could jump straight to ~120 ms on a single dropout, so a
    // WiFi blip cost over a hundred milliseconds of extra latency until the
    // probe loop crept back down.
    inline float afterLoss(float currentMs, float blockMs, float floorMs,
                           double secondsSinceAdjustment, float dropsPerSecond, float threshold)
    {
        if (secondsSinceAdjustment < 0.5 || dropsPerSecond <= threshold)
            return currentMs;
        return std::min(maxAutoBufferMs, std::max(floorMs, currentMs + blockMs));
    }

    // Shrink the buffer when the link has been quiet. Instead of a fixed
    // one-block step, take a third of the excess above the floor (at least one
    // block, hysteresis of half a block so we never bobble around the floor),
    // which converges in a handful of probes instead of dozens.
    inline float probe(float currentMs, float blockMs, float floorMs,
                       double secondsSinceLoss, double secondsSinceProbe, double cooldown)
    {
        if (secondsSinceLoss <= 3.0 || secondsSinceProbe <= cooldown)
            return currentMs;
        const float excess = currentMs - floorMs;
        // hysteresis: nothing to gain when we are already within half a block of the floor
        if (excess <= blockMs * 0.5f)
            return currentMs;
        const float step = std::max(blockMs, excess / 3.0f);
        return std::max(floorMs, currentMs - step);
    }
}
