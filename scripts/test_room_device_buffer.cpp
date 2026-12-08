#include "../Source/RoomDeviceBuffer.h"
#include <array>
#include <iostream>

int main()
{
    const std::array<int, 4> sizes { 64, 128, 256, 512 };
    const std::array<int, 3> noTinySizes { 128, 256, 512 };
    using RoomDeviceBuffer::desiredSize;
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };

    // Xrun increase behavior stays intact
    check(desiredSize(sizes, 512, 2000, 2000, 1000, true) == 512,
          "An xrun on the maximum buffer prevents an immediate decrease");
    check(desiredSize(sizes, 512, 180000, 100, 1000, true) == 512,
          "A new xrun restarts the quiet period");
    check(desiredSize(sizes, 512, 120000, 120000, 1000, true) == 256,
          "After sustained stability, probe one step below the maximum");
    check(desiredSize(sizes, 256, 2000, 2000, 1000, true) == 512,
          "An underrun still grows the buffer when possible");
    check(desiredSize(sizes, 256, 1999, 1999, 1000, true) == 256,
          "An underrun does not grow the buffer before 2s of operation");

    // Initial probe: jumps straight to the safe 128-sample baseline, never lower
    check(desiredSize(sizes, 512, 1000, 1000, 1000, false) == 128,
          "A clean initial observation still probes the low-latency baseline");
    check(desiredSize(sizes, 256, 1000, 1000, 1000, false) == 128,
          "The initial probe from 256 also lands on 128");
    check(desiredSize(sizes, 512, 999, 999, 1000, false) == 512,
          "The initial probe waits for the full probe delay");
    check(desiredSize(noTinySizes, 512, 1000, 1000, 1000, false) == 128,
          "The initial probe lands on 128 even when 64 is unavailable");

    // Two-stage step-down: after the initial probe, sustained clean stability
    // steps down one size at a time, reaching 64 samples
    check(desiredSize(sizes, 128, 30000, 30000, 30000, false) == 64,
          "Sustained clean stability steps 128 down to 64");
    check(desiredSize(sizes, 256, 30000, 30000, 30000, false) == 128,
          "Later probing steps down one size at a time (256 to 128, not 64)");
    check(desiredSize(sizes, 64, 30000, 30000, 30000, false) == 64,
          "Probing never goes below 64 samples");
    check(desiredSize(noTinySizes, 128, 30000, 30000, 30000, false) == 128,
          "Probing respects devices without a 64-sample size");
    check(desiredSize(sizes, 128, 29999, 29999, 30000, false) == 128,
          "Stepping down to 64 requires the probe delay to fully elapse");
    check(desiredSize(sizes, 128, 1000, 1000, 1000, false) == 64,
          "An initial probe already at 128 may step down to 64");

    return ok ? 0 : 1;
}
