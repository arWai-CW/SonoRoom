#include "../Source/RoomInputMute.h"

#include <cassert>
#include <cmath>
#include <iostream>

namespace
{
bool near(float a, float b, float eps = 1e-4f)
{
    return std::abs(a - b) <= eps;
}
} // namespace

int main()
{
    using roominput::ChannelMuteController;
    using roominput::maxChannels;

    // Default state and basic UI-thread toggles
    {
        ChannelMuteController ctl;
        assert(ctl.getMuteMask() == 0);
        for (int ch = 0; ch < maxChannels; ++ch) {
            assert(!ctl.isMuted(ch));
            assert(near(ctl.lastGain[ch], 1.0f));
        }
        ctl.setMuted(0, true);
        ctl.setMuted(3, true);
        assert(ctl.isMuted(0));
        assert(ctl.isMuted(3));
        assert(!ctl.isMuted(1));
        assert(ctl.getMuteMask() == ((uint64_t { 1 } << 0) | (uint64_t { 1 } << 3)));
        ctl.toggleMuted(0);
        assert(!ctl.isMuted(0) && ctl.isMuted(3));
        ctl.toggleMuted(0);
        assert(ctl.isMuted(0));
        ctl.unmuteAll();
        assert(ctl.getMuteMask() == 0);
        assert(!ctl.isMuted(0) && !ctl.isMuted(3));

        // out-of-bounds indices are ignored
        ctl.setMuted(-1, true);
        ctl.setMuted(maxChannels, true);
        ctl.setMuted(1000, true);
        ctl.toggleMuted(-5);
        ctl.toggleMuted(maxChannels + 7);
        assert(ctl.getMuteMask() == 0);
        assert(!ctl.isMuted(-1));
        assert(!ctl.isMuted(maxChannels));

        ctl.setMuteMask(0x1234ULL);
        assert(ctl.getMuteMask() == 0x1234ULL);
    }

    // Solo / exclusive switching on 2 channels: Ch0 -> Ch1 -> all
    {
        ChannelMuteController ctl;
        assert(!ctl.isOnlyUnmuted(0, 2));
        assert(!ctl.isOnlyUnmuted(1, 2));

        ctl.toggleOnlyChannel(0, 2);
        assert(ctl.isOnlyUnmuted(0, 2));
        assert(!ctl.isOnlyUnmuted(1, 2));
        assert(ctl.countActive(2) == 1);
        assert(ctl.anyMuted(2));
        assert(!ctl.isMuted(0) && ctl.isMuted(1));

        ctl.toggleOnlyChannel(1, 2);
        assert(ctl.isOnlyUnmuted(1, 2));
        assert(!ctl.isOnlyUnmuted(0, 2));
        assert(ctl.isMuted(0) && !ctl.isMuted(1));

        ctl.toggleOnlyChannel(1, 2);
        assert(!ctl.isOnlyUnmuted(1, 2));
        assert(ctl.getMuteMask() == 0);
        assert(ctl.countActive(2) == 2);
        assert(!ctl.anyMuted(2));

        // invalid channels / counts are ignored
        ctl.toggleOnlyChannel(-1, 2);
        ctl.toggleOnlyChannel(2, 2);
        ctl.toggleOnlyChannel(0, 1);
        assert(ctl.getMuteMask() == 0);
        assert(!ctl.isOnlyUnmuted(0, 1));
    }

    // 4-channel switch and restore
    {
        ChannelMuteController ctl;
        ctl.toggleOnlyChannel(2, 4);
        assert(ctl.isOnlyUnmuted(2, 4));
        assert(ctl.countActive(4) == 1);
        assert(!ctl.isMuted(2));
        assert(ctl.isMuted(0) && ctl.isMuted(1) && ctl.isMuted(3));
        // higher bits are preserved by the CAS mask update
        assert((ctl.getMuteMask() & ~((uint64_t { 1 } << 4) - 1ULL)) == 0);

        ctl.toggleOnlyChannel(0, 4);
        assert(ctl.isOnlyUnmuted(0, 4));
        assert(!ctl.isMuted(0));
        assert(ctl.isMuted(1) && ctl.isMuted(2) && ctl.isMuted(3));

        ctl.toggleOnlyChannel(0, 4);
        assert(ctl.getMuteMask() == 0);
        assert(ctl.countActive(4) == 4);

        // bits above activeCount are not disturbed
        ctl.setMuteMask(uint64_t { 1 } << 10);
        ctl.toggleOnlyChannel(1, 4);
        assert(ctl.isOnlyUnmuted(1, 4));
        assert((ctl.getMuteMask() & (uint64_t { 1 } << 10)) != 0);
        ctl.toggleOnlyChannel(1, 4);
        assert((ctl.getMuteMask() & ((uint64_t { 1 } << 4) - 1ULL)) == 0);
        assert((ctl.getMuteMask() & (uint64_t { 1 } << 10)) != 0);
    }

    // Partial mute -> solo -> restore
    {
        ChannelMuteController ctl;
        ctl.setMuted(1, true);
        ctl.setMuted(3, true);
        assert(ctl.countActive(4) == 2);
        assert(!ctl.isOnlyUnmuted(0, 4));
        ctl.toggleOnlyChannel(0, 4);
        assert(ctl.isOnlyUnmuted(0, 4));
        ctl.toggleOnlyChannel(0, 4);
        assert(ctl.countActive(4) == 4);
        assert(ctl.getMuteMask() == 0);
    }

    // clearAbove behaviour
    {
        ChannelMuteController ctl;
        ctl.setMuteMask(0b1111ULL);
        ctl.clearAbove(2);
        assert(ctl.getMuteMask() == 0b0011ULL);
        ctl.clearAbove(1);
        assert(ctl.getMuteMask() == 0);
        ctl.setMuteMask(0xffffULL);
        ctl.clearAbove(0);
        assert(ctl.getMuteMask() == 0);
        ctl.setMuteMask(0xffULL);
        ctl.clearAbove(maxChannels);
        assert(ctl.getMuteMask() == 0xffULL);
    }

    // resetRamps reflects current mute mask
    {
        ChannelMuteController ctl;
        ctl.setMuted(1, true);
        ctl.setMuted(3, true);
        ctl.setMuted(5, true);
        ctl.resetRamps(4);
        assert(near(ctl.lastGain[0], 1.0f));
        assert(near(ctl.lastGain[1], 0.0f));
        assert(near(ctl.lastGain[2], 1.0f));
        assert(near(ctl.lastGain[3], 0.0f));
        assert(near(ctl.lastGain[4], 1.0f)); // beyond activeCount stays open
        assert(near(ctl.lastGain[5], 1.0f)); // stale mute bit beyond activeCount ignored
        // single-input reset ignores stale mute bits
        ctl.resetRamps(1);
        for (int ch = 0; ch < maxChannels; ++ch)
            assert(near(ctl.lastGain[ch], 1.0f));
    }

    // applyToBlock: per-channel smooth ramp to 0, steady 0 silence,
    // unmuted untouched, ramp back to 1
    {
        ChannelMuteController ctl;
        constexpr int n = 8;
        float ch0[n], ch1[n];
        for (int i = 0; i < n; ++i) {
            ch0[i] = 1.0f;
            ch1[i] = 1.0f;
        }
        float* ptrs[2] = { ch0, ch1 };

        // all unmuted: no-op
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            assert(near(ch0[i], 1.0f));
            assert(near(ch1[i], 1.0f));
        }

        // mute channel 1: linear ramp from 1 to 0 over the block
        ctl.setMuted(1, true);
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            assert(near(ch0[i], 1.0f)); // unmuted channel untouched
            const float expected = 1.0f + (0.0f - 1.0f) / float(n) * float(i);
            assert(near(ch1[i], expected));
        }
        assert(near(ctl.lastGain[1], 0.0f));

        // steady muted: hard silence
        for (int i = 0; i < n; ++i)
            ch1[i] = 0.5f;
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i)
            assert(ch1[i] == 0.0f);

        // unmute channel 1: linear ramp back to 1
        ctl.setMuted(1, false);
        for (int i = 0; i < n; ++i)
            ch1[i] = 1.0f;
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            const float expected = 0.0f + (1.0f - 0.0f) / float(n) * float(i);
            assert(near(ch1[i], expected));
        }
        assert(near(ctl.lastGain[1], 1.0f));

        // null channels and invalid arguments are safe
        ctl.applyToBlock(nullptr, 2, n);
        ctl.applyToBlock(ptrs, 0, n);
        ctl.applyToBlock(ptrs, 2, 0);
        float* withNull[2] = { nullptr, ch1 };
        ctl.setMuted(0, true);
        ctl.applyToBlock(withNull, 2, n);
        assert(near(ctl.lastGain[0], 0.0f));
    }

    // Single-input safety bypass: channel 0 stays unmuted even if bit 0 is set
    {
        ChannelMuteController ctl;
        ctl.setMuted(0, true);
        ctl.resetRamps(1);
        assert(near(ctl.lastGain[0], 1.0f));

        constexpr int n = 4;
        float ch0[n] = { 1.0f, 1.0f, 1.0f, 1.0f };
        float* ptrs[1] = { ch0 };
        ctl.applyToBlock(ptrs, 1, n);
        for (int i = 0; i < n; ++i)
            assert(near(ch0[i], 1.0f));

        // a stale ramp state also recovers to full gain
        ctl.lastGain[0] = 0.0f;
        ctl.applyToBlock(ptrs, 1, n);
        for (int i = 0; i < n; ++i)
            assert(near(ch0[i], float(i) / float(n)));
        assert(near(ctl.lastGain[0], 1.0f));

        // anyMuted is false for a single active channel
        assert(!ctl.anyMuted(1));
        assert(ctl.anyMuted(2));
    }

    std::cout << "Per-input channel mute controller passes UI, solo, ramp and safety tests.\n";
}
