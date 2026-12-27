#include "../Source/RoomEffectPresets.h"
#include "../Source/RoomPeerReceiveInsert.h"
#include <iostream>

namespace
{
class GainPlugin final : public juce::AudioPluginInstance
{
public:
    explicit GainPlugin(float gainIn)
        : juce::AudioPluginInstance(juce::AudioProcessor::BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          gain(gainIn)
    {
    }

    const juce::String getName() const override { return "TestGain"; }
    void prepareToPlay(double, int) override { preparedCount++; }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.applyGain(ch, 0, buffer.getNumSamples(), gain);
    }

    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
    void fillInPluginDescription(juce::PluginDescription& description) const override
    {
        description.name = getName();
    }

    float gain;
    int preparedCount = 0;
};
}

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

    // 3. Insert chain stereo processing and bypass (Master insert path)
    {
        roompeerreceive::Insert insert;
        insert.prepare(48000.0, 64);
        insert.setReceiveChannels(2);
        ok &= check(insert.isDeviceActive(), "insert device active after prepare");
        ok &= check(insert.getPlayback().rate == 48000.0 && insert.getPlayback().blockSize == 64,
                    "insert playback details stored");

        auto plugin = std::make_unique<GainPlugin>(0.5f);
        auto* pluginRaw = plugin.get();
        ok &= check(insert.install(0, std::move(plugin)), "install stereo gain plugin");
        ok &= check(pluginRaw->preparedCount == 1, "installed plugin prepared");
        const auto slots = insert.getSlots();
        ok &= check(slots[0].plugin != nullptr && slots[0].channels == 2, "slot 0 holds stereo plugin");

        juce::AudioBuffer<float> audio(2, 16);
        const auto fillInput = [&audio] {
            for (int i = 0; i < audio.getNumSamples(); ++i) {
                audio.setSample(0, i, 1.0f);
                audio.setSample(1, i, -2.0f);
            }
        };
        fillInput();
        insert.withLocalAudio(audio, 2, 16, [&](auto& block) {
            if (&block != &audio)
                for (int ch = 0; ch < 2; ++ch)
                    audio.copyFrom(ch, 0, block, ch, 0, 16);
        });
        ok &= check(std::abs(audio.getSample(0, 0) - 0.5f) < 1e-6f, "left channel processed by insert chain");
        ok &= check(std::abs(audio.getSample(1, 0) + 1.0f) < 1e-6f, "right channel processed by insert chain");

        insert.setBypassed(0, true);
        fillInput();
        bool callbackReceivedOriginal = false;
        insert.withLocalAudio(audio, 2, 16, [&](auto& block) {
            callbackReceivedOriginal = (&block == &audio);
        });
        ok &= check(callbackReceivedOriginal, "bypassed insert chain falls back to original buffer");
        ok &= check(audio.getSample(0, 0) == 1.0f && audio.getSample(1, 0) == -2.0f,
                    "bypassed insert chain leaves audio untouched");

        insert.setBypassed(0, false);
        insert.remove(0);
        ok &= check(insert.getPlugin(0) == nullptr, "remove clears insert slot");
        insert.release();
        ok &= check(!insert.isDeviceActive(), "insert device inactive after release");
    }

    tempDir.deleteRecursively();
    return ok ? 0 : 1;
}
