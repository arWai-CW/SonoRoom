#include "../Source/RoomEffectPresets.h"
#include "../Source/RoomPeerReceiveInsert.h"
#include <iostream>
#include <map>
#include <memory>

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

class FakeStereoGainPlugin : public juce::AudioPluginInstance
{
public:
    FakeStereoGainPlugin()
        : juce::AudioPluginInstance(juce::AudioProcessor::BusesProperties()
              .withInput("Input", juce::AudioChannelSet::stereo())
              .withOutput("Output", juce::AudioChannelSet::stereo()))
    {
    }

    const juce::String getName() const override { return "FakeStereoGain"; }
    void prepareToPlay(double, int) override { ++preparedCount; }
    void releaseResources() override { ++releasedCount; }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        ++processedBlocks;
        buffer.applyGain(0.5f);
    }
    void processBlock(juce::AudioBuffer<double>&, juce::MidiBuffer&) override {}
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
        description.pluginFormatName = "Test";
        description.fileOrIdentifier = "fake-stereo-gain";
        description.numInputChannels = 2;
        description.numOutputChannels = 2;
    }

    int preparedCount = 0;
    int releasedCount = 0;
    int processedBlocks = 0;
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

    // 3. Receive-insert chain serialization round-trip (including empty chain and bypass flags)
    {
        std::vector<roomeffectpresets::SlotSnapshot> empty;
        const auto emptyXml = roomeffectpresets::slotsToXmlString(empty, "ReceiveInsert");
        ok &= check(emptyXml.isNotEmpty(), "empty chain serializes");
        ok &= check(roomeffectpresets::slotsFromXmlString(emptyXml).empty(), "empty chain round-trips empty");
        ok &= check(roomeffectpresets::slotsFromXmlString("").empty(), "blank xml parses to empty chain");

        std::vector<roomeffectpresets::SlotSnapshot> chain(2);
        chain[0].description.name = "Compressor";
        chain[0].description.pluginFormatName = "VST3";
        chain[0].description.fileOrIdentifier = "/plugins/comp.vst3";
        chain[0].description.uniqueId = 42;
        chain[0].bypassed = true;
        chain[0].state.append("state-a", 7);
        chain[1].description.name = "Reverb";
        chain[1].description.pluginFormatName = "AudioUnit";
        chain[1].description.fileOrIdentifier = "aufx/reve";
        chain[1].bypassed = false;

        const auto xml = roomeffectpresets::slotsToXmlString(chain, "ReceiveInsert");
        const auto restored = roomeffectpresets::slotsFromXmlString(xml);
        ok &= check(restored.size() == 2, "receive-insert chain restores slot count");
        if (restored.size() == 2) {
            ok &= check(restored[0].description.name == "Compressor", "chain slot 0 name");
            ok &= check(restored[0].bypassed == true, "chain slot 0 bypassed");
            ok &= check(restored[0].state == chain[0].state, "chain slot 0 state");
            ok &= check(restored[1].description.name == "Reverb", "chain slot 1 name");
            ok &= check(restored[1].bypassed == false, "chain slot 1 bypassed false");
            ok &= check(restored[1].state.isEmpty(), "chain slot 1 empty state");
        }
    }

    // 4. LRU eviction helper caps peer cache entries and evicts oldest lastUsedTimeMs
    {
        std::map<juce::String, juce::int64> cache;
        for (int i = 0; i < 64; ++i)
            cache[juce::String("peer-") + juce::String(i)] = 1000 + i;
        cache["peer-0"] = 5000; // recently used
        cache["new-peer"] = 9000;
        roomeffectpresets::evictLeastRecentlyUsed(cache, 64,
            [](const std::map<juce::String, juce::int64>::value_type& entry) { return entry.second; });
        ok &= check(cache.size() == 64, "LRU eviction keeps max 64 entries");
        ok &= check(cache.find("peer-1") == cache.end(), "LRU evicts oldest peer");
        ok &= check(cache.find("peer-0") != cache.end(), "LRU keeps recently touched peer");
        ok &= check(cache.find("new-peer") != cache.end(), "LRU keeps newly inserted peer");
    }

    // 5. Receive-insert chain processes stereo audio when receive channels are set and release() resets
    {
        auto insert = std::make_shared<roompeerreceive::Insert>();
        insert->prepare(48000.0, 256);
        insert->setReceiveChannels(2);
        ok &= check(insert->getReceiveChannels() == 2, "insert receive channels set to stereo");
        ok &= check(insert->install(0, std::make_unique<FakeStereoGainPlugin>(), false, nullptr),
                    "install fake stereo plugin");
        const auto slots = insert->getSlots();
        ok &= check(slots[0].plugin != nullptr, "insert slot has plugin");
        ok &= check(slots[0].channels == 2, "insert slot channels stereo");

        juce::AudioBuffer<float> buffer(2, 128);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 128; ++i)
                buffer.setSample(ch, i, ch == 0 ? 1.0f : 2.0f);

        float processedL = 0.0f, processedR = 0.0f;
        insert->withLocalAudio(buffer, 2, 128, [&](auto& audio) {
            processedL = audio.getSample(0, 0);
            processedR = audio.getSample(1, 0);
        });
        ok &= check(processedL == 0.5f, "stereo insert processes left channel");
        ok &= check(processedR == 1.0f, "stereo insert processes right channel");
        if (auto plugin = std::dynamic_pointer_cast<FakeStereoGainPlugin>(insert->getPlugin(0)))
            ok &= check(plugin->processedBlocks > 0, "stereo insert invoked plugin processBlock");

        insert->release();
        ok &= check(!insert->isDeviceActive(), "release deactivates insert device");
        if (auto plugin = std::dynamic_pointer_cast<FakeStereoGainPlugin>(insert->getPlugin(0)))
            ok &= check(plugin->releasedCount > 0, "release calls plugin releaseResources");

        float bypassedL = 0.0f, bypassedR = 0.0f;
        insert->withLocalAudio(buffer, 2, 128, [&](auto& audio) {
            bypassedL = audio.getSample(0, 0);
            bypassedR = audio.getSample(1, 0);
        });
        ok &= check(bypassedL == 1.0f && bypassedR == 2.0f, "released insert bypasses processing");
    }

    tempDir.deleteRecursively();
    return ok ? 0 : 1;
}
