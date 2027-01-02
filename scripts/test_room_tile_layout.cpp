// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomTileLayout.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

namespace
{

void testMinimumTileHeightFitsStackedRows()
{
    // Stats row at its current 188 px height requires 282 px so the volume row
    // (26 px) and level meter (5 px) are never clipped.
    assert(roomtile::kStatsRowHeight == 188);
    assert(roomtile::stackedTileRequiredHeight(roomtile::kStatsRowHeight) == 282);
    assert(roomtile::kMinConnectedTileHeight == 282);

    const auto allocation = roomtile::stackedTileAllocation(roomtile::kMinConnectedTileHeight);
    assert(allocation.statsHeight == roomtile::kStatsRowHeight);
    assert(allocation.volumeHeight == 26);
    assert(allocation.meterHeight == 5);

    // The old 260 px multi-peer height squeezed the volume row and hid the meter.
    const auto squeezed = roomtile::stackedTileAllocation(260);
    assert(squeezed.statsHeight == roomtile::kStatsRowHeight);
    assert(squeezed.volumeHeight == 22);
    assert(squeezed.meterHeight == 0);
}

void testTileGridHeightLimitsNeverReverse()
{
    for (int total = 1; total <= 8; ++total) {
        for (bool hasConnected : {false, true}) {
            const auto limits = roomtile::tileHeightLimits(total, hasConnected);
            assert(limits.minTileH <= limits.maxTileH);
            assert(limits.minTileH > 0);

            if (total == 1) {
                assert(limits.minTileH == (hasConnected ? 282 : roomtile::kPendingTileMinHeight));
                assert(limits.maxTileH == roomtile::kSingleTileMaxHeight);
            } else if (hasConnected) {
                assert(limits.minTileH == 282);
                assert(limits.maxTileH == 282);
            } else {
                assert(limits.minTileH == roomtile::kPendingTileMinHeight);
                assert(limits.maxTileH ==
                       (total <= 4 ? roomtile::kPendingTileMaxHeight : roomtile::kPendingTileMaxHeightCompact));
            }
        }
    }
}

void testTileHeightClampAcrossViewportHeights()
{
    for (int total = 1; total <= 8; ++total) {
        for (bool hasConnected : {false, true}) {
            const auto limits = roomtile::tileHeightLimits(total, hasConnected);
            for (int availH : {200, 320, 480, 640, 720, 900, 1080, 1440}) {
                for (int rows = 1; rows <= (total + 1) / 2 + 1; ++rows) {
                    const int gap = 14;
                    const int preferred = (availH - 8 - gap * (rows - 1)) / rows;
                    const int tileH = roomtile::clampTileHeight(preferred, limits.minTileH, limits.maxTileH);
                    assert(tileH >= limits.minTileH);
                    assert(tileH <= limits.maxTileH);

                    if (hasConnected) {
                        // Multi-peer connected tiles always reserve enough room for the full stack.
                        assert(tileH >= 282);
                        const auto allocation = roomtile::stackedTileAllocation(tileH);
                        assert(allocation.statsHeight == roomtile::kStatsRowHeight);
                        assert(allocation.volumeHeight == 26);
                        assert(allocation.meterHeight == 5);
                    }
                }
            }
        }
    }

    // clampTileHeight also guards against reversed caller-supplied bounds.
    assert(roomtile::clampTileHeight(260, 282, 260) == 282);
    assert(roomtile::clampTileHeight(100, 120, 152) == 120);
    assert(roomtile::clampTileHeight(400, 120, 152) == 152);
    assert(roomtile::clampTileHeight(250, 282, 320) == 282);
}

} // namespace

int main()
{
    testMinimumTileHeightFitsStackedRows();
    testTileGridHeightLimitsNeverReverse();
    testTileHeightClampAcrossViewportHeights();
    std::cout << "test_room_tile_layout: all tests passed.\n";
    return 0;
}
