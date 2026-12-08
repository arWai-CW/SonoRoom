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

    void sample(std::optional<float> latency, std::int64_t dropped)
    {
        Sample sample { latency, std::nullopt };
        if (lastDropped && dropped >= *lastDropped)
            sample.dropped = dropped - *lastDropped;
        lastDropped = dropped;
        samples[next] = sample;
        next = (next + 1) % capacity;
    }

    std::optional<float> latencyAt(std::size_t index) const
    {
        return samples[(next + index) % capacity].latency;
    }

    std::optional<std::int64_t> lostBlocks() const
    {
        std::optional<std::int64_t> total;
        for (const auto& sample : samples)
            if (sample.dropped)
                total = total.value_or(0) + *sample.dropped;
        return total;
    }

private:
    struct Sample
    {
        std::optional<float> latency;
        std::optional<std::int64_t> dropped;
    };

    std::array<Sample, capacity> samples {};
    std::size_t next = 0;
    std::optional<std::int64_t> lastDropped;
};

}
