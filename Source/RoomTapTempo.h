// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <optional>

namespace roomtaptempo
{

class TapTempoCalculator
{
public:
    static constexpr double kDefaultMinBpm = 20.0;
    static constexpr double kDefaultMaxBpm = 300.0;
    static constexpr double kDefaultTimeoutMs = 2500.0;
    static constexpr std::size_t kDefaultMaxTaps = 6;

    explicit TapTempoCalculator(double minBpmIn = kDefaultMinBpm, double maxBpmIn = kDefaultMaxBpm,
                                double timeoutMsIn = kDefaultTimeoutMs,
                                std::size_t maxTapsIn = kDefaultMaxTaps) noexcept
        : minBpm(minBpmIn), maxBpm(maxBpmIn), timeoutMs(timeoutMsIn), maxTaps(std::max<std::size_t>(2, maxTapsIn))
    {
    }

    // Records a high-resolution tap timestamp (in milliseconds).
    // Resets the tap window if more than timeoutMs elapsed since the previous tap
    // or if the timestamp is not strictly increasing.
    // Returns the clamped average BPM once at least 2 taps are recorded.
    std::optional<double> tap(double timestampMs)
    {
        if (!std::isfinite(timestampMs))
            return std::nullopt;

        if (!timestamps.empty()) {
            const double delta = timestampMs - timestamps.back();
            if (delta <= 0.0 || delta > timeoutMs)
                timestamps.clear();
        }

        timestamps.push_back(timestampMs);
        while (timestamps.size() > maxTaps)
            timestamps.pop_front();

        if (timestamps.size() < 2)
            return std::nullopt;

        const double totalMs = timestamps.back() - timestamps.front();
        if (totalMs <= 0.0)
            return std::nullopt;

        const double avgIntervalMs = totalMs / static_cast<double>(timestamps.size() - 1);
        const double rawBpm = 60000.0 / avgIntervalMs;
        return std::clamp(rawBpm, minBpm, maxBpm);
    }

    void reset() noexcept { timestamps.clear(); }

    std::size_t getTapCount() const noexcept { return timestamps.size(); }

    bool isExpired(double nowMs) const noexcept
    {
        if (timestamps.empty() || !std::isfinite(nowMs))
            return true;
        return (nowMs - timestamps.back()) > timeoutMs;
    }

    double getMinBpm() const noexcept { return minBpm; }
    double getMaxBpm() const noexcept { return maxBpm; }
    double getTimeoutMs() const noexcept { return timeoutMs; }

private:
    double minBpm;
    double maxBpm;
    double timeoutMs;
    std::size_t maxTaps;
    std::deque<double> timestamps;
};

} // namespace roomtaptempo
