// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <cstdint>
#include <optional>

namespace sonoroom {

class PeerTransferRate
{
public:
    std::optional<double> sample(std::int64_t bytes, double nowMs)
    {
        const auto elapsedMs = nowMs - lastMs;
        std::optional<double> rate;
        if (haveSample && elapsedMs > 0.0 && bytes >= lastBytes)
            rate = 8.0 * (bytes - lastBytes) / elapsedMs;

        haveSample = true;
        lastBytes = bytes;
        lastMs = nowMs;
        return rate;
    }

private:
    bool haveSample = false;
    std::int64_t lastBytes = 0;
    double lastMs = 0.0;
};

}
