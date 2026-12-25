#pragma once

#include <algorithm>
#include <cstdint>

namespace roomsharedreverb
{
constexpr int maxAooSendChannels = 255;

enum class SendTapMode : uint8_t
{
    inherit = 0,
    postFader = 1,
    preFader = 2,
};

constexpr bool isEffectivePreFader(bool globalPreFader, SendTapMode peerOverride)
{
    switch (peerOverride) {
        case SendTapMode::preFader:  return true;
        case SendTapMode::postFader: return false;
        case SendTapMode::inherit:
        default:                     return globalPreFader;
    }
}

constexpr SendTapMode tapModeForTarget(bool globalPreFader, bool wantPreFader)
{
    if (wantPreFader == globalPreFader)
        return SendTapMode::inherit;
    return wantPreFader ? SendTapMode::preFader : SendTapMode::postFader;
}

constexpr SendTapMode nextPeerTapMode(bool globalPreFader, SendTapMode current)
{
    return tapModeForTarget(globalPreFader, !isEffectivePreFader(globalPreFader, current));
}

constexpr bool shouldMixPeerToSharedReverb(bool hosting, bool sameRoom, bool recvAllow,
                                           bool recvActive, bool resetSafetyMuted, bool mainRecvMuted)
{
    return hosting && sameRoom && recvAllow && recvActive && !resetSafetyMuted && !mainRecvMuted;
}

constexpr bool shouldMixPeerPreFader(bool hosting, bool sameRoom, bool recvAllow, bool recvActive,
                                     bool resetSafetyMuted, bool mainRecvMuted, bool effectivePreFader)
{
    return shouldMixPeerToSharedReverb(hosting, sameRoom, recvAllow, recvActive, resetSafetyMuted, mainRecvMuted)
        && effectivePreFader;
}

constexpr bool shouldMixPeerPostFader(bool hosting, bool sameRoom, bool recvAllow, bool recvActive,
                                      bool resetSafetyMuted, bool mainRecvMuted, bool effectivePreFader)
{
    return shouldMixPeerToSharedReverb(hosting, sameRoom, recvAllow, recvActive, resetSafetyMuted, mainRecvMuted)
        && !effectivePreFader;
}

constexpr int hostMeterChannelCount(int sendChannels)
{
    return std::clamp(sendChannels, 0, maxAooSendChannels);
}

constexpr float localWetOutputGain(bool hearEnabled, float level)
{
    return hearEnabled ? std::clamp(level, 0.0f, 1.0f) : 0.0f;
}

struct SendState
{
    bool hosting;
    bool micMuted;
    bool reverbMuted;
    bool pluginBypassed = false;

    constexpr bool mixHostInput() const { return hosting && !micMuted; }
    constexpr bool processPlugin() const { return hosting && !pluginBypassed; }
    constexpr bool sendWetAudio() const { return hosting && !reverbMuted && !pluginBypassed; }

    constexpr bool sendToPeer(bool sinkReady, bool peerSendAllowed, bool peerSupportsReverb) const
    {
        return sendWetAudio() && sinkReady && peerSendAllowed && peerSupportsReverb;
    }
};
}
