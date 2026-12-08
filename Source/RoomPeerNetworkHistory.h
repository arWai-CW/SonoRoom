// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace sonoroom {

class PeerNetworkHistory
{
public:
    static constexpr std::size_t capacity = 40;

    void sample(std::optional<float> latency, std::int64_t received, std::int64_t dropped)
    {
        Sample sample { latency, 0, 0 };
        if (haveCounts && received >= lastReceived && dropped >= lastDropped) {
            sample.received = received - lastReceived;
            sample.dropped = dropped - lastDropped;
        }
        haveCounts = true;
        lastReceived = received;
        lastDropped = dropped;
        samples[next] = sample;
        next = (next + 1) % capacity;
    }

    std::optional<float> latencyAt(std::size_t index) const
    {
        return samples[(next + index) % capacity].latency;
    }

    std::optional<double> lossPercent() const
    {
        double received = 0.0, dropped = 0.0;
        for (const auto& sample : samples) {
            received += sample.received;
            dropped += sample.dropped;
        }
        const auto total = received + dropped;
        return total > 0.0 ? std::optional<double>(100.0 * dropped / total) : std::nullopt;
    }

private:
    struct Sample
    {
        std::optional<float> latency;
        std::int64_t received = 0, dropped = 0;
    };

    std::array<Sample, capacity> samples {};
    std::size_t next = 0;
    std::int64_t lastReceived = 0, lastDropped = 0;
    bool haveCounts = false;
};

}
