// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: pure C++17 state & routing helpers for multi-bus Shared Aux Sends.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

namespace roomsharedaux
{

inline constexpr int kNumAuxBuses = 2;
inline constexpr int kAuxReverb = 0; // Aux 1: Shared Reverb (backward compatible)
inline constexpr int kAuxDelay = 1;  // Aux 2: Shared Delay / Glue Bus

inline constexpr const char* kDefaultAux1Label = "REV";
inline constexpr const char* kDefaultAux2Label = "AUX 2";
inline constexpr std::size_t kMaxLabelLength = 16;

inline constexpr float kMinSendGain = 0.0f;
inline constexpr float kMaxSendGain = 2.0f; // +6 dB
inline constexpr float kMinReturnGain = 0.0f;
inline constexpr float kMaxReturnGain = 2.0f; // +6 dB
inline constexpr float kSilenceThreshold = 1e-5f;

constexpr int clampBusIndex(int index) noexcept
{
    return std::clamp(index, 0, kNumAuxBuses - 1);
}

inline float clampSendGain(float gain) noexcept
{
    if (!std::isfinite(gain))
        return 0.0f;
    return std::clamp(gain, kMinSendGain, kMaxSendGain);
}

inline float clampReturnGain(float gain) noexcept
{
    if (!std::isfinite(gain))
        return 1.0f;
    return std::clamp(gain, kMinReturnGain, kMaxReturnGain);
}

constexpr const char* defaultLabelForBus(int busIndex) noexcept
{
    return (busIndex == kAuxDelay) ? kDefaultAux2Label : kDefaultAux1Label;
}

inline std::string sanitizeLabel(std::string_view raw, std::string_view fallback)
{
    std::string cleaned;
    cleaned.reserve(std::min(raw.size(), kMaxLabelLength));

    for (unsigned char ch : raw) {
        if (ch < 0x20 || ch == 0x7f)
            continue;
        cleaned.push_back(static_cast<char>(ch));
    }

    const auto isSpace = [](unsigned char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    };

    while (!cleaned.empty() && isSpace(static_cast<unsigned char>(cleaned.front())))
        cleaned.erase(cleaned.begin());
    while (!cleaned.empty() && isSpace(static_cast<unsigned char>(cleaned.back())))
        cleaned.pop_back();

    if (cleaned.size() > kMaxLabelLength)
        cleaned.resize(kMaxLabelLength);

    while (!cleaned.empty() && isSpace(static_cast<unsigned char>(cleaned.back())))
        cleaned.pop_back();

    if (cleaned.empty())
        return std::string(fallback);
    return cleaned;
}

inline bool isSendActive(float sendGain) noexcept
{
    return clampSendGain(sendGain) > kSilenceThreshold;
}

struct BusRuntimeState
{
    bool bypassed = false;
    bool muted = false;
    bool soloed = false;
    bool hasPlugins = false;
    bool anySendActive = false;
    bool anySoloActive = false;
    float returnGain = 1.0f;
};

inline bool shouldProcessBus(const BusRuntimeState& state) noexcept
{
    return !state.bypassed && !state.muted && state.hasPlugins && state.anySendActive;
}

inline bool shouldOutputReturn(const BusRuntimeState& state) noexcept
{
    if (!shouldProcessBus(state))
        return false;
    if (clampReturnGain(state.returnGain) <= kSilenceThreshold)
        return false;
    if (state.anySoloActive && !state.soloed)
        return false;
    return true;
}

inline bool shouldOutputToMonitor(const BusRuntimeState& state, bool routeToMonitor) noexcept
{
    return routeToMonitor && shouldOutputReturn(state);
}

inline bool shouldOutputToStream(const BusRuntimeState& state, bool routeToStream) noexcept
{
    return routeToStream && shouldOutputReturn(state);
}

inline bool shouldRoutePeerToAux(bool recvAllow,
                                 bool recvActive,
                                 bool resetSafetyMuted,
                                 bool mainRecvMuted,
                                 float sendGain) noexcept
{
    return recvAllow && recvActive && !resetSafetyMuted && !mainRecvMuted && isSendActive(sendGain);
}

inline bool shouldRouteSelfToAux(bool sendMuted, float sendGain) noexcept
{
    return !sendMuted && isSendActive(sendGain);
}

inline float linearToPercent(float gain) noexcept
{
    return clampSendGain(gain) * 100.0f;
}

inline float percentToLinear(float pct) noexcept
{
    if (!std::isfinite(pct))
        return 0.0f;
    return clampSendGain(pct / 100.0f);
}

} // namespace roomsharedaux
