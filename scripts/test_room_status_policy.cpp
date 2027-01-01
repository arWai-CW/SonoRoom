// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomStatusPolicy.h"

#include <iostream>

int main()
{
    int failures = 0;
    const auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::cerr << "FAIL: " << msg << '\n';
            ++failures;
        }
    };

    using namespace roomstatus;

    // 1. Only Info auto-dismisses after 2600 ms.
    check(shouldAutoDismiss(Severity::Info), "Info should auto-dismiss");
    check(!shouldAutoDismiss(Severity::Progress), "Progress must not auto-dismiss");
    check(!shouldAutoDismiss(Severity::Warning), "Warning must not auto-dismiss");
    check(!shouldAutoDismiss(Severity::Error), "Error must not auto-dismiss");

    check(!shouldExpire(Severity::Info, 0.0), "Info does not expire immediately");
    check(!shouldExpire(Severity::Info, 2600.0), "Info does not expire at exact boundary");
    check(shouldExpire(Severity::Info, 2601.0), "Info expires after 2600 ms");
    check(!shouldExpire(Severity::Progress, 60000.0), "Progress never expires after 60 s");
    check(!shouldExpire(Severity::Warning, 60000.0), "Warning never expires after 60 s");
    check(!shouldExpire(Severity::Error, 60000.0), "Error never expires after 60 s");

    // 2. Room-exit preservation: Error, Warning, and Progress survive setRoom(false); Info clears.
    check(!shouldPreserveOnRoomExit(Severity::Info), "Info clears on room exit");
    check(shouldPreserveOnRoomExit(Severity::Progress), "Progress survives room exit");
    check(shouldPreserveOnRoomExit(Severity::Warning), "Warning survives room exit");
    check(shouldPreserveOnRoomExit(Severity::Error), "Error survives room exit");

    // 3. Clean disconnect clears Progress without erasing Error or Warning.
    check(!shouldClearOnCleanDisconnect(Severity::Info), "Clean disconnect does not special-case Info");
    check(shouldClearOnCleanDisconnect(Severity::Progress), "Clean disconnect clears Progress");
    check(!shouldClearOnCleanDisconnect(Severity::Warning), "Clean disconnect preserves Warning");
    check(!shouldClearOnCleanDisconnect(Severity::Error), "Clean disconnect preserves Error");

    // 4. User dismissal and Dismiss button visibility.
    check(!isDismissibleByUser(Severity::Info), "Info pill is not user-dismissible via Escape");
    check(isDismissibleByUser(Severity::Progress), "Progress is user-dismissible");
    check(isDismissibleByUser(Severity::Warning), "Warning is user-dismissible");
    check(isDismissibleByUser(Severity::Error), "Error is user-dismissible");

    check(!showsDismissButton(Severity::Info, false), "Info pill omits Dismiss button");
    check(!showsDismissButton(Severity::Info, true), "Info pill omits Dismiss button even with action");
    check(!showsDismissButton(Severity::Progress, true), "Progress with Cancel omits redundant Dismiss button");
    check(showsDismissButton(Severity::Progress, false), "Progress without action shows Dismiss button");
    check(showsDismissButton(Severity::Warning, false), "Warning always shows Dismiss button");
    check(showsDismissButton(Severity::Warning, true), "Warning with action shows Dismiss button");
    check(showsDismissButton(Severity::Error, false), "Error always shows Dismiss button");
    check(showsDismissButton(Severity::Error, true), "Error with Retry shows Dismiss button");

    // 5. Accessibility announcement priority.
    check(!isHighPriorityAnnouncement(Severity::Info), "Info uses medium announcement priority");
    check(!isHighPriorityAnnouncement(Severity::Progress), "Progress uses medium announcement priority");
    check(!isHighPriorityAnnouncement(Severity::Warning), "Warning uses medium announcement priority");
    check(isHighPriorityAnnouncement(Severity::Error), "Error uses high announcement priority");

    if (failures > 0) {
        std::cerr << failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All RoomStatusPolicy tests passed.\n";
    return 0;
}
