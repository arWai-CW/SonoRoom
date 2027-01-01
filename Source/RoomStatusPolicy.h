// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

namespace roomstatus
{

enum class Severity {
    Info,
    Progress,
    Warning,
    Error,
};

constexpr double kInfoAutoDismissMs = 2600.0;
constexpr int kMaxMessageLines = 3;

constexpr bool shouldAutoDismiss(Severity severity) noexcept
{
    return severity == Severity::Info;
}

constexpr bool shouldExpire(Severity severity, double elapsedMs) noexcept
{
    return shouldAutoDismiss(severity) && elapsedMs > kInfoAutoDismissMs;
}

// Keep Error, Warning, and Progress banners across room-exit transitions
// (setRoom(false)) so errors emitted while leaving/rebuilding and active
// reconnect notices are not immediately erased.
constexpr bool shouldPreserveOnRoomExit(Severity severity) noexcept
{
    return severity != Severity::Info;
}

// Clear in-progress notices (e.g. reconnecting) on a clean disconnect while
// keeping any Error or Warning banner visible.
constexpr bool shouldClearOnCleanDisconnect(Severity severity) noexcept
{
    return severity == Severity::Progress;
}

constexpr bool isDismissibleByUser(Severity severity) noexcept
{
    return severity != Severity::Info;
}

constexpr bool isHighPriorityAnnouncement(Severity severity) noexcept
{
    return severity == Severity::Error;
}

constexpr bool showsDismissButton(Severity severity, bool hasPrimaryAction) noexcept
{
    if (severity == Severity::Error || severity == Severity::Warning)
        return true;
    if (severity == Severity::Progress)
        return !hasPrimaryAction;
    return false;
}

} // namespace roomstatus
