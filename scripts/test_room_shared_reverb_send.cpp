#include "../Source/RoomSharedReverbSend.h"

#include <cassert>
#include <initializer_list>

int main()
{
    static_assert(roomsharedreverb::hostMeterChannelCount(0) == 0);
    static_assert(roomsharedreverb::hostMeterChannelCount(1) == 1);
    static_assert(roomsharedreverb::hostMeterChannelCount(2) == 2);
    static_assert(roomsharedreverb::hostMeterChannelCount(65) == 65);
    static_assert(roomsharedreverb::hostMeterChannelCount(256) == 255);

    for (bool micMuted : { false, true }) {
        for (bool reverbMuted : { false, true }) {
            const roomsharedreverb::SendState hosting { true, micMuted, reverbMuted };
            assert(hosting.mixHostInput() == !micMuted);
            assert(hosting.sendWetAudio() == !reverbMuted);
            assert(hosting.sendToPeer(true, true, true) == !reverbMuted);
        }
    }

    const roomsharedreverb::SendState hostingWithMicMuted { true, true, false };
    assert(!hostingWithMicMuted.sendToPeer(false, true, true));
    assert(!hostingWithMicMuted.sendToPeer(true, false, true));
    assert(!hostingWithMicMuted.sendToPeer(true, true, false));

    const roomsharedreverb::SendState listening { false, false, false };
    assert(!listening.mixHostInput());
    assert(!listening.sendWetAudio());
    assert(!listening.sendToPeer(true, true, true));
}
