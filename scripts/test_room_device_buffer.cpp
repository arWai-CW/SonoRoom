#include "../Source/RoomDeviceBuffer.h"
#include <array>
#include <iostream>

int main()
{
    const std::array<int, 4> sizes { 64, 128, 256, 512 };
    using RoomDeviceBuffer::desiredSize;
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };
    check(desiredSize(sizes, 512, 2000, 2000, 1000, true) == 512,
          "An xrun on the maximum buffer prevents an immediate decrease");
    check(desiredSize(sizes, 512, 180000, 100, 1000, true) == 512,
          "A new xrun restarts the quiet period");
    check(desiredSize(sizes, 512, 120000, 120000, 1000, true) == 256,
          "After sustained stability, probe one step below the maximum");
    check(desiredSize(sizes, 256, 2000, 2000, 1000, true) == 512,
          "An underrun still grows the buffer when possible");
    check(desiredSize(sizes, 512, 1000, 1000, 1000, false) == 128,
          "A clean initial observation still probes the low-latency baseline");
    return ok ? 0 : 1;
}
