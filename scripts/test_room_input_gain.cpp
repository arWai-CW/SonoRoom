#include "../Source/RoomInputGain.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

namespace
{
bool near(float a, float b, float eps = 1e-4f)
{
    return std::abs(a - b) <= eps;
}
} // namespace

int main()
{
    using roominput::ChannelGainController;
    using roominput::maxChannels;

    // 1. Defaults, clamping, NaN/Inf rejection, out-of-bounds safety
    {
        ChannelGainController ctl;
        for (int ch = 0; ch < maxChannels; ++ch) {
            assert(near(ctl.getGain(ch), 1.0f));
            assert(near(ctl.lastGain[static_cast<size_t>(ch)], 1.0f));
        }

        ctl.setGain(0, 2.5f);
        assert(near(ctl.getGain(0), 2.5f));

        ctl.setGain(0, -1.0f);
        assert(near(ctl.getGain(0), ChannelGainController::minGain));

        ctl.setGain(0, 100.0f);
        assert(near(ctl.getGain(0), ChannelGainController::maxGain));

        ctl.setGain(0, std::numeric_limits<float>::quiet_NaN());
        assert(near(ctl.getGain(0), ChannelGainController::defaultGain));

        ctl.setGain(0, std::numeric_limits<float>::infinity());
        assert(near(ctl.getGain(0), ChannelGainController::defaultGain));

        // Out-of-bounds indices are ignored
        ctl.setGain(-1, 2.0f);
        ctl.setGain(maxChannels, 2.0f);
        assert(near(ctl.getGain(-1), 1.0f));
        assert(near(ctl.getGain(maxChannels), 1.0f));
    }

    // 2. Smooth per-channel linear gain ramping and steady-state gain
    {
        ChannelGainController ctl;
        constexpr int n = 8;
        float ch0[n];
        float ch1[n];
        for (int i = 0; i < n; ++i) {
            ch0[i] = 0.5f;
            ch1[i] = 0.5f;
        }
        float* ptrs[2] = {ch0, ch1};

        // Default unity: untouched
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            assert(near(ch0[i], 0.5f));
            assert(near(ch1[i], 0.5f));
        }

        // Ramp ch0 from 1.0 -> 2.0 while ch1 stays at 1.0
        ctl.setGain(0, 2.0f);
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            const float expectedGain = 1.0f + (2.0f - 1.0f) / float(n) * float(i);
            assert(near(ch0[i], 0.5f * expectedGain));
            assert(near(ch1[i], 0.5f));
        }
        assert(near(ctl.lastGain[0], 2.0f));

        // Steady-state ch0 at 2.0
        for (int i = 0; i < n; ++i)
            ch0[i] = 0.25f;
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i)
            assert(near(ch0[i], 0.5f));

        // Zero gain silences smoothly then stays silent
        ctl.setGain(1, 0.0f);
        for (int i = 0; i < n; ++i)
            ch1[i] = 1.0f;
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i) {
            const float expectedGain = 1.0f + (0.0f - 1.0f) / float(n) * float(i);
            assert(near(ch1[i], expectedGain));
        }
        for (int i = 0; i < n; ++i)
            ch1[i] = 0.8f;
        ctl.applyToBlock(ptrs, 2, n);
        for (int i = 0; i < n; ++i)
            assert(ch1[i] == 0.0f);
    }

    // 3. Serialization and deserialization round-trip
    {
        ChannelGainController a;
        assert(a.serialize().empty()); // all defaults -> empty string

        a.setGain(0, 1.5f);
        a.setGain(2, 0.25f);
        a.setGain(3, 3.25f);
        const std::string saved = a.serialize();
        assert(!saved.empty());

        ChannelGainController b;
        b.deserialize(saved);
        assert(near(b.getGain(0), 1.5f));
        assert(near(b.getGain(1), 1.0f));
        assert(near(b.getGain(2), 0.25f));
        assert(near(b.getGain(3), 3.25f));
        assert(near(b.getGain(4), 1.0f));

        // resetRamps syncs lastGain to targetGain
        b.resetRamps();
        assert(near(b.lastGain[0], 1.5f));
        assert(near(b.lastGain[2], 0.25f));

        // Empty deserialize resets all to 1.0
        b.deserialize("");
        for (int ch = 0; ch < 8; ++ch)
            assert(near(b.getGain(ch), 1.0f));
    }

    std::cout << "Per-input channel gain controller passes clamping, ramp, and persistence tests.\n";
}
