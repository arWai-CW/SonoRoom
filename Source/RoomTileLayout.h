// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

namespace roomtile
{

// Shared geometry for ParticipantTile's vertical stack and RoomHome's
// participant grid. ParticipantTile::resized() consumes these constants so the
// minimum tile height always fits the network stats row, volume row, and level
// meter.
inline constexpr int kTilePaddingH = 16;
inline constexpr int kTilePaddingV = 14;
inline constexpr int kTileVerticalPadding = kTilePaddingV * 2;
inline constexpr int kTitleRowHeight = 20;
inline constexpr int kTitleSpacing = 2;
inline constexpr int kStatsRowHeight = 188;
inline constexpr int kVolumeRowHeight = 26;
inline constexpr int kMeterSpacing = 9;
inline constexpr int kMeterHeight = 5;
inline constexpr int kStackedBuffer = 4;
inline constexpr int kHorizontalStackThreshold = 430;

inline constexpr int kPendingTileMinHeight = 120;
inline constexpr int kSingleTileMaxHeight = 320;
inline constexpr int kPendingTileMaxHeight = 200;
inline constexpr int kPendingTileMaxHeightCompact = 152;

// Vertical space required by the stacked layout for a full stats row, volume
// row, and level meter (282 px at the current 188 px stats height).
inline constexpr int stackedTileRequiredHeight(int statsHeight) noexcept
{
    return kTileVerticalPadding + kTitleRowHeight + kTitleSpacing + statsHeight + kVolumeRowHeight + kMeterSpacing +
           kMeterHeight + kStackedBuffer;
}

inline constexpr int kMinConnectedTileHeight = stackedTileRequiredHeight(kStatsRowHeight);
static_assert(kMinConnectedTileHeight == 282,
              "Connected tile minimum height must keep the full 26 px volume row and 5 px level meter visible");

struct TileHeightLimits {
    int minTileH = 0;
    int maxTileH = 0;
};

// Lower/upper height bounds for the participant tile grid. maxTileH is always
// clamped to at least minTileH so jlimit() never receives a reversed range.
inline constexpr TileHeightLimits tileHeightLimits(int total, bool hasConnectedTiles) noexcept
{
    const int minTileH = hasConnectedTiles ? kMinConnectedTileHeight : kPendingTileMinHeight;
    int maxTileH = total == 1          ? kSingleTileMaxHeight
                   : hasConnectedTiles ? kMinConnectedTileHeight
                   : total <= 4        ? kPendingTileMaxHeight
                                       : kPendingTileMaxHeightCompact;
    if (maxTileH < minTileH)
        maxTileH = minTileH;
    return {minTileH, maxTileH};
}

inline constexpr int clampTileHeight(int preferredHeight, int minTileH, int maxTileH) noexcept
{
    const int upper = maxTileH < minTileH ? minTileH : maxTileH;
    if (preferredHeight < minTileH)
        return minTileH;
    return preferredHeight > upper ? upper : preferredHeight;
}

inline constexpr int takeFromTop(int& remaining, int amount) noexcept
{
    const int taken = remaining < amount ? remaining : amount;
    remaining -= taken;
    return taken;
}

// Vertical allocation of the stacked ParticipantTile layout (width below
// kHorizontalStackThreshold) for a tile height.
struct StackedTileAllocation {
    int statsHeight = 0;
    int volumeHeight = 0;
    int meterHeight = 0;
    int avatarHeight = 0;
};

inline constexpr StackedTileAllocation stackedTileAllocation(int tileHeight) noexcept
{
    int remaining = tileHeight - kTileVerticalPadding;
    if (remaining < 0)
        remaining = 0;

    StackedTileAllocation out{};
    takeFromTop(remaining, kTitleRowHeight);
    takeFromTop(remaining, kTitleSpacing);
    out.statsHeight = takeFromTop(remaining, kStatsRowHeight);
    out.volumeHeight = takeFromTop(remaining, kVolumeRowHeight);
    takeFromTop(remaining, kMeterSpacing);
    out.meterHeight = takeFromTop(remaining, kMeterHeight);
    out.avatarHeight = remaining > 8 ? remaining - 8 : 0;
    return out;
}

} // namespace roomtile
