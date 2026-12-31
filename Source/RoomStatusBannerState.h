// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <string>
#include <utility>

namespace RoomStatusBanner
{

enum class RoomStatusKind { Info, Error };

// Pure state policy for RoomSurface status notices:
// - Info notices auto-expire after kInfoAutoHideMs (2600 ms) and clear on setRoom(false).
// - Error notices stay visible across timer ticks and setRoom(false) until dismissed or replaced.
class RoomStatusBannerState
{
public:
    static constexpr double kInfoAutoHideMs = 2600.0;

    void showInfo(std::string text, double nowMs)
    {
        if (text.empty()) {
            clear();
            return;
        }
        visible = true;
        kind = RoomStatusKind::Info;
        message = std::move(text);
        retryAvailable = false;
        shownAtMs = nowMs;
    }

    void showError(std::string text, bool canRetry, double nowMs)
    {
        if (text.empty()) {
            clear();
            return;
        }
        visible = true;
        kind = RoomStatusKind::Error;
        message = std::move(text);
        retryAvailable = canRetry;
        shownAtMs = nowMs;
    }

    void dismiss() { clear(); }

    void clear()
    {
        visible = false;
        kind = RoomStatusKind::Info;
        message.clear();
        retryAvailable = false;
        shownAtMs = 0.0;
    }

    // Returns true if the visible state changed.
    bool onRoomChanged(bool joined)
    {
        if (!joined && visible && kind == RoomStatusKind::Info) {
            clear();
            return true;
        }
        return false;
    }

    // Returns true if an Info notice expired and was hidden.
    bool tick(double nowMs)
    {
        if (visible && kind == RoomStatusKind::Info && (nowMs - shownAtMs) > kInfoAutoHideMs) {
            clear();
            return true;
        }
        return false;
    }

    bool isVisible() const noexcept { return visible; }
    bool isInfo() const noexcept { return visible && kind == RoomStatusKind::Info; }
    bool isError() const noexcept { return visible && kind == RoomStatusKind::Error; }
    bool hasRetry() const noexcept { return visible && kind == RoomStatusKind::Error && retryAvailable; }
    RoomStatusKind getKind() const noexcept { return kind; }
    const std::string& getMessage() const noexcept { return message; }
    double getShownAtMs() const noexcept { return shownAtMs; }

private:
    bool visible = false;
    RoomStatusKind kind = RoomStatusKind::Info;
    std::string message;
    bool retryAvailable = false;
    double shownAtMs = 0.0;
};

} // namespace RoomStatusBanner
