#include "../Source/RoomEffectPresets.h"
#include <iostream>

int main()
{
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    // 1. Slot XML round-trip (shared reverb & channel effect slot)
    {
        roomeffectpresets::SlotSnapshot slot;
        slot.description.name = "ValhallaVintageVerb";
        slot.description.pluginFormatName = "VST3";
        slot.description.manufacturerName = "Valhalla DSP";
        slot.description.fileOrIdentifier = "/Library/Audio/Plug-Ins/VST3/ValhallaVintageVerb.vst3";
        slot.description.uniqueId = 123456;
        slot.description.numInputChannels = 2;
        slot.description.numOutputChannels = 2;
        slot.bypassed = true;
        const unsigned char raw[] = { 0x01, 0x00, 0x7f, 0xff, 0x42, 0x10 };
        slot.state.append(raw, sizeof(raw));

        auto xml = roomeffectpresets::slotToXml(slot, 0);
        ok &= check(xml != nullptr, "slotToXml produces xml");
        if (xml) {
            auto restored = roomeffectpresets::slotFromXml(*xml);
            ok &= check(restored.has_value(), "slotFromXml restores snapshot");
            if (restored) {
                ok &= check(restored->description.name == slot.description.name, "slot description name");
                ok &= check(restored->description.pluginFormatName == "VST3", "slot plugin format");
                ok &= check(restored->description.fileOrIdentifier == slot.description.fileOrIdentifier, "slot fileOrIdentifier");
                ok &= check(restored->bypassed == true, "slot bypassed flag");
                ok &= check(restored->state == slot.state, "slot binary state matches");
            }
        }
    }

    // 2. Chain preset save / list / overwrite / load / delete
    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("sonoroom-effect-presets-test-" + juce::Uuid().toString());
    ok &= check(tempDir.createDirectory(), "create temp preset directory");

    {
        roomeffectpresets::ChainPreset vocal;
        vocal.name = "Vocal / Main";

        roomeffectpresets::SlotSnapshot eq;
        eq.description.name = "FabFilter Pro-Q 3";
        eq.description.pluginFormatName = "VST3";
        eq.description.fileOrIdentifier = "proq3";
        eq.bypassed = false;
        eq.state.append("eq-state", 8);

        roomeffectpresets::SlotSnapshot comp;
        comp.description.name = "LA-2A";
        comp.description.pluginFormatName = "AudioUnit";
        comp.description.fileOrIdentifier = "la2a";
        comp.bypassed = true;
        comp.state.append("comp-state", 10);

        vocal.slots.push_back(eq);
        vocal.slots.push_back(comp);

        ok &= check(roomeffectpresets::savePreset(vocal, tempDir), "save first preset");

        roomeffectpresets::ChainPreset guitar;
        guitar.name = "Acoustic Guitar";
        guitar.slots.push_back(eq);
        ok &= check(roomeffectpresets::savePreset(guitar, tempDir), "save second preset");

        auto listed = roomeffectpresets::listPresets(tempDir);
        ok &= check(listed.size() == 2, "listPresets returns 2 entries");
        if (listed.size() == 2) {
            ok &= check(listed[0].name == "Acoustic Guitar", "sorted alphabetically first");
            ok &= check(listed[1].name == "Vocal / Main", "sorted alphabetically second");
            ok &= check(listed[1].slotCount == 2, "slot count preserved");

            auto loaded = roomeffectpresets::loadPreset(listed[1].file);
            ok &= check(loaded.has_value(), "loadPreset succeeds");
            if (loaded) {
                ok &= check(loaded->slots.size() == 2, "loaded slot count");
                ok &= check(loaded->slots[0].description.name == "FabFilter Pro-Q 3", "slot 0 name");
                ok &= check(loaded->slots[1].bypassed == true, "slot 1 bypassed");
                ok &= check(loaded->slots[1].state == comp.state, "slot 1 state");
            }
        }

        // Overwriting same name (case-insensitive) updates existing file without duplicating
        vocal.slots.pop_back();
        vocal.name = "vocal / main";
        ok &= check(roomeffectpresets::savePreset(vocal, tempDir), "overwrite preset by name");
        listed = roomeffectpresets::listPresets(tempDir);
        ok &= check(listed.size() == 2, "overwrite does not duplicate file");
        ok &= check(listed[1].slotCount == 1, "overwritten slot count updated");

        // Delete preset
        ok &= check(roomeffectpresets::deletePreset(listed[0].file), "deletePreset succeeds");
        listed = roomeffectpresets::listPresets(tempDir);
        ok &= check(listed.size() == 1, "listPresets reflects deletion");
    }

    tempDir.deleteRecursively();
    return ok ? 0 : 1;
}
