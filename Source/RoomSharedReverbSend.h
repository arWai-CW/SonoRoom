#pragma once

#include <algorithm>

namespace roomsharedreverb
{
constexpr int maxAooSendChannels = 255;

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

    constexpr bool mixHostInput() const { return hosting && !micMuted; }
    constexpr bool sendWetAudio() const { return hosting && !reverbMuted; }

    constexpr bool sendToPeer(bool sinkReady, bool peerSendAllowed, bool peerSupportsReverb) const
    {
        return sendWetAudio() && sinkReady && peerSendAllowed && peerSupportsReverb;
    }
};
}
