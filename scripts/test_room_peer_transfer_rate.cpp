// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomPeerTransferRate.h"

#include <cassert>

int main()
{
    sonoroom::PeerTransferRate rate;
    assert(!rate.sample(100000, 1000.0));
    assert(rate.sample(108000, 1500.0) == 128.0);
    assert(rate.sample(108000, 2500.0) == 0.0);
    assert(!rate.sample(100, 3500.0));
    assert(!rate.sample(200, 3500.0));
    assert(rate.sample(16200, 4500.0) == 128.0);
}
