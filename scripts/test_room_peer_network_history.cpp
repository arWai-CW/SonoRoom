// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomPeerNetworkHistory.h"

#include <cassert>

int main()
{
    sonoroom::PeerNetworkHistory history;
    constexpr auto capacity = sonoroom::PeerNetworkHistory::capacity;
    assert(!history.lossPercent());
    history.sample(24.0f, 1000, 10);
    assert(!history.latencyAt(capacity - 2));
    assert(history.latencyAt(capacity - 1) == 24.0f);
    assert(!history.lossPercent());

    history.sample(std::nullopt, 1099, 11);
    assert(!history.latencyAt(capacity - 1));
    assert(history.lossPercent() == 1.0);
    history.sample(25.0f, 1100, 0);
    assert(history.lossPercent() == 1.0);
    for (std::size_t i = 0; i < capacity; ++i)
        history.sample(30.0f, 1200 + i, 0);
    assert(history.latencyAt(0) == 30.0f);
    assert(history.lossPercent() == 0.0);
}
