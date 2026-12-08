#include "../Source/RoomAudioWatchdog.h"
#include <iostream>

int main()
{
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };

    using namespace RoomAudioWatchdog;
    State state;

    check(!checkAndAdvance(state, true, false, 1000, 0), "Does not restart before first heartbeat");
    check(!checkAndAdvance(state, true, false, 1000, 1000), "Records initial heartbeat without restarting");
    check(!checkAndAdvance(state, true, false, 2500, 1000), "Does not restart before stall threshold");
    check(!checkAndAdvance(state, true, true, 4000, 1000), "Does not restart while Audio Settings is open");
    check(checkAndAdvance(state, true, false, 4000, 1000), "Triggers restart after stall threshold");
    check(!checkAndAdvance(state, true, false, 6000, 1000), "Respects restart cooldown");
    check(checkAndAdvance(state, true, false, 9500, 1000), "Allows retry after cooldown");
    check(!checkAndAdvance(state, true, false, 10000, 9900), "Fresh heartbeat resets stall and retry count");
    check(state.consecutiveRestarts == 0, "Consecutive restart counter reset after recovery");

    // Exhaust max retries
    for (int i = 0; i < kMaxConsecutiveRestarts; ++i)
        check(checkAndAdvance(state, true, false, 20000 + i * 6000, 9900), "Allows bounded retries");
    check(!checkAndAdvance(state, true, false, 90000, 9900), "Stops after max consecutive restarts");

    return ok ? 0 : 1;
}
