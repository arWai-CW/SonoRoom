// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace roomdrawer
{

// Breakpoints for responsive SideDrawer layouts (200-400px drawer range,
// plus 500px modal settings dialog and 368px floating peer-inserts window).
inline constexpr int kStackedSettingsThreshold = 360;
inline constexpr int kMinSettingsLeftIndent = 96;
inline constexpr int kMaxSettingsLeftIndent = 138;
inline constexpr int kPeerButtonsWrapThreshold = 320;
inline constexpr int kBaseDeviceSelectorHeight = 428;

// Interface implemented by drawer content components whose preferred vertical
// scroll height depends on the assigned drawer width or dynamic row visibility.
class ResponsiveDrawerContent
{
public:
    virtual ~ResponsiveDrawerContent() = default;
    virtual int preferredDrawerHeightForWidth(int width) const = 0;
    virtual void setPreferredDrawerHeightCallback(std::function<void(int)> callback) = 0;
};

inline constexpr bool shouldStackSettingsRows(int width) noexcept
{
    return width < kStackedSettingsThreshold;
}

inline int settingsLeftIndent(int width) noexcept
{
    if (shouldStackSettingsRows(width))
        return 0;
    const int proportional = static_cast<int>(std::lround(static_cast<double>(width) * 0.30));
    return std::clamp(proportional, kMinSettingsLeftIndent, kMaxSettingsLeftIndent);
}

inline constexpr int settingsStackedLabelHeight(int itemHeight) noexcept
{
    return itemHeight - 4 > 18 ? itemHeight - 4 : 18;
}

struct StreamControlsHeightSpec {
    int width = 0;
    int itemHeight = 24;
    bool hasActionRow = false;
    bool hasCableHint = false;
};

inline constexpr int streamControlsPreferredHeight(const StreamControlsHeightSpec& spec) noexcept
{
    const int itemH = spec.itemHeight > 0 ? spec.itemHeight : 24;
    if (!shouldStackSettingsRows(spec.width))
        return (spec.hasCableHint ? 4 : 2) * itemH;

    int height = settingsStackedLabelHeight(itemH) + itemH; // label + chooser
    if (spec.hasActionRow)
        height += itemH; // action buttons row (Install/Portable/Get VB-CABLE/Reconnect)
    height += itemH;     // detail status row
    if (spec.hasCableHint)
        height += 3 * itemH; // wrapped cable hint
    return height;
}

struct SettingsHeightSpec {
    int width = 0;
    int itemHeight = 24;
    bool showSendFormat = true;
    bool showSendChannels = true;
    bool showStreamControls = true;
    bool streamHasActionRow = false;
    bool streamHasCableHint = false;
    bool showFeedbackLoopMute = false;
    bool showPrivacyToggle = false;
    bool showUpdateToggle = false;
    int deviceSelectorMinHeight = kBaseDeviceSelectorHeight;
};

inline constexpr int settingsPreferredHeight(const SettingsHeightSpec& spec) noexcept
{
    const int itemH = spec.itemHeight > 0 ? spec.itemHeight : 24;
    const bool stacked = shouldStackSettingsRows(spec.width);
    const int labelH = settingsStackedLabelHeight(itemH);

    int height = itemH; // automaticLatencyButton
    if (spec.showUpdateToggle)
        height += itemH;
    if (spec.showSendFormat)
        height += stacked ? (labelH + itemH) : itemH;
    if (spec.showSendChannels)
        height += stacked ? (labelH + itemH) : itemH;
    if (spec.showStreamControls) {
        height += streamControlsPreferredHeight(
            StreamControlsHeightSpec{spec.width, itemH, spec.streamHasActionRow, spec.streamHasCableHint});
    }
    if (spec.showFeedbackLoopMute) {
        if (stacked)
            height += labelH + itemH;
        else
            height += itemH + (itemH >> 1);
    }
    if (spec.showPrivacyToggle) {
        if (stacked)
            height += labelH + itemH;
        else
            height += itemH + (itemH >> 1);
    }
    height += spec.deviceSelectorMinHeight > 0 ? spec.deviceSelectorMinHeight : kBaseDeviceSelectorHeight;
    return height;
}

inline constexpr bool shouldWrapPeerActionButtons(int availableWidth) noexcept
{
    return availableWidth < kPeerButtonsWrapThreshold;
}

inline constexpr int peerActionButtonsHeight(int availableWidth, int rowHeight, int rowGap) noexcept
{
    return shouldWrapPeerActionButtons(availableWidth) ? (rowHeight * 2 + rowGap) : rowHeight;
}

struct PeerActionButtonRowWidths {
    bool wrapped = false;
    std::array<int, 5> widths{}; // [bypass, edit, remove, up, down]
};

inline PeerActionButtonRowWidths computePeerActionButtonWidths(int availableWidth) noexcept
{
    PeerActionButtonRowWidths result;
    const int bw = std::max(0, availableWidth);
    if (shouldWrapPeerActionButtons(bw)) {
        result.wrapped = true;
        const int topThird = bw / 3;
        result.widths[0] = topThird;
        result.widths[1] = topThird;
        result.widths[2] = bw - topThird * 2;
        const int bottomHalf = bw / 2;
        result.widths[3] = bottomHalf;
        result.widths[4] = bw - bottomHalf;
        return result;
    }

    result.wrapped = false;
    const int bypassW = std::clamp(static_cast<int>(std::lround(bw * 0.22)), 58, 76);
    const int editW = std::clamp(static_cast<int>(std::lround(bw * 0.16)), 42, 56);
    const int removeW = std::clamp(static_cast<int>(std::lround(bw * 0.22)), 54, 74);
    const int upW = std::clamp(static_cast<int>(std::lround(bw * 0.19)), 44, 62);
    const int downW = std::max(0, bw - bypassW - editW - removeW - upW);
    result.widths = {bypassW, editW, removeW, upW, downW};
    return result;
}

struct PeerReceiveHeightSpec {
    int viewWidth = 368;
    int pad = 12;
    int baseHeightWithoutButtons = 0;
    int buttonsH = 30;
    int buttonRowGap = 4;
};

inline constexpr int peerReceivePreferredHeight(const PeerReceiveHeightSpec& spec) noexcept
{
    const int availableWidth = spec.viewWidth > spec.pad * 2 ? (spec.viewWidth - spec.pad * 2) : 0;
    return spec.baseHeightWithoutButtons + peerActionButtonsHeight(availableWidth, spec.buttonsH, spec.buttonRowGap);
}

} // namespace roomdrawer
