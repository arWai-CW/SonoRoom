#pragma once

#include <cmath>

namespace RoomCodecPolicy
{
    // Format indices match SonobusAudioProcessor::initFormats()
    constexpr int kOpus96Index  = 4;
    constexpr int kOpus128Index = 5;
    constexpr int kPcm16Index   = 8;

    struct Metrics
    {
        int currentFormatIndex = kOpus128Index;
        int activePeerCount = 1;
        double secondsSinceLastDrop = 0.0;
        double secondsSinceFormatChange = 0.0;
        float dropRatePerSec = 0.0f;
        float rttMs = 0.0f;
        float rttStdDevMs = 0.0f;
        bool automaticEnabled = true;
        bool allowPcmUpgrade = true;
    };

    inline int recommendedFormat(const Metrics& m) noexcept
    {
        if (!m.automaticEnabled)
            return m.currentFormatIndex;

        const bool finiteMetrics = std::isfinite(m.rttMs) && std::isfinite(m.rttStdDevMs)
            && std::isfinite(m.dropRatePerSec);
        if (!finiteMetrics)
            return kOpus128Index;

        // Chat mode (or any caller that opts out of PCM) never stays on or upgrades to PCM.
        if (!m.allowPcmUpgrade && m.currentFormatIndex >= kPcm16Index)
            return kOpus128Index;

        // 1. Immediate safety downgrade from PCM if link degrades or upload fan-out grows.
        if (m.currentFormatIndex >= kPcm16Index)
        {
            if (m.dropRatePerSec > 0.5f || m.rttMs > 45.0f || m.rttStdDevMs > 12.0f || m.activePeerCount > 4)
                return kOpus128Index;
            return m.currentFormatIndex;
        }

        // 2. Severe sustained loss on Opus 128+: step down to Opus 96 (still safe for bass/music).
        if (m.currentFormatIndex > kOpus96Index && m.dropRatePerSec > 3.0f && m.secondsSinceFormatChange >= 3.0)
            return kOpus96Index;

        // 3. Recovery from Opus 96 back to Opus 128 after clean stability.
        if (m.currentFormatIndex == kOpus96Index && m.dropRatePerSec == 0.0f
            && m.secondsSinceLastDrop >= 15.0 && m.secondsSinceFormatChange >= 10.0)
            return kOpus128Index;

        // 4. Per-peer lossless low-latency upgrade to PCM 16-bit on clean, fast links.
        if (m.allowPcmUpgrade
            && m.currentFormatIndex == kOpus128Index
            && m.activePeerCount <= 4
            && m.dropRatePerSec == 0.0f
            && m.secondsSinceLastDrop >= 12.0
            && m.secondsSinceFormatChange >= 12.0
            && m.rttMs > 0.0f && m.rttMs <= 30.0f
            && m.rttStdDevMs <= 4.0f)
            return kPcm16Index;

        return m.currentFormatIndex;
    }
}
