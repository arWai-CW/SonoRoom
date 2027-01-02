#include "../Source/SonobusPluginProcessor.h"
#include "../Source/SonobusPluginProcessorInternal.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <vector>

namespace
{

class InstrumentedMockPlugin final : public juce::AudioPluginInstance
{
public:
    InstrumentedMockPlugin(juce::String pluginName, int payloadBytes, std::atomic<int>& getStateCounterIn)
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo(), true)
                                        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          name(std::move(pluginName)), payloadSize(payloadBytes), getStateCounter(getStateCounterIn)
    {
        setPlayConfigDetails(2, 2, 48000.0, 256);
        stateBlob.setSize(static_cast<size_t>(payloadSize), false);
        auto* bytes = static_cast<uint8_t*>(stateBlob.getData());
        for (int i = 0; i < payloadSize; ++i)
            bytes[i] = static_cast<uint8_t>((i * 31 + 17) & 0xff);
    }

    void mutateInternalState(uint8_t marker)
    {
        if (stateBlob.getSize() > 0)
            static_cast<uint8_t*>(stateBlob.getData())[0] = marker;
    }

    uint8_t getStateMarker() const
    {
        return stateBlob.getSize() > 0 ? static_cast<const uint8_t*>(stateBlob.getData())[0] : 0;
    }

    const juce::String getName() const override { return name; }
    void fillInPluginDescription(juce::PluginDescription& desc) const override
    {
        desc.name = name;
        desc.pluginFormatName = "VST3";
        desc.category = "Effect";
        desc.manufacturerName = "SonoRoomTest";
        desc.version = "1.0.0";
        desc.fileOrIdentifier = "mock://" + name;
        desc.uniqueId = name.hashCode();
        desc.deprecatedUid = desc.uniqueId;
        desc.numInputChannels = 2;
        desc.numOutputChannels = 2;
        desc.isInstrument = false;
    }

    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override
    {
        getStateCounter.fetch_add(1, std::memory_order_relaxed);
        destData = stateBlob;
    }

