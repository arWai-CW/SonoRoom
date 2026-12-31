// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: unit tests for RoomStatusBannerState policy.
#include "../Source/RoomStatusBannerState.h"

#include <cstdio>
#include <string>

static int gFailures = 0;

static void check(bool condition, const char* label)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        ++gFailures;
    }
}

static void testInfoAutoExpiry()
{
    using namespace RoomStatusBanner;

    RoomStatusBannerState state;
    check(!state.isVisible(), "starts hidden");
    check(!state.isInfo(), "starts not info");
    check(!state.isError(), "starts not error");
    check(!state.hasRetry(), "starts without retry");

    state.showInfo("Link copied.", 1000.0);
    check(state.isVisible(), "info notice is visible");
    check(state.isInfo(), "info notice reports isInfo");
    check(!state.isError(), "info notice is not error");
    check(!state.hasRetry(), "info notice never has retry");
    check(state.getKind() == RoomStatusKind::Info, "info kind matches");
    check(state.getMessage() == "Link copied.", "info message stored");
    check(state.getShownAtMs() == 1000.0, "info timestamp stored");

    // Still visible at and before 2600 ms.
    check(!state.tick(2000.0), "info does not expire at +1000 ms");
    check(state.isVisible(), "info still visible at +1000 ms");
    check(!state.tick(3600.0), "info does not expire at exact +2600 ms boundary");
    check(state.isVisible(), "info still visible at exact +2600 ms");

    // Expires strictly past 2600 ms.
    check(state.tick(3600.1), "info expires past +2600 ms");
    check(!state.isVisible(), "info hidden after expiry");
    check(state.getMessage().empty(), "info message cleared after expiry");
    check(!state.tick(5000.0), "subsequent ticks after expiry return false");
}

static void testErrorPersistsAcrossTicksAndDisconnect()
{
    using namespace RoomStatusBanner;

    RoomStatusBannerState state;
    state.showError("Connect failed: timed out", true, 500.0);
    check(state.isVisible(), "error banner is visible");
    check(state.isError(), "error banner reports isError");
    check(!state.isInfo(), "error banner is not info");
    check(state.hasRetry(), "retryable error reports hasRetry");
    check(state.getKind() == RoomStatusKind::Error, "error kind matches");
    check(state.getMessage() == "Connect failed: timed out", "error message stored");
    check(state.getShownAtMs() == 500.0, "error timestamp stored");

    // Persists past 2600 ms and arbitrarily long durations.
    check(!state.tick(3500.0), "error does not expire at +3000 ms");
    check(!state.tick(600500.0), "error does not expire after 10 minutes");
    check(state.isVisible() && state.isError(), "error remains active after ticks");

    // Persists across setRoom(false).
    check(!state.onRoomChanged(false), "setRoom(false) does not hide error banner");
    check(state.isVisible() && state.isError(), "error still visible after setRoom(false)");
    check(state.hasRetry(), "retry state preserved across setRoom(false)");

    // Dismiss hides error and resets retry state.
    state.dismiss();
    check(!state.isVisible(), "dismiss hides error banner");
    check(!state.isError(), "dismiss clears error state");
    check(!state.hasRetry(), "dismiss clears retry availability");
    check(state.getMessage().empty(), "dismiss clears message");
}

static void testInfoClearedOnDisconnect()
{
    using namespace RoomStatusBanner;

    RoomStatusBannerState state;
    state.showInfo("Joining room...", 100.0);
    check(state.isInfo(), "info visible before disconnect");
    check(state.onRoomChanged(false), "setRoom(false) clears info notice");
    check(!state.isVisible(), "info hidden after setRoom(false)");
    check(!state.onRoomChanged(false), "repeated setRoom(false) is a no-op");
}

static void testReplacementAndRetryState()
{
    using namespace RoomStatusBanner;

    RoomStatusBannerState state;
    state.showError("Connect failed: host unreachable", true, 100.0);
    check(state.hasRetry(), "first error is retryable");

    // Replacing with a non-retryable error (e.g. validation or generic ClientEvent::Error).
    state.showError("Enter a valid room code or invitation link.", false, 200.0);
    check(state.isError(), "second error active");
    check(!state.hasRetry(), "non-retryable error omits retry");
    check(state.getMessage() == "Enter a valid room code or invitation link.", "newer error replaces message");
    check(state.getShownAtMs() == 200.0, "newer error updates timestamp");

    // Replacing an error with an info toast (e.g. new join starting).
    state.showInfo("Joining room...", 300.0);
    check(state.isInfo(), "info replaces prior error");
    check(!state.isError(), "prior error cleared when info shown");
    check(!state.hasRetry(), "retry cleared when info shown");

    // Empty message clears active error.
    state.showError("Failed to rebuild room: timeout", true, 400.0);
    check(state.isError(), "error active before empty clear");
    state.showInfo("", 500.0);
    check(!state.isVisible(), "empty info clears active error");

    state.showError("Another error", true, 600.0);
    state.showError("", false, 700.0);
    check(!state.isVisible(), "empty error clears active error");
}

int main()
{
    testInfoAutoExpiry();
    testErrorPersistsAcrossTicksAndDisconnect();
    testInfoClearedOnDisconnect();
    testReplacementAndRetryState();

    if (gFailures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", gFailures);
        return 1;
    }
    std::printf("RoomStatusBannerState tests passed\n");
    return 0;
}
