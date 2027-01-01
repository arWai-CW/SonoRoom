#include "../Source/RoomTapTempo.h"

#include <cmath>
#include <iostream>

namespace
{
bool check(bool condition, const char* label)
{
    if (!condition)
        std::cerr << "FAIL: " << label << '\n';
    return condition;
}
} // namespace

int main()
{
    bool ok = true;

    // 1. Steady 120 BPM (500 ms intervals) converges accurately across 4 taps
    {
        roomtaptempo::TapTempoCalculator calc;
        ok &= check(!calc.tap(1000.0).has_value(), "first tap returns nullopt");
        ok &= check(calc.getTapCount() == 1, "tap count is 1 after first tap");

        const auto b2 = calc.tap(1500.0);
        ok &= check(b2.has_value() && std::abs(*b2 - 120.0) < 0.01, "second tap yields 120 BPM");

        const auto b3 = calc.tap(2000.0);
        ok &= check(b3.has_value() && std::abs(*b3 - 120.0) < 0.01, "third tap yields 120 BPM");

        const auto b4 = calc.tap(2500.0);
        ok &= check(b4.has_value() && std::abs(*b4 - 120.0) < 0.01, "fourth tap yields 120 BPM");
        ok &= check(calc.getTapCount() == 4, "tap count is 4");
    }

    // 2. Sliding window retains at most 6 timestamps (5 intervals)
    {
        roomtaptempo::TapTempoCalculator calc;
        // First 3 taps at 60 BPM (1000 ms)
        calc.tap(0.0);
        calc.tap(1000.0);
        calc.tap(2000.0);
        // Next 6 taps at 150 BPM (400 ms)
        double t = 2400.0;
        std::optional<double> last;
        for (int i = 0; i < 6; ++i) {
            last = calc.tap(t);
            t += 400.0;
        }
        ok &= check(calc.getTapCount() == 6, "window capped at 6 timestamps");
        ok &=
            check(last.has_value() && std::abs(*last - 150.0) < 0.01, "sliding window converges to new 150 BPM tempo");
    }

    // 3. Timeout > 2500 ms resets tap sequence
    {
        roomtaptempo::TapTempoCalculator calc;
        calc.tap(1000.0);
        calc.tap(1500.0); // 120 BPM
        ok &= check(!calc.isExpired(3999.0), "not expired at 2499 ms");
        ok &= check(calc.isExpired(4001.0), "expired after 2500 ms");

        // Gap of 2600 ms resets sequence
        const auto afterTimeout = calc.tap(4100.0);
        ok &= check(!afterTimeout.has_value(), "tap after >2500 ms resets sequence");
        ok &= check(calc.getTapCount() == 1, "tap count reset to 1");

        const auto next = calc.tap(4700.0); // 600 ms -> 100 BPM
        ok &= check(next.has_value() && std::abs(*next - 100.0) < 0.01, "new sequence computes 100 BPM");
    }

    // 4. Clamping to [20, 300] BPM
    {
        roomtaptempo::TapTempoCalculator calc;
        calc.tap(1000.0);
        // Very fast tap: 50 ms -> 1200 BPM raw, clamped to 300 BPM
        const auto fast = calc.tap(1050.0);
        ok &= check(fast.has_value() && std::abs(*fast - 300.0) < 0.001, "clamps upper bound to 300 BPM");

        calc.reset();
        calc.tap(1000.0);
        // Slow tap within timeout: 2450 ms -> 24.49 BPM (above 20)
        const auto slow = calc.tap(3450.0);
        ok &= check(slow.has_value() && *slow >= 20.0 && *slow <= 25.0, "slow tap within timeout stays in range");

        // Custom higher timeout to verify lower clamp at 20 BPM (4000 ms -> 15 BPM raw -> 20 BPM)
        roomtaptempo::TapTempoCalculator slowCalc(20.0, 300.0, 5000.0, 6);
        slowCalc.tap(1000.0);
        const auto clampedLow = slowCalc.tap(5000.0);
        ok &= check(clampedLow.has_value() && std::abs(*clampedLow - 20.0) < 0.001, "clamps lower bound to 20 BPM");
    }

    // 5. Non-monotonic or non-finite timestamps reset safely
    {
        roomtaptempo::TapTempoCalculator calc;
        calc.tap(2000.0);
        calc.tap(2500.0);
        const auto backInTime = calc.tap(2400.0);
        ok &= check(!backInTime.has_value(), "non-monotonic timestamp resets sequence");
        ok &= check(calc.getTapCount() == 1, "tap count is 1 after non-monotonic reset");

        const auto nanTap = calc.tap(std::nan(""));
        ok &= check(!nanTap.has_value(), "NaN timestamp ignored");
    }

    return ok ? 0 : 1;
}
