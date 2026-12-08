#pragma once

namespace roomsharedreverb
{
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
