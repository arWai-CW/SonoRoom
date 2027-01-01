// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <algorithm>
#include <cmath>

namespace sonoroom
{

enum class DriverLatencyHealth {
    Unknown = 0,
    Good,     // <= 15 ms
    Moderate, // <= 30 ms
    High      // > 30 ms
};

struct DriverLatencySummary {
    bool available = false;
    bool driverReported = false;
    double sampleRate = 0.0;
    int bufferSizeSamples = 0;
    double bufferMs = 0.0;
    double inputMs = 0.0;
    double outputMs = 0.0;
    double roundTripMs = 0.0;
    DriverLatencyHealth health = DriverLatencyHealth::Unknown;
};

constexpr double kGoodLatencyThresholdMs = 15.0;
constexpr double kModerateLatencyThresholdMs = 30.0;

inline DriverLatencyHealth classifyDriverLatencyHealth(double roundTripMs) noexcept
{
    if (!std::isfinite(roundTripMs) || roundTripMs <= 0.0)
        return DriverLatencyHealth::Unknown;
    if (roundTripMs <= kGoodLatencyThresholdMs)
        return DriverLatencyHealth::Good;
    if (roundTripMs <= kModerateLatencyThresholdMs)
        return DriverLatencyHealth::Moderate;
    return DriverLatencyHealth::High;
}

// Computes local round-trip latency from JUCE AudioIODevice driver-reported values
// (or host block size / sample rate when running without a standalone AudioDeviceManager).
// Matches SonoStandaloneFilterWindow::audioDeviceAboutToStart and
// SonobusAudioProcessor's inlat/outlat reporting:
//   inputMs  = blockMs + driverInputLatencyMs
//   outputMs = blockMs + driverOutputLatencyMs
//   roundTripMs = inputMs + outputMs
inline DriverLatencySummary computeDriverLatency(double sampleRate, int bufferSizeSamples, int inputLatencySamples,
                                                 int outputLatencySamples, bool driverReported) noexcept
{
    DriverLatencySummary summary;
    summary.driverReported = driverReported;
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0)
        return summary;

    const int safeBuffer = std::max(0, bufferSizeSamples);
    const int safeInput = std::max(0, inputLatencySamples);
    const int safeOutput = std::max(0, outputLatencySamples);
    if (safeBuffer == 0 && safeInput == 0 && safeOutput == 0)
        return summary;

    summary.available = true;
    summary.sampleRate = sampleRate;
    summary.bufferSizeSamples = safeBuffer;
    summary.bufferMs = 1000.0 * static_cast<double>(safeBuffer) / sampleRate;
    summary.inputMs = summary.bufferMs + 1000.0 * static_cast<double>(safeInput) / sampleRate;
    summary.outputMs = summary.bufferMs + 1000.0 * static_cast<double>(safeOutput) / sampleRate;
    summary.roundTripMs = summary.inputMs + summary.outputMs;
    summary.health = classifyDriverLatencyHealth(summary.roundTripMs);
    return summary;
}

} // namespace sonoroom