    void setStateInformation(const void* data, int sizeInBytes) override
    {
        stateBlob.replaceAll(data, static_cast<size_t>(sizeInBytes));
    }

private:
    juce::String name;
    int payloadSize = 4096;
    juce::MemoryBlock stateBlob;
    std::atomic<int>& getStateCounter;
};

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    std::atomic<int> getStateCalls{0};
    auto processor = std::make_unique<SonobusAudioProcessor>();
    processor->setRateAndBufferSizeDetails(48000.0, 256);
    processor->prepareToPlay(48000.0, 256);

    ok &= check(!processor->isLiveModeEnabled(), "liveModeEnabled defaults to false");
    processor->setLiveModeEnabled(true);
    ok &= check(processor->isLiveModeEnabled(), "liveModeEnabled can be enabled");

    // Seed 64 peer cache entries with plugin snapshots via XML state roundtrip first
    // (before installing live mock plugins so setStateInformationWithOptions doesn't clear them).
    {
        auto seedSnap = processor->capturePersistentStateSnapshot(true, true, true);
        auto seedTree = seedSnap.materializeValueTree();
        auto peerCacheTree = seedTree.getOrCreateChildWithName("PeerStateCache", nullptr);
        peerCacheTree.removeAllChildren(nullptr);

        roomeffectpresets::SlotSnapshot peerSlot;
        peerSlot.description.name = "PeerChannelStrip";
        peerSlot.description.pluginFormatName = "VST3";
        peerSlot.description.fileOrIdentifier = "mock://PeerChannelStrip";
        peerSlot.description.numInputChannels = 2;
        peerSlot.description.numOutputChannels = 2;
        peerSlot.state.setSize(2048, true);
        const auto peerInsertXml = roomeffectpresets::slotsToXmlString({peerSlot}, "ReceiveInsert");

        for (int i = 0; i < 64; ++i) {
            juce::ValueTree peer("PeerCache");
            peer.setProperty("name", "BandMember_" + juce::String(i), nullptr);
            peer.setProperty("level", 0.85, nullptr);
            peer.setProperty("vcaGroup", i % 4, nullptr);
            peer.setProperty("sharedAux2SendGain", 0.25, nullptr);
            peer.setProperty("lastUsedTimeMs", static_cast<juce::int64>(100000 + i), nullptr);
            peer.setProperty("receiveInsert", peerInsertXml, nullptr);
            peerCacheTree.appendChild(peer, nullptr);
        }

        const auto seedXml = seedTree.toXmlString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
        processor->setStateInformationWithOptions(seedXml.toRawUTF8(), static_cast<int>(seedXml.getNumBytesAsUTF8()),
                                                  true, true, true, false);
    }

    // Install mock plugins across MasterPre, MasterPost, SelfStream, SharedAux2, and SharedReverb.
    auto installMock = [&](const std::shared_ptr<roompeerreceive::Insert>& insert, int slot, const juce::String& name,
                           int bytes) -> InstrumentedMockPlugin* {
        insert->prepare(48000.0, 256);
        auto plugin = std::make_unique<InstrumentedMockPlugin>(name, bytes, getStateCalls);
        auto* raw = plugin.get();
        const bool installed = insert->install(slot, std::move(plugin), false, nullptr);
        ok &= check(installed, ("install " + name).toRawUTF8());
        return raw;
    };

    auto* masterPrePlugin = installMock(processor->getMasterPreInsert(), 0, "MasterPreEQ", 4096);
    installMock(processor->getMasterPostInsert(), 0, "MasterPostComp", 4096);
    auto selfInsert = processor->getSelfStreamInsert().lock();
    ok &= check(selfInsert != nullptr, "selfStreamInsert available");
    if (selfInsert)
        installMock(selfInsert, 0, "SelfVoiceChain", 4096);
    auto aux2Insert = processor->getSharedAux2Insert().lock();
    ok &= check(aux2Insert != nullptr, "sharedAux2Insert available");
    if (aux2Insert)
        installMock(aux2Insert, 0, "Aux2Delay", 4096);

    auto reverbPlugin = std::make_unique<InstrumentedMockPlugin>("SharedHallReverb", 4096, getStateCalls);
    auto* reverbRaw = reverbPlugin.get();
    const bool reverbInstalled = processor->setSharedReverbPlugin(std::move(reverbPlugin));
    ok &= check(reverbInstalled, "setSharedReverbPlugin succeeded");
    if (!reverbInstalled)
        reverbRaw = nullptr;

    // Perform one initial forced full capture to establish clean baseline snapshots.
    auto baselineSnap = processor->capturePersistentStateSnapshot(true, true, true);
    ok &= check(baselineSnap.isValid(), "baseline full capture valid");
    ok &= check(!processor->hasPendingPluginStateDirty(), "Plugins dirty cleared after full capture");

    // -------------------------------------------------------------------------
    // 1. Lightweight mixer parameter edits must NOT call any plugin getStateInformation().
    // -------------------------------------------------------------------------
    getStateCalls.store(0, std::memory_order_relaxed);
    processor->setSelfStreamGain(0.72f);
    processor->setSelfStreamMuted(true);
    processor->setVcaGroupGain(0, 0.65f);
    processor->setVcaGroupMuted(1, true);
    processor->setCueMixModeEnabled(true);
    processor->setCueMasterOffsetGain(1.15f);
    processor->setSharedAux2ReturnGain(0.8f);
    processor->setSharedReverbHearEnabled(false);

    ok &= check(!processor->hasPendingPluginStateDirty(), "lightweight mixer edits do not mark Plugins layer dirty");
    ok &= check(roompersistentstate::hasLayer(processor->getPersistentStateDirtyLayers(),
                                              roompersistentstate::DirtyLayer::Params),
                "lightweight mixer edits mark Params layer dirty");

    auto autoSnap = processor->capturePersistentStateSnapshot(true, true, false);
    ok &= check(autoSnap.isValid(), "auto-save lightweight snapshot valid");
    ok &= check(getStateCalls.load(std::memory_order_relaxed) == 0,
                "auto-save after lightweight mixer edits invokes 0 plugin getStateInformation() calls");

    // Verify getStateInformationWithOptions(..., forceLivePluginCapture=false) also invokes 0 plugin calls.
    processor->setVcaGroupGain(2, 0.5f);
    juce::MemoryBlock lightweightBlock;
    processor->getStateInformationWithOptions(lightweightBlock, true, true, true, false);
    ok &= check(getStateCalls.load(std::memory_order_relaxed) == 0,
                "getStateInformationWithOptions(forceLive=false) invokes 0 plugin getStateInformation() calls");

    // -------------------------------------------------------------------------
    // 2. Plugin editor close / plugin state notification marks Plugins dirty
    //    and triggers live getStateInformation() capture on the next auto-save.
    // -------------------------------------------------------------------------
    masterPrePlugin->mutateInternalState(0xAB);
    if (reverbRaw)
        reverbRaw->mutateInternalState(0xCD);
    processor->notifyPluginStateChanged();
    ok &= check(processor->hasPendingPluginStateDirty(), "notifyPluginStateChanged marks Plugins dirty");

    getStateCalls.store(0, std::memory_order_relaxed);
    auto pluginDirtySnap = processor->capturePersistentStateSnapshot(true, true, false);
    ok &= check(pluginDirtySnap.isValid(), "plugin-dirty snapshot valid");
    ok &= check(getStateCalls.load(std::memory_order_relaxed) >= 5,
                "auto-save when Plugins layer is dirty captures all live plugins");
    ok &= check(!processor->hasPendingPluginStateDirty(), "Plugins dirty cleared after live capture");

    // -------------------------------------------------------------------------
    // 3. Forced full save (shutdown / manual export) always captures live plugins
    //    even when Plugins layer is clean.
    // -------------------------------------------------------------------------
    getStateCalls.store(0, std::memory_order_relaxed);
    auto forcedSnap = processor->capturePersistentStateSnapshot(true, true, true);
    ok &= check(forcedSnap.isValid(), "forced full snapshot valid");
    ok &= check(getStateCalls.load(std::memory_order_relaxed) >= 5,
                "forced full capture always calls live plugin getStateInformation()");

    // -------------------------------------------------------------------------
    // 4. Direct ValueTree -> XML string -> PropertiesFile roundtrip compatibility
    //    (zero juce::parseXML in save path, 100% compatible with reloadPluginState).
    // -------------------------------------------------------------------------
    const auto tempFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("sonoroom_persistent_state_test.settings");
    tempFile.deleteFile();
    {
        juce::PropertiesFile::Options opts;
        juce::PropertiesFile props(tempFile, opts);

        roompersistentstate::CoalescingAsyncWriter<SonobusAudioProcessor::PersistentStateSnapshot> writer(
            [&](SonobusAudioProcessor::PersistentStateSnapshot&& snap, std::uint64_t) {
                const auto xmlStr = snap.toXmlString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
                props.setValue("filterStateXML", xmlStr);
                props.removeValue("filterState");
                props.saveIfNeeded();
            });

        ok &= check(!processor->isAvatarCoachSeen(), "avatarCoachSeen defaults false");
        processor->setAvatarCoachSeen(true);
        // PR3 mixer module visibility + coach mark preferences persist with the room state.
        processor->setMixerMetronomeModuleVisible(true);
        processor->setMixerBackingModuleVisible(true);
        processor->setMixerSharedReverbModuleVisible(false);
        processor->setMixerAux2ModuleVisible(true);
        processor->setMixerModulesCoachSeen(true);

        // Submit burst of snapshots and verify background coalescing & disk write.
        for (int i = 0; i < 8; ++i) {
            processor->setSharedAux2ReturnGain(0.5f + 0.05f * static_cast<float>(i));
            writer.submit(processor->capturePersistentStateSnapshot(true, true, false));
        }
        writer.waitUntilIdle();
        writer.shutdown();

        ok &= check(writer.getCompletedRevision() == 8, "background writer completed latest revision");
        ok &= check(props.containsKey("filterStateXML"), "filterStateXML key written");
        ok &= check(!props.containsKey("filterState"), "legacy binary filterState key removed");
    }

    // Reload into a fresh PropertiesFile & fresh SonobusAudioProcessor (mirroring reloadPluginState()).
    {
        juce::PropertiesFile::Options opts;
        juce::PropertiesFile reloadedProps(tempFile, opts);
        ok &= check(reloadedProps.containsKey("filterStateXML"), "reloaded PropertiesFile contains filterStateXML");
        const juce::String filtxml = reloadedProps.getValue("filterStateXML");
        ok &= check(filtxml.isNotEmpty(), "reloaded filterStateXML non-empty");

        auto restoredProc = std::make_unique<SonobusAudioProcessor>();
        ok &= check(!restoredProc->isLiveModeEnabled(), "fresh processor liveModeEnabled defaults to false");
        juce::MemoryBlock reloadData;
        reloadData.replaceAll(filtxml.toUTF8(), filtxml.getNumBytesAsUTF8());
        restoredProc->setStateInformationWithOptions(reloadData.getData(), static_cast<int>(reloadData.getSize()), true,
                                                     true, true, false);

        ok &= check(std::fabs(restoredProc->getSharedAux2ReturnGain() - 0.85f) < 1e-4f,
                    "reloaded sharedAux2ReturnGain matches latest coalesced revision");
        ok &= check(std::fabs(restoredProc->getVcaGroupGain(0) - 0.65f) < 1e-4f, "reloaded VCA gain preserved");
        ok &= check(restoredProc->isVcaGroupMuted(1), "reloaded VCA mute preserved");
        ok &= check(restoredProc->isCueMixModeEnabled(), "reloaded cueMixModeEnabled preserved");
        ok &= check(std::fabs(restoredProc->getCueMasterOffsetGain() - 1.15f) < 1e-4f,
                    "reloaded cueMasterOffsetGain preserved");
        ok &= check(!restoredProc->isSharedReverbHearEnabled(), "reloaded sharedReverbHearEnabled preserved");
        ok &= check(restoredProc->isLiveModeEnabled(), "reloaded liveModeEnabled preserved");
        ok &= check(restoredProc->isAvatarCoachSeen(), "reloaded avatarCoachSeen preserved");
        ok &= check(restoredProc->isMixerMetronomeModuleVisible(), "reloaded mixerMetronomeModuleVisible preserved");
        ok &= check(restoredProc->isMixerBackingModuleVisible(), "reloaded mixerBackingModuleVisible preserved");
        ok &= check(!restoredProc->isMixerSharedReverbModuleVisible(),
                    "reloaded explicit hidden mixerSharedReverbModuleVisible preserved");
        ok &= check(restoredProc->isMixerAux2ModuleVisible(), "reloaded mixerAux2ModuleVisible preserved");
        ok &= check(restoredProc->isMixerModulesCoachSeen(), "reloaded mixerModulesCoachSeen preserved");
    }
    tempFile.deleteFile();

    // -------------------------------------------------------------------------
    // 5. Quantitative Benchmark: 64 peer caches + 5 plugin chains
    //    Compare legacy synchronous full XML+parseXML path vs. new UI-thread
    //    lightweight snapshot capture + async submit.
    // -------------------------------------------------------------------------
    constexpr int kBenchIterations = 25;
    double legacyTotalMs = 0.0;
    double optimizedUiTotalMs = 0.0;

    for (int iter = 0; iter < kBenchIterations; ++iter) {
        processor->setSelfStreamGain(0.4f + 0.01f * static_cast<float>(iter));

        // Legacy baseline: full live capture + toXmlString + parseXML + XmlElement::toString
        const auto t0 = std::chrono::steady_clock::now();
        {
            juce::MemoryBlock data;
            processor->getStateInformationWithOptions(data, true, true, true, true);
            auto parsed =
                juce::parseXML(juce::String::createStringFromData(data.getData(), static_cast<int>(data.getSize())));
            if (parsed) {
                const auto reserialized = parsed->toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
                juce::ignoreUnused(reserialized);
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        legacyTotalMs += std::chrono::duration<double, std::milli>(t1 - t0).count();

        // Optimized UI-thread path: lightweight parameter edit + cached snapshot capture
        processor->setSelfStreamGain(0.5f + 0.01f * static_cast<float>(iter));
        const auto t2 = std::chrono::steady_clock::now();
        auto fastSnap = processor->capturePersistentStateSnapshot(true, true, false);
        const auto t3 = std::chrono::steady_clock::now();
        juce::ignoreUnused(fastSnap);
        optimizedUiTotalMs += std::chrono::duration<double, std::milli>(t3 - t2).count();
    }

    const double legacyAvgMs = legacyTotalMs / kBenchIterations;
    const double optimizedUiAvgMs = optimizedUiTotalMs / kBenchIterations;
    const double speedup = optimizedUiAvgMs > 0.0 ? (legacyAvgMs / optimizedUiAvgMs) : 0.0;

    std::cout << std::fixed << std::setprecision(3) << "Benchmark (64 peer caches + 5 live plugin chains, "
              << kBenchIterations << " iters):\n"
              << "  Legacy sync UI save (live capture + XML + parseXML + re-XML): " << legacyAvgMs << " ms/save\n"
              << "  Optimized UI-thread auto-save snapshot capture:                " << optimizedUiAvgMs << " ms/save\n"
              << "  UI-thread speedup:                                             " << speedup << "x\n";

    ok &= check(optimizedUiAvgMs < 1.0, "optimized UI-thread auto-save latency < 1.0 ms");

    if (!ok)
        return 1;

    std::cout << "test_room_persistent_state_integration: all checks passed.\n";
    return 0;
}
