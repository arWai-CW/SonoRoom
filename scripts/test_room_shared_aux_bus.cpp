#include "../Source/RoomSharedAuxBus.h"

#include <cassert>
#include <cmath>
#include <limits>
#include <string>

int main()
{
    using namespace roomsharedaux;

    // Bus indexing and default labels
    static_assert(clampBusIndex(-1) == kAuxReverb);
    static_assert(clampBusIndex(0) == kAuxReverb);
    static_assert(clampBusIndex(1) == kAuxDelay);
    static_assert(clampBusIndex(9) == kAuxDelay);
    assert(std::string(defaultLabelForBus(kAuxReverb)) == "REV");
    assert(std::string(defaultLabelForBus(kAuxDelay)) == "AUX 2");

    // Gain clamping (including NaN / Inf)
    assert(clampSendGain(-0.5f) == 0.0f);
    assert(clampSendGain(0.75f) == 0.75f);
    assert(clampSendGain(5.0f) == kMaxSendGain);
    assert(clampSendGain(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    assert(clampSendGain(std::numeric_limits<float>::infinity()) == 0.0f);

    assert(clampReturnGain(-1.0f) == 0.0f);
    assert(clampReturnGain(1.25f) == 1.25f);
    assert(clampReturnGain(3.0f) == kMaxReturnGain);
    assert(clampReturnGain(std::numeric_limits<float>::quiet_NaN()) == 1.0f);

    // Percent conversion round-trip
    assert(std::fabs(linearToPercent(0.5f) - 50.0f) < 1e-4f);
    assert(std::fabs(percentToLinear(125.0f) - 1.25f) < 1e-4f);
    assert(percentToLinear(std::numeric_limits<float>::quiet_NaN()) == 0.0f);

    // Label sanitization
    assert(sanitizeLabel("", "AUX 2") == "AUX 2");
    assert(sanitizeLabel("   \t\n  ", "AUX 2") == "AUX 2");
    assert(sanitizeLabel("  Glue Bus  ", "AUX 2") == "Glue Bus");
    assert(sanitizeLabel("Delay\x07\x1b", "AUX 2") == "Delay");
    assert(sanitizeLabel("0123456789ABCDEFGH", "AUX 2") == "0123456789ABCDEF");
    assert(sanitizeLabel("0123456789ABCDE   ", "AUX 2") == "0123456789ABCDE");

    // Send activity threshold
    assert(!isSendActive(0.0f));
    assert(!isSendActive(1e-6f));
    assert(isSendActive(0.01f));
    assert(isSendActive(1.0f));

    // Bus processing gating (fast-path skip checks)
    BusRuntimeState s {};
    s.hasPlugins = true;
    s.anySendActive = true;
    s.returnGain = 0.8f;
    assert(shouldProcessBus(s));
    assert(shouldOutputToMonitor(s, true));
    assert(!shouldOutputToMonitor(s, false));
    assert(shouldOutputToStream(s, true));
    assert(!shouldOutputToStream(s, false));

    // Bypassed skips
    {
        auto b = s;
        b.bypassed = true;
        assert(!shouldProcessBus(b));
        assert(!shouldOutputToMonitor(b, true));
        assert(!shouldOutputToStream(b, true));
    }
    // Muted skips
    {
        auto m = s;
        m.muted = true;
        assert(!shouldProcessBus(m));
        assert(!shouldOutputReturn(m));
    }
    // Empty rack skips
    {
        auto e = s;
        e.hasPlugins = false;
        assert(!shouldProcessBus(e));
        assert(!shouldOutputReturn(e));
    }
    // Zero sends skip
    {
        auto z = s;
        z.anySendActive = false;
        assert(!shouldProcessBus(z));
        assert(!shouldOutputReturn(z));
    }
    // Zero return gain processes nothing to outputs
    {
        auto r = s;
        r.returnGain = 0.0f;
        assert(shouldProcessBus(r));
        assert(!shouldOutputToMonitor(r, true));
        assert(!shouldOutputToStream(r, true));
    }
    // Solo gating
    {
        auto so = s;
        so.anySoloActive = true;
        so.soloed = false;
        assert(!shouldOutputToMonitor(so, true));
        so.soloed = true;
        assert(shouldOutputToMonitor(so, true));
        assert(shouldOutputToStream(so, true));
    }

    // Peer / self routing gating
    assert(shouldRoutePeerToAux(true, true, false, false, 0.5f));
    assert(!shouldRoutePeerToAux(false, true, false, false, 0.5f));
    assert(!shouldRoutePeerToAux(true, false, false, false, 0.5f));
    assert(!shouldRoutePeerToAux(true, true, true, false, 0.5f));
    assert(!shouldRoutePeerToAux(true, true, false, true, 0.5f));
    assert(!shouldRoutePeerToAux(true, true, false, false, 0.0f));

    assert(shouldRouteSelfToAux(false, 0.25f));
    assert(!shouldRouteSelfToAux(true, 0.25f));
    assert(!shouldRouteSelfToAux(false, 0.0f));

    return 0;
}
