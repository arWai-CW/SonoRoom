// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomVcaGroup.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

static bool approx(float a, float b, float eps = 1.0e-4f)
{
    return std::fabs(a - b) <= eps;
}

int main()
{
    using namespace roomvca;

    VcaBank bank;

    // 1. Defaults: unity gain, unmuted, unassigned = 1.0
    assert(approx(bank.getEffectiveGain(kUnassigned), 1.0f));
    for (int g = 0; g < kNumGroups; ++g) {
        assert(approx(bank.getGain(g), 1.0f));
        assert(!bank.isMuted(g));
        assert(approx(bank.getEffectiveGain(g), 1.0f));
    }

    // 2. Gain clamp & mute override
    bank.setGain(0, 0.5f);
    assert(approx(bank.getEffectiveGain(0), 0.5f));
    bank.setMuted(0, true);
    assert(approx(bank.getEffectiveGain(0), 0.0f));
    assert(approx(bank.getGain(0), 0.5f));
    bank.setMuted(0, false);
    assert(approx(bank.getEffectiveGain(0), 0.5f));

    bank.setGain(1, 5.0f);
    assert(approx(bank.getGain(1), kMaxGain));
    bank.setGain(2, -1.0f);
    assert(approx(bank.getGain(2), kMinGain));
    bank.setGain(3, std::numeric_limits<float>::quiet_NaN());
    assert(approx(bank.getGain(3), 1.0f));

    // 3. Out-of-bounds indices are safe
    bank.setGain(-2, 0.2f);
    bank.setGain(9, 0.2f);
    bank.setMuted(-1, true);
    bank.setMuted(4, true);
    assert(approx(bank.getEffectiveGain(-1), 1.0f));
    assert(approx(bank.getEffectiveGain(4), 1.0f));
    assert(std::string(groupLabel(0)) == "A");
    assert(std::string(groupLabel(3)) == "D");
    assert(std::string(groupLabel(-1)) == "-");

    // 4. dB conversion round-trip
    assert(approx(gainToDb(1.0f), 0.0f));
    assert(approx(dbToGain(0.0f), 1.0f));
    assert(approx(dbToGain(-6.0f), 0.501187f));
    assert(approx(dbToGain(kMinDb), 0.0f));
    assert(approx(gainToDb(0.0f), kMinDb));

    // 5. Serialization round-trip
    bank.setGain(0, 0.75f);
    bank.setGain(1, 1.25f);
    bank.setGain(2, 0.0f);
    bank.setGain(3, 1.0f);
    bank.setMuted(1, true);
    bank.setMuted(3, true);

    const auto gainsCsv = bank.serializeGains();
    const auto mutesCsv = bank.serializeMutes();

    VcaBank restored;
    restored.deserializeGains(gainsCsv);
    restored.deserializeMutes(mutesCsv);

    assert(approx(restored.getGain(0), 0.75f));
    assert(approx(restored.getGain(1), 1.25f));
    assert(approx(restored.getGain(2), 0.0f));
    assert(approx(restored.getGain(3), 1.0f));
    assert(!restored.isMuted(0));
    assert(restored.isMuted(1));
    assert(!restored.isMuted(2));
    assert(restored.isMuted(3));
    assert(approx(restored.getEffectiveGain(1), 0.0f));

    restored.resetAll();
    for (int g = 0; g < kNumGroups; ++g) {
        assert(approx(restored.getEffectiveGain(g), 1.0f));
        assert(!restored.isMuted(g));
    }

    std::cout << "test_room_vca_group PASSED\n";
    return 0;
}
