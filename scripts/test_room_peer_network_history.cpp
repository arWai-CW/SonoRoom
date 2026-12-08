// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomPeerNetworkHistory.h"

#include <cassert>

int main()
{
    sonoroom::PeerNetworkHistory history;
    constexpr auto capacity = sonoroom::PeerNetworkHistory::capacity;
    assert(!history.lostBlocks());
    history.sample(24.0f, 10);
    assert(!history.latencyAt(capacity - 2));
    assert(history.latencyAt(capacity - 1) == 24.0f);
    assert(!history.lostBlocks());

    history.sample(std::nullopt, 14);
    assert(!history.latencyAt(capacity - 1));
    assert(history.lostBlocks() == 4);
    history.sample(25.0f, 0);
    assert(history.lostBlocks() == 4);
    history.sample(25.0f, 3);
    assert(history.lostBlocks() == 7);
    for (std::size_t i = 0; i < capacity; ++i)
        history.sample(30.0f, 3);
    assert(history.latencyAt(0) == 30.0f);
    assert(history.lostBlocks() == 0);
}
