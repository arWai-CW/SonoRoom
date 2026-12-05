#include "../Source/RoomJitterTuning.h"
#include <iostream>

namespace
{
    bool nearlyEqual(float a, float b, float epsilon = 1e-4f)
    {
        return std::fabs(a - b) <= epsilon;
    }
}

int main()
{
    using namespace RoomJitterTuning;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        return condition;
    };
    bool ok = true;

    // --- Less-conservative one-way jitter floor ---
    ok &= check(jitterFloor(6, 0) == 6, "Stable network starts at the hardware floor");
    // variance 64 ms^2 -> stddev 8 ms RTT; one-way approximation is 8 * 0.75 = 6 ms allowance
    const auto variableFloor = jitterFloor(6, 64);
    ok &= check(nearlyEqual(variableFloor, 12.0f), "RTT variance uses the 0.75x one-way jitter approximation");
    ok &= check(variableFloor < 18.0f, "One-way floor is less conservative than the old 1.5x round-trip allowance");
    // variance 256 ms^2 -> stddev 16 ms; allowance 12 ms
    ok &= check(nearlyEqual(jitterFloor(6, 256), 18.0f), "Jitter allowance scales with variance standard deviation");
    // Cap: huge variance saturates the allowance at 60 ms
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f), 66.0f), "One-way jitter allowance is capped at 60 ms");
    // Non-finite variance contributes nothing
    ok &= check(jitterFloor(6, -1.0f) == 6, "Negative variance is clamped to zero");
    ok &= check(jitterFloor(6, INFINITY) == 6, "Non-finite variance adds no allowance");

    // --- Predictive fillRatio cushion ---
    // Default fillRatio of 1.0 (healthy buffer) adds no cushion
    ok &= check(nearlyEqual(jitterFloor(6, 64, 1.0f), 12.0f), "Full buffer adds no predictive cushion");
    // fillRatio 0.25 is the boundary: no cushion at or above it
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.25f), 12.0f), "Fill ratio at 0.25 adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.5f), 12.0f), "Fill ratio above 0.25 adds no cushion");
    // fillRatio 0.1 -> (0.25 - 0.1) * 16 = 2.4 ms cushion
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.1f), 14.4f), "Low fill ratio adds a predictive cushion before loss occurs");
    // fillRatio 0 -> maximum cushion of 4 ms
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.0f), 16.0f), "Empty buffer adds the maximum 4 ms predictive cushion");
    // Cushion applies even on a stable network
    ok &= check(nearlyEqual(jitterFloor(6, 0, 0.0f), 10.0f), "Cushion applies even without measured variance");
    // Cushion is still bounded by the variance cap plus cushion, not part of the cap
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f, 0.0f), 70.0f), "Cushion stacks on top of the capped variance allowance");
    // Degenerate fillRatio inputs are ignored
    ok &= check(nearlyEqual(jitterFloor(6, 64, -1.0f), 12.0f), "Negative fill ratio adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, NAN), 12.0f), "NaN fill ratio adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, INFINITY), 12.0f), "Infinite fill ratio adds no cushion");

    // --- Loss growth (afterLoss) stays safe and bounded ---
    ok &= check(probe(6, 2, variableFloor, 12, 9, 5) == 6, "Variation alone does not reset the active jitter buffer");
    ok &= check(afterLoss(6, 2, variableFloor, 1, 5, 1) == 12, "Sustained loss applies the measured jitter allowance");
    ok &= check(afterLoss(12, 2, variableFloor, 1, 5, 1) == 14, "Loss burst raises the buffer");
    ok &= check(afterLoss(14, 2, variableFloor, 0.1, 5, 1) == 14, "Loss adjustments are rate limited");
    ok &= check(afterLoss(14, 2, variableFloor, 1, 0.5f, 1) == 14, "Sporadic loss does not force growth");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1) == 120, "Persistent losses cannot grow the buffer indefinitely");
    // A floor above 120 ms is honored as-is (the ceiling is max(120, floor)),
    // but such floors cannot occur in practice because the variance allowance is capped at 60 ms
    ok &= check(afterLoss(6, 2, 200.0f, 1, 5, 1) == 200, "Floors above the ceiling raise the ceiling rather than exceed it");
    // Realistic worst-case floor: minimum 6 + capped allowance 60 + cushion 4 = 70 ms
    ok &= check(afterLoss(6, 2, jitterFloor(6, 1.0e6f, 0.0f), 1, 5, 1) == 70, "Loss jumps straight to the realistic worst-case floor, well below the ceiling");
    // Floor below current never shrinks the buffer during loss handling
    ok &= check(afterLoss(30, 2, variableFloor, 1, 5, 1) == 32, "Loss growth still steps up one block above floor");

    // --- Faster downward probing: 5 s without loss is enough ---
    ok &= check(probe(20, 2, variableFloor, 3, 9, 5) == 20, "No decrease immediately after loss");
    ok &= check(probe(20, 2, variableFloor, 5.0, 9, 5) == 20, "Exactly 5 s since loss is not enough to probe down");
    ok &= check(nearlyEqual(probe(20, 2, variableFloor, 6.0, 9, 5), 18.0f), "Clean link for more than 5 s probes downward");
    ok &= check(probe(20, 2, variableFloor, 12, 2, 5) == 20, "No decrease during probe cooldown");
    ok &= check(probe(20, 2, variableFloor, 12, 9, 5) == 18, "Stable stream steps down one block per probe");
    ok &= check(probe(18, 2, jitterFloor(6, 0), 12, 9, 5) == 16, "Recovery probes downward one block at a time");
    ok &= check(probe(12, 2, variableFloor, 12, 9, 5) == 12, "Probe never goes below the jitter floor");
    // Predictive cushion raises the floor, so probing stops higher while the buffer runs low
    const auto cushionedFloor = jitterFloor(6, 64, 0.0f);
    ok &= check(probe(cushionedFloor, 2, cushionedFloor, 12, 9, 5) == cushionedFloor, "Probe respects the cushioned floor while the buffer runs low");

    return ok ? 0 : 1;
}
