#include "../Source/RoomAudioBufferCapacity.h"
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
    static_assert(roomsharedreverb::localWetOutputGain(true, 0.5f) == 0.5f);
    static_assert(roomsharedreverb::localWetOutputGain(false, 0.5f) == 0.0f);
    static_assert(roomsharedreverb::localWetOutputGain(true, 1.5f) == 1.0f);
    static_assert(roomsharedreverb::localWetOutputGain(true, -0.2f) == 0.0f);

    for (bool micMuted : { false, true }) {
        for (bool reverbMuted : { false, true }) {
            const roomsharedreverb::SendState hosting { true, micMuted, reverbMuted };
            assert(hosting.mixHostInput() == !micMuted);
            assert(hosting.processPlugin());
            assert(hosting.sendWetAudio() == !reverbMuted);
            assert(hosting.sendToPeer(true, true, true) == !reverbMuted);

            const roomsharedreverb::SendState bypassed { true, micMuted, reverbMuted, true };
            assert(bypassed.mixHostInput() == !micMuted);
            assert(!bypassed.processPlugin());
            assert(!bypassed.sendWetAudio());
            assert(!bypassed.sendToPeer(true, true, true));

            const roomsharedreverb::SendState active { true, micMuted, reverbMuted, false };
            assert(active.processPlugin());
            assert(active.sendWetAudio() == !reverbMuted);
            assert(active.sendToPeer(true, true, true) == !reverbMuted);
        }
    }

    const roomsharedreverb::SendState hostingWithMicMuted { true, true, false };
    assert(!hostingWithMicMuted.sendToPeer(false, true, true));
    assert(!hostingWithMicMuted.sendToPeer(true, false, true));
    assert(!hostingWithMicMuted.sendToPeer(true, true, false));

    const roomsharedreverb::SendState listening { false, false, false };
    assert(!listening.mixHostInput());
    assert(!listening.processPlugin());
    assert(!listening.sendWetAudio());
    assert(!listening.sendToPeer(true, true, true));

    // Solo-room hosting (zero peers): the host's own input must still feed the
    // reverb plugin, the wet must still be sent/processed, and the local wet
    // output gain must follow ONLY the hear toggle and the wet level — never
    // any peer count or remote-sink readiness state.
    const roomsharedreverb::SendState soloHost { true, false, false };
    assert(soloHost.mixHostInput());       // host mic feeds the plugin even with 0 peers
    assert(soloHost.sendWetAudio());       // plugin wet chain runs even with 0 peers
    assert(!soloHost.sendToPeer(false, false, false)); // no peers -> nothing sent anywhere
    // hear on: full wet level reaches local output in a solo room
    for (const float lvl : { 0.0f, 0.25f, 0.5f, 1.0f })
        assert(roomsharedreverb::localWetOutputGain(true, lvl) == lvl);
    // hear off: local wet output fully muted in a solo room
    for (const float lvl : { 0.0f, 0.25f, 0.5f, 1.0f })
        assert(roomsharedreverb::localWetOutputGain(false, lvl) == 0.0f);

    // Regression test: sharedReverbBuffer is consumed on the audio thread behind
    // roomaudio::fits() gates and is never allowed to allocate there. ensureBuffers()
    // MUST pre-size it; a 0x0 buffer (the regression) must report resize-needed for
    // any block size, and once sized it must never require a resize again for the
    // same or smaller blocks. Before this fix the buffer was never sized anywhere,
    // fits(sharedReverbBuffer, 2) always failed, and the entire chain — host send
    // meter, plugin processing, wet send meter, local wet output — was skipped.
    static_assert(roomaudio::needsSharedReverbResize(0, 0, 2, 512),
                  "unsized shared reverb buffer must require resize");
    static_assert(roomaudio::needsSharedReverbResize(2, 0, 2, 512),
                  "zero-length shared reverb buffer must require resize");
    static_assert(roomaudio::needsSharedReverbResize(0, 512, 2, 512),
                  "zero-channel shared reverb buffer must require resize");
    static_assert(roomaudio::needsSharedReverbResize(1, 512, 2, 512),
                  "mono shared reverb buffer must require resize (needs stereo)");
    static_assert(roomaudio::needsSharedReverbResize(2, 256, 2, 512),
                  "too-short shared reverb buffer must require resize");
    static_assert(!roomaudio::needsSharedReverbResize(2, 512, 2, 512),
                  "exactly-sized buffer must not require resize");
    static_assert(!roomaudio::needsSharedReverbResize(2, 2048, 2, 512),
                  "oversized buffer must not require resize");

    // Pre-fader / post-fader resolution: global default + per-peer override.
    using roomsharedreverb::SendTapMode;
    static_assert(!roomsharedreverb::isEffectivePreFader(false, SendTapMode::inherit));
    static_assert(roomsharedreverb::isEffectivePreFader(true, SendTapMode::inherit));
    static_assert(roomsharedreverb::isEffectivePreFader(false, SendTapMode::preFader));
    static_assert(roomsharedreverb::isEffectivePreFader(true, SendTapMode::preFader));
    static_assert(!roomsharedreverb::isEffectivePreFader(false, SendTapMode::postFader));
    static_assert(!roomsharedreverb::isEffectivePreFader(true, SendTapMode::postFader));

    // Clicking a peer's Pre-Fader toggle overrides when differing from global,
    // and collapses cleanly back to inherit when matching global again.
    static_assert(roomsharedreverb::tapModeForTarget(false, true) == SendTapMode::preFader);
    static_assert(roomsharedreverb::tapModeForTarget(false, false) == SendTapMode::inherit);
    static_assert(roomsharedreverb::tapModeForTarget(true, false) == SendTapMode::postFader);
    static_assert(roomsharedreverb::tapModeForTarget(true, true) == SendTapMode::inherit);
    static_assert(roomsharedreverb::nextPeerTapMode(false, SendTapMode::inherit) == SendTapMode::preFader);
    static_assert(roomsharedreverb::nextPeerTapMode(false, SendTapMode::preFader) == SendTapMode::inherit);
    static_assert(roomsharedreverb::nextPeerTapMode(true, SendTapMode::inherit) == SendTapMode::postFader);
    static_assert(roomsharedreverb::nextPeerTapMode(true, SendTapMode::postFader) == SendTapMode::inherit);

    // Pre-fader and post-fader mixing gates: mutually exclusive, and mute
    // (!recvAllow, !recvActive, resetSafetyMuted, mainRecvMuted) always blocks both.
    static_assert(roomsharedreverb::shouldMixPeerPreFader(true, true, true, true, false, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPostFader(true, true, true, true, false, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, true, true, true, false, false, false));
    static_assert(roomsharedreverb::shouldMixPeerPostFader(true, true, true, true, false, false, false));
    // Muted peer (recvAllow == false or recvActive == false or safety/main muted) never feeds reverb.
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, true, false, true, false, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, true, true, false, false, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, true, true, true, true, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, true, true, true, false, true, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(false, true, true, true, false, false, true));
    static_assert(!roomsharedreverb::shouldMixPeerPreFader(true, false, true, true, false, false, true));
}
