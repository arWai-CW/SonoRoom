// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomFxChainPreset.h"
#include <cassert>
#include <iostream>

int main()
{
    using namespace roomfxchain;

    // 1. Filename sanitization
    assert(sanitizeFileName("Vocal Chain: Warm / Bright?") == "Vocal_Chain__Warm___Bright_");
    assert(sanitizeFileName("  ...hidden  ") == "hidden");
    assert(sanitizeFileName("   ") == "preset");

    // 2. Round-trip serialization with special XML characters
    FxChainPresetData preset;
    preset.name = "Host \"Main\" & EQ <1>";
    preset.slots.push_back({
        "<PLUGIN name=\"Pro-Q 3\" format=\"VST3\"/>",
        "YWJjMTIz+/==",
        false
    });
    preset.slots.push_back({
        "<PLUGIN name=\"LA-2A &amp; Comp\" format=\"AudioUnit\"/>",
        "",
        true
    });

    const auto xml = serializeXml(preset);
    FxChainPresetData loaded;
    assert(deserializeXml(xml, loaded));
    assert(loaded == preset);

    // 3. Enforce max slot limit (8)
    FxChainPresetData large;
    large.name = "Overflow";
    for (int i = 0; i < 12; ++i) {
        large.slots.push_back({ "<PLUGIN name=\"FX" + std::to_string(i) + "\"/>", "AA==", (i % 2) == 1 });
    }
    const auto largeXml = serializeXml(large);
    FxChainPresetData loadedLarge;
    assert(deserializeXml(largeXml, loadedLarge));
    assert(loadedLarge.slots.size() == static_cast<size_t>(kMaxSlots));
    assert(loadedLarge.slots.front().bypassed == false);
    assert(loadedLarge.slots.back().bypassed == true);

    // 4. Reject invalid XML
    FxChainPresetData bad;
    assert(!deserializeXml("", bad));
    assert(!deserializeXml("<OtherRoot name=\"x\"/>", bad));
    assert(!deserializeXml("<FxChainPreset name=\"\"/>", bad));

    // 5. Empty chain round-trip is valid
    FxChainPresetData empty;
    empty.name = "Clear Strip";
    const auto emptyXml = serializeXml(empty);
    FxChainPresetData loadedEmpty;
    assert(deserializeXml(emptyXml, loadedEmpty));
    assert(loadedEmpty.name == "Clear Strip");
    assert(loadedEmpty.slots.empty());

    std::cout << "test_room_fx_chain_preset PASSED\n";
    return 0;
}
