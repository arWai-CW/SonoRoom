#pragma once

#include <cstdint>

namespace RoomSessionMode
{
    enum class Mode : int { LowLatency = 0, Chat = 1 };

    struct Profile
    {
        Mode mode = Mode::LowLatency;
        float jitterBaselineMs = 0.0f;
        float jitterMaxAutoMs = 120.0f;
        float jitterFloorMaxAllowanceMs = 60.0f;
        bool enablePlayoutReserveDrain = true;
        bool enableAutoProbeDown = true;
        int32_t resendIntervalMs = 10;
        int32_t resendLimit = 5;
        int32_t resendMaxNumFrames = 16;
        int32_t resendBufferSizeMs = 1000;
        int opusMinPreferredBlockSize = 0;
        int opusApplicationType = 0; // 0 = RESTRICTED_LOWDELAY, 1 = AUDIO
        bool allowPcmUpgrade = true;
        int preferredChatCodecIndex = 5;
    };

    constexpr Profile profileFor(Mode mode) noexcept
    {
        Profile p;
        if (mode == Mode::Chat)
        {
            p.mode = Mode::Chat;
            p.jitterBaselineMs = 120.0f;
            p.jitterMaxAutoMs = 200.0f;
            p.jitterFloorMaxAllowanceMs = 100.0f;
            p.enablePlayoutReserveDrain = false;
            p.enableAutoProbeDown = false;
            p.resendIntervalMs = 25;
            p.resendLimit = 8;
            p.resendMaxNumFrames = 32;
            p.resendBufferSizeMs = 1000;
            p.opusMinPreferredBlockSize = 960;
            p.opusApplicationType = 1;
            p.allowPcmUpgrade = false;
            p.preferredChatCodecIndex = 5;
        }
        return p;
    }

    constexpr Mode modeFromInt(int v) noexcept
    {
        return v == static_cast<int>(Mode::Chat) ? Mode::Chat : Mode::LowLatency;
    }
}
