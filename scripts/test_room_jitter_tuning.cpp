#include "../Source/RoomJitterTuning.h"
#include <iostream>

int main()
{
    using namespace RoomJitterTuning;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        return condition;
    };
    bool ok = true;
    ok &= check(jitterFloor(6, 0) == 6, "Stable network starts at the hardware floor");
    const auto variableFloor = jitterFloor(6, 64);
    ok &= check(variableFloor == 18, "RTT variance is converted to milliseconds before calculating the jitter allowance");
    ok &= check(probe(6, 2, variableFloor, 12, 9, 5) == 6, "Variation alone does not reset the active jitter buffer");
    ok &= check(afterLoss(6, 2, variableFloor, 1, 5, 1) == 18, "Sustained loss applies the measured jitter allowance");
    ok &= check(afterLoss(18, 2, variableFloor, 1, 5, 1) == 20, "Loss burst raises the buffer");
    ok &= check(afterLoss(20, 2, variableFloor, 0.1, 5, 1) == 20, "Loss adjustments are rate limited");
    ok &= check(afterLoss(20, 2, variableFloor, 1, 0.5f, 1) == 20, "Sporadic loss does not force growth");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1) == 120, "Persistent losses cannot grow the buffer indefinitely");
    ok &= check(probe(20, 2, variableFloor, 3, 9, 5) == 20, "No decrease immediately after loss");
    ok &= check(probe(20, 2, variableFloor, 12, 2, 5) == 20, "No decrease during probe cooldown");
    ok &= check(probe(20, 2, variableFloor, 12, 9, 5) == 18, "Stable stream steps down to the jitter floor");
    ok &= check(probe(18, 2, jitterFloor(6, 0), 12, 9, 5) == 16, "Recovery probes downward one block at a time");
    return ok ? 0 : 1;
}
