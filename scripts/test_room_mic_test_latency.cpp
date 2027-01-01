// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomMicTestLatency.h"

#include <cmath>
#include <iostream>

int main()
{
    const auto approx = [](double a, double b) { return std::abs(a - b) < 1e-3; };
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    // 1. Invalid / zero sample rate returns unavailable.
    {
        const auto s = sonoroom::computeDriverLatency(0.0, 128, 64, 64, true);
        ok &= check(!s.available, "zero sample rate is unavailable");
        ok &= check(s.health == sonoroom::DriverLatencyHealth::Unknown, "zero sample rate health is Unknown");
    }

    // 2. Low latency (<= 15 ms -> Good): 128 buffer + 128 in + 128 out @ 48 kHz = 10.67 ms
    {
        const auto s = sonoroom::computeDriverLatency(48000.0, 128, 128, 128, true);
        ok &= check(s.available && s.driverReported, "driver-reported latency available");
        ok &= check(approx(s.bufferMs, 1000.0 * 128.0 / 48000.0), "bufferMs @ 48kHz/128");
        ok &= check(approx(s.inputMs, 1000.0 * 256.0 / 48000.0), "inputMs = buffer + input latency");
        ok &= check(approx(s.outputMs, 1000.0 * 256.0 / 48000.0), "outputMs = buffer + output latency");
        ok &= check(approx(s.roundTripMs, 1000.0 * 512.0 / 48000.0), "roundTripMs = input + output");
        ok &= check(s.health == sonoroom::DriverLatencyHealth::Good, "10.67 ms classified as Good (green)");
    }

    // 3. Exact boundary 15.0 ms -> Good; 15.1 ms -> Moderate; 30.0 ms -> Moderate; 30.1 ms -> High
    {
        ok &= check(sonoroom::classifyDriverLatencyHealth(15.0) == sonoroom::DriverLatencyHealth::Good,
                    "15.0 ms -> Good");
        ok &= check(sonoroom::classifyDriverLatencyHealth(15.1) == sonoroom::DriverLatencyHealth::Moderate,
                    "15.1 ms -> Moderate");
        ok &= check(sonoroom::classifyDriverLatencyHealth(30.0) == sonoroom::DriverLatencyHealth::Moderate,
                    "30.0 ms -> Moderate");
        ok &= check(sonoroom::classifyDriverLatencyHealth(30.1) == sonoroom::DriverLatencyHealth::High,
                    "30.1 ms -> High");
    }

    // 4. High latency (> 30 ms -> High): 512 buffer + 512 in + 512 out @ 48 kHz = 42.67 ms
    {
        const auto s = sonoroom::computeDriverLatency(48000.0, 512, 512, 512, true);
        ok &= check(s.available, "high latency available");
        ok &= check(s.health == sonoroom::DriverLatencyHealth::High, "42.67 ms classified as High (red)");
    }

    // 5. Degraded host-buffer mode (driverReported = false, input/output latency = 0)
    {
        const auto s = sonoroom::computeDriverLatency(48000.0, 256, 0, 0, false);
        ok &= check(s.available && !s.driverReported, "host buffer latency available and marked non-driver");
        ok &= check(approx(s.bufferMs, 1000.0 * 256.0 / 48000.0), "host bufferMs");
        ok &= check(approx(s.roundTripMs, 2.0 * s.bufferMs), "host est roundTripMs = 2 * bufferMs");
        ok &= check(s.health == sonoroom::DriverLatencyHealth::Good, "10.67 ms host buffer classified as Good");
    }

    // 6. Negative driver latencies are clamped to 0.
    {
        const auto s = sonoroom::computeDriverLatency(48000.0, 128, -32, -64, true);
        ok &= check(s.available, "negative latency clamped");
        ok &= check(approx(s.inputMs, s.bufferMs), "negative input latency clamped to 0");
        ok &= check(approx(s.outputMs, s.bufferMs), "negative output latency clamped to 0");
    }

    return ok ? 0 : 1;
}
