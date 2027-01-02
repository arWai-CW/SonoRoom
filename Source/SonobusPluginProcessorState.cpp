// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"
#include "RoomPluginScan.h"
#include <unordered_map>

using namespace SonoAudio;

void SonobusAudioProcessor::markPersistentStateDirty(PersistentStateDirtyLayer layer)
{
    if (suppressPersistentStateDirty.load(std::memory_order_acquire))
        return;
    persistentDirtyTracker.mark(layer);
    if (onPersistentStateChanged)
        onPersistentStateChanged();
}

static inline uint64_t mixFingerprint(uint64_t hash, uint64_t value)
{
    hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
    return hash;
}

uint64_t SonobusAudioProcessor::computeInsertFingerprint() const
{
    uint64_t hash = 1469598103934665603ull;
    const auto mixInsert = [&](const roompeerreceive::Insert& insert) {
        const auto slots = insert.getSlots();
        for (int i = 0; i < roompeerreceive::Insert::capacity; ++i) {
            hash = mixFingerprint(hash, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(slots[i].plugin.get())));
            hash = mixFingerprint(hash, slots[i].bypassed ? 1u : 0u);
            hash = mixFingerprint(hash, static_cast<uint64_t>(slots[i].channels));
        }
    };
    const ScopedReadLock lock(mCoreLock);
    for (auto* peer : mRemotePeers) {
        if (!peer || !peer->receiveInsert)
            continue;
        mixInsert(*peer->receiveInsert);
        hash = mixFingerprint(hash, static_cast<uint64_t>(peer->sharedReverbTapMode.load(std::memory_order_relaxed)));
    }
    if (selfStreamInsert)
        mixInsert(*selfStreamInsert);
    if (mSharedAux2Rack)
        mixInsert(*mSharedAux2Rack);
    if (masterInsert)
        mixInsert(*masterInsert);
    if (masterPostInsert)
        mixInsert(*masterPostInsert);
    hash = mixFingerprint(hash, static_cast<uint64_t>(sharedReverbHostPlugin.getIdentifier().hashCode64()));
    return hash;
}

uint64_t SonobusAudioProcessor::computeParamFingerprint() const
{
    uint64_t hash = 1469598103934665603ull;
    hash = mixFingerprint(hash, sharedReverbSendMuted.get() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbBypassed.get() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbHearEnabled.get() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbWetOnly.get() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbPreFader.get() ? 1u : 0u);
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(sharedReverbLevel.get())));
    hash = mixFingerprint(hash, sharedReverbAvailable.load() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbHosting.load() ? 1u : 0u);
    hash =
        mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(selfStreamGain.load(std::memory_order_acquire))));
    hash =
        mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(selfStreamPan.load(std::memory_order_acquire))));
    hash = mixFingerprint(hash, selfStreamMuted.load(std::memory_order_acquire) ? 1u : 0u);
    hash = mixFingerprint(hash, selfStreamAudition.load(std::memory_order_acquire) ? 1u : 0u);
    hash = mixFingerprint(hash, isMasterLimiterEnabled() ? 1u : 0u);
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(getMasterLimiterThresholdDb())));
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(getMasterLimiterCeilingDb())));
    hash = mixFingerprint(hash, static_cast<uint64_t>(static_cast<int>(getMasterInsertTarget())));
    hash = mixFingerprint(hash, isMasterMonitorStreamMixEnabled() ? 1u : 0u);
    for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(mInputChannelGroups[i].params.gain)));
    for (int ch = 0; ch < getMixerInputChannelCount(); ++ch)
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(inputChannelGain.getGain(ch))));
    {
        const auto dyn = inputDynamics.getParams();
        hash = mixFingerprint(hash, dyn.gateEnabled ? 1u : 0u);
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.gateThresholdDb)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.gateRatio)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.gateAttackMs)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.gateReleaseMs)));
        hash = mixFingerprint(hash, dyn.compEnabled ? 1u : 0u);
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.compThresholdDb)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.compRatio)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.compAttackMs)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.compReleaseMs)));
        hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(dyn.compMakeupDb)));
    }
    return hash;
}

void SonobusAudioProcessor::captureReceiveInsertSnapshot(RemotePeer* peer)
{
    if (!peer || !peer->receiveInsert)
        return;
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return;
    auto captured = roomeffectpresets::captureInsert(*peer->receiveInsert, {});
    auto sharedSlots = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(captured.slots));
    {
        std::lock_guard<std::mutex> guard(peer->receiveInsertSnapshotMutex);
        peer->receiveInsertSnapshot = std::move(sharedSlots);
    }
}

SonobusAudioProcessor::SlotSnapshotListPtr SonobusAudioProcessor::getPeerReceiveInsertSnapshot(RemotePeer* peer) const
{
    if (!peer)
        return {};
    std::lock_guard<std::mutex> guard(peer->receiveInsertSnapshotMutex);
    return peer->receiveInsertSnapshot;
}

void SonobusAudioProcessor::capturePersistentInsertSnapshots()
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return;
    {
        const ScopedReadLock lock(mCoreLock);
        for (auto* peer : mRemotePeers)
            captureReceiveInsertSnapshot(peer);
    }
    if (mSharedAux2Rack) {
        auto captured = roomeffectpresets::captureInsert(*mSharedAux2Rack, {});
        auto sharedSlots =
            std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(captured.slots));
        std::lock_guard<std::mutex> guard(sharedAux2SnapshotMutex);
        savedSharedAux2Slots = std::move(sharedSlots);
    }
    if (auto* instance = sharedReverbHostPlugin.getForEditorOnMessageThread()) {
        auto live = std::make_shared<roomeffectpresets::SlotSnapshot>();
        live->description = instance->getPluginDescription();
        instance->getStateInformation(live->state);
        const ScopedLock savedLock(sharedReverbSavedLock);
        savedSharedReverbPlugin = std::move(live);
    }
    if (selfStreamInsert) {
        auto captured = roomeffectpresets::captureInsert(*selfStreamInsert, {});
        auto sharedSlots =
            std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(captured.slots));
        std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
        savedSelfStreamInsertSlots = std::move(sharedSlots);
    }
    captureMasterInsertSnapshots();
}

bool SonobusAudioProcessor::pollPersistentStateDirty()
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return false;
    const uint64_t insertFp = computeInsertFingerprint();
    const uint64_t paramFp = computeParamFingerprint();
    if (!persistentFingerprintInitialized.load(std::memory_order_acquire)) {
        lastInsertFingerprint = insertFp;
        lastParamFingerprint = paramFp;
        persistentFingerprintInitialized.store(true, std::memory_order_release);
        return false;
    }
    auto dirtyLayers = PersistentStateDirtyLayer::None;
    if (insertFp != lastInsertFingerprint) {
        lastInsertFingerprint = insertFp;
        capturePersistentInsertSnapshots();
        dirtyLayers = dirtyLayers | PersistentStateDirtyLayer::Plugins;
    }
    if (paramFp != lastParamFingerprint) {
        lastParamFingerprint = paramFp;
        dirtyLayers = dirtyLayers | PersistentStateDirtyLayer::Params;
    }
    if (dirtyLayers != PersistentStateDirtyLayer::None)
        markPersistentStateDirty(dirtyLayers);
    return dirtyLayers != PersistentStateDirtyLayer::None;
}

void SonobusAudioProcessor::resetPersistentStateTracking()
{
    lastInsertFingerprint = computeInsertFingerprint();
    lastParamFingerprint = computeParamFingerprint();
    persistentFingerprintInitialized.store(true, std::memory_order_release);
}

std::shared_ptr<AudioPluginFormatManager>
SonobusAudioProcessor::getPluginRestoreFormatsFor(const PluginDescription& description)
{
    if (!sharedReverbFormats) {
        sharedReverbFormats = std::make_shared<AudioPluginFormatManager>();
        juce::addDefaultFormatsToManager(*sharedReverbFormats);
    }
#if JUCE_PLUGINHOST_LV2
    for (auto* format : sharedReverbFormats->getFormats()) {
        if (auto* lv2 = dynamic_cast<juce::LV2PluginFormat*>(format)) {
            if (lv2->getName() == description.pluginFormatName && !lv2->doesPluginStillExist(description))
                lv2->searchPathsForPlugins(lv2->getDefaultLocationsToSearch(), true, false);
            break;
        }
    }
#endif
    return sharedReverbFormats;
}

void SonobusAudioProcessor::restoreInsertChainAsync(std::weak_ptr<roompeerreceive::Insert> weakInsert,
                                                    std::vector<roomeffectpresets::SlotSnapshot> slots,
                                                    std::shared_ptr<std::atomic<bool>> alive,
                                                    std::shared_ptr<std::atomic<uint64_t>> generation,
                                                    std::shared_ptr<std::atomic<bool>> inFlight)
{
    if (slots.empty()) {
        if (inFlight)
            inFlight->store(false);
        return;
    }
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        MessageManager::callAsync([this, weakInsert, slots = std::move(slots), alive, generation, inFlight]() mutable {
            if (!alive->load())
                return;
            restoreInsertChainAsync(weakInsert, std::move(slots), alive, generation, inFlight);
        });
        return;
    }
    auto insert = weakInsert.lock();
    if (!insert || !alive->load()) {
        if (inFlight)
            inFlight->store(false);
        return;
    }
    const auto playback = insert->getPlayback();
    if (playback.rate <= 0 || playback.blockSize <= 0) {
        const uint64_t expectedGen = generation->load();
        Timer::callAfterDelay(
            150, [this, weakInsert, slots = std::move(slots), alive, generation, inFlight, expectedGen]() mutable {
                if (!alive->load()) {
                    if (generation->load() == expectedGen && inFlight)
                        inFlight->store(false);
                    return;
                }
                if (generation->load() != expectedGen)
                    return;
                restoreInsertChainAsync(weakInsert, std::move(slots), alive, generation, inFlight);
            });
        return;
    }

    const double sampleRate = playback.rate;
    const int blockSize = playback.blockSize;
    const uint64_t expectedGeneration = generation->load();
    struct RestoreState {
        std::weak_ptr<roompeerreceive::Insert> weakInsert;
        std::shared_ptr<std::vector<roomeffectpresets::SlotSnapshot>> slots;
        std::shared_ptr<std::atomic<bool>> alive;
        std::shared_ptr<std::atomic<uint64_t>> generation;
        std::shared_ptr<std::atomic<bool>> inFlight;
        uint64_t expectedGeneration = 0;
        double sampleRate = 0;
        int blockSize = 0;
        int index = 0;
        std::function<void()> advance;
    };
    auto state = std::make_shared<RestoreState>();
    state->weakInsert = weakInsert;
    state->slots = std::make_shared<std::vector<roomeffectpresets::SlotSnapshot>>(std::move(slots));
    state->alive = alive;
    state->generation = generation;
    state->inFlight = inFlight;
    state->expectedGeneration = expectedGeneration;
    state->sampleRate = sampleRate;
    state->blockSize = blockSize;

    const auto stop = [](const std::shared_ptr<RestoreState>& st) {
        if (st->generation->load() == st->expectedGeneration && st->inFlight)
            st->inFlight->store(false);
        st->advance = nullptr;
    };

    state->advance = [this, state, stop]() {
        if (!state->alive->load() || state->generation->load() != state->expectedGeneration) {
            stop(state);
            return;
        }
        auto insert = state->weakInsert.lock();
        if (!insert || state->index >= static_cast<int>(state->slots->size())) {
            stop(state);
            return;
        }
        const int slotIndex = state->index;
        const auto snap = (*state->slots)[slotIndex];
        const auto continueNext = [&] {
            ++state->index;
            if (auto next = state->advance)
                next();
            else if (state->inFlight)
                state->inFlight->store(false);
        };
        if (insert->getSlots()[slotIndex].plugin) {
            continueNext();
            return;
        }
        auto formats = getPluginRestoreFormatsFor(snap.description);
        if (!formats) {
            continueNext();
            return;
        }
        formats->createPluginInstanceAsync(
            snap.description, state->sampleRate, state->blockSize,
            [this, state, stop, slotIndex, snap, formats](std::unique_ptr<AudioPluginInstance> instance,
                                                          const String& error) mutable {
                juce::ignoreUnused(formats);
                if (!state->alive->load() || state->generation->load() != state->expectedGeneration) {
                    if (state->generation->load() == state->expectedGeneration && state->inFlight)
                        state->inFlight->store(false);
                    state->advance = nullptr;
                    return;
                }
                auto insert = state->weakInsert.lock();
                if (!insert) {
                    stop(state);
                    return;
                }
                if (!instance) {
                    DBG("Receive insert restore failed for " << snap.description.name << ": " << error);
                    ++state->index;
                    if (auto next = state->advance)
                        next();
                    else if (state->inFlight)
                        state->inFlight->store(false);
                    return;
                }
                if (insert->getSlots()[slotIndex].plugin) {
                    ++state->index;
                    if (auto next = state->advance)
                        next();
                    else if (state->inFlight)
                        state->inFlight->store(false);
                    return;
                }
                if (!insert->install(slotIndex, std::move(instance), snap.bypassed, nullptr)) {
                    DBG("Receive insert restore install failed for " << snap.description.name);
                    stop(state);
                    return;
                }
                insert->setBypassed(slotIndex, snap.bypassed);
                if (snap.state.getSize() > 0) {
                    if (auto plugin = insert->getPlugin(slotIndex))
                        plugin->setStateInformation(snap.state.getData(), (int)snap.state.getSize());
                }
                ++state->index;
                if (auto next = state->advance)
                    next();
                else if (state->inFlight)
                    state->inFlight->store(false);
            });
    };
    auto first = state->advance;
    if (first)
        first();
}

void SonobusAudioProcessor::restoreSharedAux2InsertIfReady(bool forceReplace)
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = pluginRestoreAlive;
        MessageManager::callAsync([this, alive, forceReplace] {
            if (alive->load())
                restoreSharedAux2InsertIfReady(forceReplace);
        });
        return;
    }
    if (forceReplace && mSharedAux2Rack) {
        mSharedAux2Rack->clear();
        sharedAux2Restoring->store(false);
    }
    if (getSampleRate() <= 0 || currSamplesPerBlock <= 0)
        return;
    if (sharedAux2Restoring->load())
        return;
    std::vector<roomeffectpresets::SlotSnapshot> slots;
    {
        std::lock_guard<std::mutex> guard(sharedAux2SnapshotMutex);
        if (savedSharedAux2Slots)
            slots = *savedSharedAux2Slots;
    }
    if (slots.empty() || !mSharedAux2Rack || (!forceReplace && mSharedAux2Rack->occupiedCount() > 0))
        return;
    sharedAux2Restoring->store(true);
    restoreInsertChainAsync(mSharedAux2Rack, std::move(slots), pluginRestoreAlive, sharedAux2Generation,
                            sharedAux2Restoring);
}

void SonobusAudioProcessor::restoreSelfStreamInsertIfReady(bool forceReplace)
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = pluginRestoreAlive;
        MessageManager::callAsync([this, alive, forceReplace] {
            if (alive->load())
                restoreSelfStreamInsertIfReady(forceReplace);
        });
        return;
    }
    if (forceReplace && selfStreamInsert) {
        selfStreamInsert->clear();
        selfStreamInsertRestoring->store(false);
    }
    if (getSampleRate() <= 0 || currSamplesPerBlock <= 0)
        return;
    if (selfStreamInsertRestoring->load())
        return;
    std::vector<roomeffectpresets::SlotSnapshot> slots;
    {
        std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
        if (savedSelfStreamInsertSlots)
            slots = *savedSelfStreamInsertSlots;
    }
    if (slots.empty() || !selfStreamInsert || (!forceReplace && selfStreamInsert->occupiedCount() > 0))
        return;
    selfStreamInsertRestoring->store(true);
    restoreInsertChainAsync(selfStreamInsert, std::move(slots), pluginRestoreAlive, selfStreamInsertGeneration,
                            selfStreamInsertRestoring);
}

void SonobusAudioProcessor::captureMasterInsertSnapshots()
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return;
    std::vector<roomeffectpresets::SlotSnapshot> preSlots;
    std::vector<roomeffectpresets::SlotSnapshot> postSlots;
    if (masterInsert)
        preSlots = roomeffectpresets::captureInsert(*masterInsert, {}).slots;
    if (masterPostInsert)
        postSlots = roomeffectpresets::captureInsert(*masterPostInsert, {}).slots;
    auto sharedPre = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(preSlots));
    auto sharedPost = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(postSlots));
    std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
    savedMasterPreInsertSlots = std::move(sharedPre);
    savedMasterPostInsertSlots = std::move(sharedPost);
}

void SonobusAudioProcessor::notifyMasterInsertStateChanged()
{
    captureMasterInsertSnapshots();
    notifyPluginStateChanged();
}

void SonobusAudioProcessor::restoreSavedMasterInsertsIfReady(bool forceReplace)
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = pluginRestoreAlive;
        MessageManager::callAsync([this, alive, forceReplace] {
            if (alive->load())
                restoreSavedMasterInsertsIfReady(forceReplace);
        });
        return;
    }
    if (forceReplace) {
        // Loading a new state replaces existing master chains even before the
        // audio device is prepared (or when the new state is empty).
        if (masterInsert) {
            masterInsert->clear();
            masterInsertRestoring->store(false);
        }
        if (masterPostInsert) {
            masterPostInsert->clear();
            masterPostInsertRestoring->store(false);
        }
    }
    if (getSampleRate() <= 0 || currSamplesPerBlock <= 0)
        return;

    const auto restoreOne = [&](const std::shared_ptr<roompeerreceive::Insert>& insert,
                                std::shared_ptr<std::atomic<uint64_t>> generation,
                                std::shared_ptr<std::atomic<bool>> restoring, const SlotSnapshotListPtr& savedSlots) {
        if (!insert || restoring->load())
            return;
        std::vector<roomeffectpresets::SlotSnapshot> slots;
        {
            std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
            if (savedSlots)
                slots = *savedSlots;
        }
        if (slots.empty() || (!forceReplace && insert->occupiedCount() > 0))
            return;
        restoring->store(true);
        restoreInsertChainAsync(insert, std::move(slots), pluginRestoreAlive, generation, restoring);
    };
    restoreOne(masterInsert, masterInsertGeneration, masterInsertRestoring, savedMasterPreInsertSlots);
    restoreOne(masterPostInsert, masterPostInsertGeneration, masterPostInsertRestoring, savedMasterPostInsertSlots);
}

ValueTree AooServerConnectionInfo::getValueTree() const
{
    ValueTree item(recentsItemKey);

    item.setProperty("userName", userName, nullptr);
    item.setProperty("userPassword", userPassword, nullptr);
    item.setProperty("groupName", groupName, nullptr);
    item.setProperty("groupPassword", groupPassword, nullptr);
    item.setProperty("serverHost", serverHost, nullptr);
    item.setProperty("serverPort", serverPort, nullptr);
    item.setProperty("roomTitle", roomTitle, nullptr);
    item.setProperty("timestamp", timestamp, nullptr);
    item.setProperty("groupIsPublic", groupIsPublic, nullptr);

    return item;
}

void AooServerConnectionInfo::setFromValueTree(const ValueTree& item)
{
    userName = item.getProperty("userName", userName);
    userPassword = item.getProperty("userPassword", userPassword);
    groupName = item.getProperty("groupName", groupName);
    groupPassword = item.getProperty("groupPassword", groupPassword);
    serverHost = item.getProperty("serverHost", serverHost);
    serverPort = item.getProperty("serverPort", serverPort);
    roomTitle = item.getProperty("roomTitle", roomTitle);
    timestamp = item.getProperty("timestamp", timestamp);
    groupIsPublic = item.getProperty("groupIsPublic", groupIsPublic);
}

static String videoLinkInfoKey("VideoLinkInfo");

static String videoLinkRoomModeKey("roomMode");

static String videoLinkShowNamesKey("showNames");

static String videoLinkExtraParamsKey("extraParams");

static String videoLinkBeDirectorKey("beDir");

static String videoLinkLargeShareKey("largeShare");

static String videoLinkPushViewModeKey("pushViewMode");

static String videoLinkScreenShareParamsKey("screenShare");

ValueTree SonobusAudioProcessor::VideoLinkInfo::getValueTree() const
{
    ValueTree item(videoLinkInfoKey);

    item.setProperty(videoLinkRoomModeKey, roomMode, nullptr);
    item.setProperty(videoLinkShowNamesKey, showNames, nullptr);
    item.setProperty(videoLinkScreenShareParamsKey, screenShareMode, nullptr);
    item.setProperty(videoLinkExtraParamsKey, extraParams, nullptr);
    item.setProperty(videoLinkBeDirectorKey, beDirector, nullptr);
    item.setProperty(videoLinkLargeShareKey, largeShare, nullptr);
    item.setProperty(videoLinkPushViewModeKey, pushViewMode, nullptr);

    return item;
}

void SonobusAudioProcessor::VideoLinkInfo::setFromValueTree(const ValueTree& item)
{
    roomMode = item.getProperty(videoLinkRoomModeKey, roomMode);
    showNames = item.getProperty(videoLinkShowNamesKey, showNames);
    screenShareMode = item.getProperty(videoLinkScreenShareParamsKey, screenShareMode);
    extraParams = item.getProperty(videoLinkExtraParamsKey, extraParams);
    beDirector = item.getProperty(videoLinkBeDirectorKey, beDirector);
    largeShare = item.getProperty(videoLinkLargeShareKey, largeShare);
    pushViewMode = item.getProperty(videoLinkPushViewModeKey, pushViewMode);
}

struct SonobusAudioProcessor::PersistentStateSnapshot::Data {
    ValueTree baseState;
    bool includeCache = true;
    SlotSnapshotListPtr sharedAux2Slots;
    SlotSnapshotPtr sharedReverbPlugin;
    SlotSnapshotListPtr selfStreamInsertSlots;
    SlotSnapshotListPtr masterPreInsertSlots;
    SlotSnapshotListPtr masterPostInsertSlots;
    std::vector<PeerStateCache> peerCaches;
};

ValueTree SonobusAudioProcessor::PersistentStateSnapshot::materializeValueTree() const
{
    if (!data || !data->baseState.isValid())
        return {};

    auto tempstate = data->baseState.createCopy();
    ValueTree extraTree = tempstate.getOrCreateChildWithName(extraStateCollectionKey, nullptr);

    const auto writeSlots = [&](const String& key, const String& rootTag, const SlotSnapshotListPtr& slots) {
        if (slots && !slots->empty()) {
            const auto xml = roomeffectpresets::slotsToXmlString(*slots, rootTag);
            if (xml.isNotEmpty())
                extraTree.setProperty(key, xml, nullptr);
            else
                extraTree.removeProperty(key, nullptr);
        } else {
            extraTree.removeProperty(key, nullptr);
        }
    };

    writeSlots(sharedAux2RackKey, "SharedAux2Rack", data->sharedAux2Slots);

    bool wroteSharedReverb = false;
    if (data->sharedReverbPlugin) {
        if (auto xml = roomeffectpresets::slotToXml(*data->sharedReverbPlugin, 0)) {
            extraTree.setProperty(sharedReverbPluginKey, xml->toString(), nullptr);
            wroteSharedReverb = true;
        }
    }
    if (!wroteSharedReverb)
        extraTree.removeProperty(sharedReverbPluginKey, nullptr);

    writeSlots(selfStreamInsertKey, "SelfStreamInsert", data->selfStreamInsertSlots);
    writeSlots(masterPreInsertKey, "MasterPreInsert", data->masterPreInsertSlots);
    writeSlots(masterPostInsertKey, "MasterPostInsert", data->masterPostInsertSlots);

    ValueTree peerCacheTree = tempstate.getOrCreateChildWithName(peerStateCacheMapKey, nullptr);
    if (data->includeCache) {
        peerCacheTree.removeAllChildren(nullptr);
        for (const auto& info : data->peerCaches)
            peerCacheTree.appendChild(info.getValueTree(), nullptr);
    } else {
        tempstate.removeChild(peerCacheTree, nullptr);
    }

    return tempstate;
}

String SonobusAudioProcessor::PersistentStateSnapshot::toXmlString(const XmlElement::TextFormat& format) const
{
    auto tree = materializeValueTree();
    if (!tree.isValid())
        return {};
    return tree.toXmlString(format);
}

SonobusAudioProcessor::PersistentStateSnapshot
SonobusAudioProcessor::capturePersistentStateSnapshot(bool includecache, bool includeInputGroups,
                                                      bool forceLivePluginCapture)
{
    struct ScopedDirtySuppress {
        std::atomic<bool>& flag;
        explicit ScopedDirtySuppress(std::atomic<bool>& f) : flag(f) { flag.store(true, std::memory_order_release); }
        ~ScopedDirtySuppress() { flag.store(false, std::memory_order_release); }
    } suppressGuard(suppressPersistentStateDirty);

    auto* mm = MessageManager::getInstanceWithoutCreating();
    const bool onMessageThread = (!mm || mm->isThisTheMessageThread());

    bool shouldCaptureLivePlugins = false;
    if (onMessageThread) {
        shouldCaptureLivePlugins = forceLivePluginCapture || persistentDirtyTracker.hasPluginsDirty();
        if (!shouldCaptureLivePlugins && persistentFingerprintInitialized.load(std::memory_order_acquire) &&
            computeInsertFingerprint() != lastInsertFingerprint) {
            shouldCaptureLivePlugins = true;
        }
    }

    if (includecache && includeInputGroups) {
        persistentDirtyTracker.consume(shouldCaptureLivePlugins ? PersistentStateDirtyLayer::All
                                                                : PersistentStateDirtyLayer::Params);
    }

    auto snap = std::make_shared<PersistentStateSnapshot::Data>();
    snap->includeCache = includecache;

    auto tempstate = mState.copyState();

    ValueTree recentsTree = tempstate.getOrCreateChildWithName(recentsCollectionKey, nullptr);

    if (includecache) {
        // update state with our recents info
        recentsTree.removeAllChildren(nullptr);
        for (auto& info : mRecentConnectionInfos) {
            recentsTree.appendChild(info.getValueTree(), nullptr);
        }
    } else {
        tempstate.removeChild(recentsTree, nullptr);
    }

    ValueTree extraTree = tempstate.getOrCreateChildWithName(extraStateCollectionKey, nullptr);
    // update state with our recents info
    extraTree.removeAllChildren(nullptr);
    extraTree.setProperty(useSpecificUdpPortKey, mUseSpecificUdpPort, nullptr);
    extraTree.setProperty(changeQualForAllKey, mChangingDefaultAudioCodecChangesAll, nullptr);
    extraTree.setProperty(changeRecvQualForAllKey, mChangingDefaultRecvAudioCodecChangesAll, nullptr);
    extraTree.setProperty(defRecordOptionsKey, var((int)mDefaultRecordingOptions), nullptr);
    extraTree.setProperty(defRecordFormatKey, var((int)mDefaultRecordingFormat), nullptr);
    extraTree.setProperty(defRecordBitsKey, var((int)mDefaultRecordingBitsPerSample), nullptr);
    extraTree.setProperty(recordSelfPreFxKey, mRecordInputPreFX.load(std::memory_order_relaxed), nullptr);
    extraTree.setProperty(recordSelfSilenceMutedKey, mRecordInputSilenceWhenMuted.load(std::memory_order_relaxed),
                          nullptr);
    extraTree.setProperty(recordFinishOpenKey, mRecordFinishOpens, nullptr);

    if (mDefaultRecordDir.isLocalFile()) {
        // backwards compat
        extraTree.setProperty(defRecordDirKey, mDefaultRecordDir.getLocalFile().getFullPathName(), nullptr);
    }
    extraTree.setProperty(defRecordDirURLKey, mDefaultRecordDir.toString(false), nullptr);

    extraTree.setProperty(lastBrowseDirKey, mLastBrowseDir, nullptr);
    extraTree.setProperty(sliderSnapKey, mSliderSnapToMouse, nullptr);
    extraTree.setProperty(peerDisplayModeKey, var((int)mPeerDisplayMode), nullptr);
    extraTree.setProperty(lastChatWidthKey, var((int)mLastChatWidth), nullptr);
    extraTree.setProperty(lastChatShownKey, mLastChatShown, nullptr);
    extraTree.setProperty(chatFontSizeOffsetKey, var((int)mChatFontSizeOffset), nullptr);
    extraTree.setProperty(chatUseFixedWidthFontKey, mChatUseFixedWidthFont, nullptr);
    extraTree.setProperty(linkMonitoringDelayTimesKey, mLinkMonitoringDelayTimes, nullptr);
    extraTree.setProperty(lastUsernameKey, getCurrentUsername(), nullptr);
    extraTree.setProperty(roomServerAddressKey, getRoomServerAddress(), nullptr);
    extraTree.setProperty(liveModeEnabledKey, isLiveModeEnabled(), nullptr);
    extraTree.setProperty(aooServerEnabledKey, isAooServerEnabled(), nullptr);
    extraTree.setProperty(sharedReverbSendMutedKey, isSharedReverbSendMuted(), nullptr);
    extraTree.setProperty(sharedReverbBypassedKey, isSharedReverbBypassed(), nullptr);
    extraTree.setProperty(sharedReverbHearEnabledKey, isSharedReverbHearEnabled(), nullptr);
    extraTree.setProperty(sharedReverbLevelKey, (double)sharedReverbLevel.get(), nullptr);
    extraTree.setProperty(sharedReverbWetOnlyKey, isSharedReverbWetOnlyConfirmed(), nullptr);
    extraTree.setProperty(sharedReverbPreFaderKey, isSharedReverbPreFader(), nullptr);
    extraTree.setProperty(masterLimiterEnabledKey, isMasterLimiterEnabled(), nullptr);
    extraTree.setProperty(masterLimiterThresholdDbKey, (double)getMasterLimiterThresholdDb(), nullptr);
    extraTree.setProperty(masterLimiterCeilingDbKey, (double)getMasterLimiterCeilingDb(), nullptr);
    extraTree.setProperty(masterInsertTargetKey, (int)getMasterInsertTarget(), nullptr);
    extraTree.setProperty(masterMonitorStreamMixKey, isMasterMonitorStreamMixEnabled(), nullptr);
    extraTree.setProperty(mixerInsertWellHeightKey, mixerInsertWellHeight, nullptr);
    extraTree.setProperty(mixerInputBayCollapsedKey, mixerInputBayCollapsed, nullptr);
    extraTree.setProperty(mixerInputBayWidthKey, mixerInputBayWidth, nullptr);
    extraTree.setProperty(mixerLiveSmoothEnabledKey, mixerLiveSmoothEnabled, nullptr);
    extraTree.setProperty(mixerLiveSmoothDurationMsKey, mixerLiveSmoothDurationMs, nullptr);
    extraTree.setProperty(avatarCoachSeenKey, avatarCoachSeen, nullptr);
    extraTree.setProperty(mixerMetronomeModuleVisibleKey, mixerMetronomeModuleVisible, nullptr);
    extraTree.setProperty(mixerBackingModuleVisibleKey, mixerBackingModuleVisible, nullptr);
    extraTree.setProperty(mixerSharedReverbModuleVisibleKey, mixerSharedReverbModuleVisible, nullptr);
    extraTree.setProperty(mixerSharedReverbModuleExplicitKey, mixerSharedReverbModuleExplicit, nullptr);
    extraTree.setProperty(mixerAux2ModuleVisibleKey, mixerAux2ModuleVisible, nullptr);
    extraTree.setProperty(mixerModulesCoachSeenKey, mixerModulesCoachSeen, nullptr);
    extraTree.setProperty(vcaGroupGainsKey, String(vcaBank.serializeGains()), nullptr);
    extraTree.setProperty(vcaGroupMutesKey, String(vcaBank.serializeMutes()), nullptr);
    extraTree.setProperty(selfStreamVcaGroupKey, getSelfStreamVcaGroup(), nullptr);
    extraTree.setProperty(cueMixModeEnabledKey, isCueMixModeEnabled(), nullptr);
    extraTree.setProperty(cueMasterOffsetGainKey, (double)getCueMasterOffsetGain(), nullptr);
    extraTree.setProperty(sharedAux2NameKey, getSharedAux2Name(), nullptr);
    extraTree.setProperty(sharedAux2ReturnGainKey, (double)getSharedAux2ReturnGain(), nullptr);
    extraTree.setProperty(sharedAux2MutedKey, isSharedAux2Muted(), nullptr);
    extraTree.setProperty(sharedAux2SoloedKey, isSharedAux2Soloed(), nullptr);
    extraTree.setProperty(sharedAux2BypassedKey, isSharedAux2Bypassed(), nullptr);
    extraTree.setProperty(sharedAux2ToMonitorKey, isSharedAux2ToMonitor(), nullptr);
    extraTree.setProperty(sharedAux2ToStreamKey, isSharedAux2ToStream(), nullptr);
    extraTree.setProperty(sharedAux2SelfSendGainKey, (double)getSelfSharedAux2SendGain(), nullptr);
    extraTree.setProperty(inputChannelGainsKey, String(inputChannelGain.serialize()), nullptr);
    {
        const auto dyn = inputDynamics.getParams();
        extraTree.setProperty(inputDynGateEnabledKey, dyn.gateEnabled, nullptr);
        extraTree.setProperty(inputDynGateThreshDbKey, (double)dyn.gateThresholdDb, nullptr);
        extraTree.setProperty(inputDynGateRatioKey, (double)dyn.gateRatio, nullptr);
        extraTree.setProperty(inputDynGateAttackMsKey, (double)dyn.gateAttackMs, nullptr);
        extraTree.setProperty(inputDynGateReleaseMsKey, (double)dyn.gateReleaseMs, nullptr);
        extraTree.setProperty(inputDynCompEnabledKey, dyn.compEnabled, nullptr);
        extraTree.setProperty(inputDynCompThreshDbKey, (double)dyn.compThresholdDb, nullptr);
        extraTree.setProperty(inputDynCompRatioKey, (double)dyn.compRatio, nullptr);
        extraTree.setProperty(inputDynCompAttackMsKey, (double)dyn.compAttackMs, nullptr);
        extraTree.setProperty(inputDynCompReleaseMsKey, (double)dyn.compReleaseMs, nullptr);
        extraTree.setProperty(inputDynCompMakeupDbKey, (double)dyn.compMakeupDb, nullptr);
    }

    if (shouldCaptureLivePlugins) {
        {
            SlotSnapshotListPtr aux2Slots;
            if (mSharedAux2Rack) {
                auto captured = roomeffectpresets::captureInsert(*mSharedAux2Rack, {});
                aux2Slots =
                    std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(captured.slots));
            }
            {
                std::lock_guard<std::mutex> guard(sharedAux2SnapshotMutex);
                savedSharedAux2Slots = aux2Slots;
            }
            snap->sharedAux2Slots = std::move(aux2Slots);
        }
        {
            AudioPluginInstance* instance = sharedReverbHostPlugin.getForEditorOnMessageThread();
            if (instance) {
                auto live = std::make_shared<roomeffectpresets::SlotSnapshot>();
                live->description = instance->getPluginDescription();
                instance->getStateInformation(live->state);
                {
                    const ScopedLock savedLock(sharedReverbSavedLock);
                    savedSharedReverbPlugin = live;
                }
                snap->sharedReverbPlugin = std::move(live);
            } else {
                const ScopedLock savedLock(sharedReverbSavedLock);
                snap->sharedReverbPlugin = savedSharedReverbPlugin;
            }
        }
        {
            SlotSnapshotListPtr selfSlots;
            if (selfStreamInsert) {
                auto captured = roomeffectpresets::captureInsert(*selfStreamInsert, {});
                selfSlots =
                    std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(captured.slots));
            }
            {
                std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
                savedSelfStreamInsertSlots = selfSlots;
            }
            snap->selfStreamInsertSlots = std::move(selfSlots);
        }
        {
            captureMasterInsertSnapshots();
            std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
            snap->masterPreInsertSlots = savedMasterPreInsertSlots;
            snap->masterPostInsertSlots = savedMasterPostInsertSlots;
        }
    } else {
        {
            std::lock_guard<std::mutex> guard(sharedAux2SnapshotMutex);
            snap->sharedAux2Slots = savedSharedAux2Slots;
        }
        {
            const ScopedLock savedLock(sharedReverbSavedLock);
            snap->sharedReverbPlugin = savedSharedReverbPlugin;
        }
        {
            std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
            snap->selfStreamInsertSlots = savedSelfStreamInsertSlots;
        }
        {
            std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
            snap->masterPreInsertSlots = savedMasterPreInsertSlots;
            snap->masterPostInsertSlots = savedMasterPostInsertSlots;
        }
    }

    extraTree.setProperty(langOverrideCodeKey, mLangOverrideCode, nullptr);
    extraTree.setProperty(uiScaleFactorKey, (double)mUiScaleFactor, nullptr);
    extraTree.setProperty(lastWindowWidthKey, var((int)mPluginWindowWidth), nullptr);
    extraTree.setProperty(lastWindowHeightKey, var((int)mPluginWindowHeight), nullptr);
    extraTree.setProperty(autoresizeDropRateThreshKey, var((float)mAutoresizeDropRateThresh), nullptr);
    extraTree.setProperty(reconnectServerLossKey, mReconnectAfterServerLoss.get(), nullptr);

    extraTree.appendChild(mVideoLinkInfo.getValueTree(), nullptr);

    ValueTree inputChannelGroupsTree = tempstate.getOrCreateChildWithName(inputChannelGroupsStateKey, nullptr);
    if (includeInputGroups) {
        inputChannelGroupsTree.removeAllChildren(nullptr);
        inputChannelGroupsTree.setProperty(numChanGroupsKey, mInputChannelGroupCount, nullptr);

        for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
            inputChannelGroupsTree.appendChild(mInputChannelGroups[i].params.getValueTree(), nullptr);
        }
    } else {
        tempstate.removeChild(inputChannelGroupsTree, nullptr);
    }

    ValueTree extraChannelGroupsTree = tempstate.getOrCreateChildWithName(extraChannelGroupsStateKey, nullptr);
    extraChannelGroupsTree.removeAllChildren(nullptr);

    auto metcg = mMetChannelGroup.params.getValueTree();
    metcg.setProperty("chgID", "met", nullptr);
    extraChannelGroupsTree.appendChild(metcg, nullptr);

    if (includecache) {
        if (onMessageThread) {
            const ScopedReadLock peersLock(mCoreLock);
            for (auto* peer : mRemotePeers) {
                if (peer && peer->userName.isNotEmpty())
                    commitCacheForPeer(peer, shouldCaptureLivePlugins);
            }
        }
        const ScopedLock cacheLock(mPeerStateCacheLock);
        snap->peerCaches.reserve(mPeerStateCacheMap.size());
        for (const auto& info : mPeerStateCacheMap)
            snap->peerCaches.push_back(info.second);
    }

    snap->baseState = std::move(tempstate);

    if (onMessageThread) {
        if (shouldCaptureLivePlugins) {
            resetPersistentStateTracking();
        } else {
            lastParamFingerprint = computeParamFingerprint();
            if (!persistentFingerprintInitialized.load(std::memory_order_acquire)) {
                lastInsertFingerprint = computeInsertFingerprint();
                persistentFingerprintInitialized.store(true, std::memory_order_release);
            }
        }
    }

    return PersistentStateSnapshot{std::move(snap)};
}

void SonobusAudioProcessor::getStateInformationWithOptions(MemoryBlock& destData, bool includecache,
                                                           bool includeInputGroups, bool xmlformat,
                                                           bool forceLivePluginCapture)
{
    MemoryOutputStream stream(destData, false);
    const auto snapshot = capturePersistentStateSnapshot(includecache, includeInputGroups, forceLivePluginCapture);

    if (xmlformat) {
        stream.writeString(snapshot.toXmlString(XmlElement::TextFormat()));
    } else {
        auto tree = snapshot.materializeValueTree();
        if (tree.isValid())
            tree.writeToStream(stream);
    }
}

//==============================================================================
void SonobusAudioProcessor::getStateInformation(MemoryBlock& destData)
{
    getStateInformationWithOptions(destData, true);
}

void SonobusAudioProcessor::setStateInformationWithOptions(const void* data, int sizeInBytes, bool includecache,
                                                           bool includeInputGroups, bool xmlformat,
                                                           bool allowAutoReconnect)
{
    // You should use this method to restore your parameters from this memory block,
    // whose contents will have been created by the getStateInformation() call.
    suppressPersistentStateDirty.store(true, std::memory_order_release);
    ValueTree tree;

    if (xmlformat) {
        tree = ValueTree::fromXml(String::createStringFromData(data, sizeInBytes));
    } else {
        tree = ValueTree::readFromData(data, sizeInBytes);
    }

    if (tree.isValid()) {
        mState.state = tree;

        DBG("SETSTATE: " << mState.state.toXmlString());

        ValueTree extraTree = mState.state.getChildWithName(extraStateCollectionKey);
        setSharedReverbSendMuted((bool)extraTree.getProperty(sharedReverbSendMutedKey, false));
        setSharedReverbBypassed((bool)extraTree.getProperty(sharedReverbBypassedKey, false));
        setSharedReverbHearEnabled((bool)extraTree.getProperty(sharedReverbHearEnabledKey, true));
        const float rawSharedReverbLevel = (float)(double)extraTree.getProperty(sharedReverbLevelKey, 0.5);
        sharedReverbLevel = std::isfinite(rawSharedReverbLevel) ? jlimit(0.0f, 1.0f, rawSharedReverbLevel) : 0.5f;
        setSharedReverbWetOnlyConfirmed((bool)extraTree.getProperty(sharedReverbWetOnlyKey, false));
        setSharedReverbPreFader((bool)extraTree.getProperty(sharedReverbPreFaderKey, false));
        {
            const float rawThresholdDb = (float)(double)extraTree.getProperty(masterLimiterThresholdDbKey, -1.0);
            const float rawCeilingDb = (float)(double)extraTree.getProperty(masterLimiterCeilingDbKey, -0.2);
            const auto clamped =
                RoomSafetyGuard::SoftLimiter::clampParams({(bool)extraTree.getProperty(masterLimiterEnabledKey, true),
                                                           std::isfinite(rawThresholdDb) ? rawThresholdDb : -1.0f,
                                                           std::isfinite(rawCeilingDb) ? rawCeilingDb : -0.2f});
            masterLimiterEnabled.store(clamped.enabled, std::memory_order_release);
            masterLimiterThresholdDb.store(clamped.thresholdDb, std::memory_order_release);
            masterLimiterCeilingDb.store(clamped.ceilingDb, std::memory_order_release);
            const int targetInt = (int)extraTree.getProperty(masterInsertTargetKey, 0);
            masterInsertTarget.store(targetInt == static_cast<int>(MasterInsertTarget::LocalOutput) ? 1 : 0,
                                     std::memory_order_release);
            masterMonitorStreamMix.store((bool)extraTree.getProperty(masterMonitorStreamMixKey, false),
                                         std::memory_order_release);
        }
        {
            const String savedPluginXml = extraTree.getProperty(sharedReverbPluginKey, String()).toString();
            std::optional<roomeffectpresets::SlotSnapshot> restored;
            if (savedPluginXml.isNotEmpty()) {
                if (auto xml = juce::parseXML(savedPluginXml))
                    restored = roomeffectpresets::slotFromXml(*xml);
            }
            if (restored) {
                {
                    const ScopedLock savedLock(sharedReverbSavedLock);
                    savedSharedReverbPlugin = std::make_shared<const roomeffectpresets::SlotSnapshot>(*restored);
                }
                ++sharedReverbGeneration;
                if (sharedReverbHostPlugin.hasPlugin() &&
                    sharedReverbHostPlugin.getIdentifier() == restored->description.createIdentifierString()) {
                    if (restored->state.getSize() > 0) {
                        auto alive = sharedReverbAlive;
                        auto stateCopy = restored->state;
                        const uint64_t expectedGen = sharedReverbGeneration.load();
                        const String expectedId = restored->description.createIdentifierString();
                        MessageManager::callAsync([this, alive, stateCopy, expectedGen, expectedId] {
                            if (alive->load() && sharedReverbGeneration.load() == expectedGen &&
                                sharedReverbHostPlugin.getIdentifier() == expectedId) {
                                if (auto* instance = sharedReverbHostPlugin.getForEditorOnMessageThread())
                                    instance->setStateInformation(stateCopy.getData(), (int)stateCopy.getSize());
                            }
                        });
                    }
                } else {
                    // No plugin loaded, or a different plugin is loaded: replace the
                    // live plugin with the snapshot from the newly loaded state.
                    restoreSharedReverbSnapshotAsync(restored);
                }
            } else {
                // Missing/empty shared reverb state: clear any previously loaded plugin
                // and saved snapshot so stale plugin state cannot survive a reset/load.
                restoreSharedReverbSnapshotAsync(std::nullopt);
            }
        }
        {
            std::vector<roomeffectpresets::SlotSnapshot> selfSlots;
            const String selfXml = extraTree.getProperty(selfStreamInsertKey, String()).toString();
            if (selfXml.isNotEmpty())
                selfSlots = roomeffectpresets::slotsFromXmlString(selfXml);
            {
                auto sharedSelfSlots = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(selfSlots);
                std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
                savedSelfStreamInsertSlots = std::move(sharedSelfSlots);
            }
            selfStreamInsertGeneration->fetch_add(1);
            selfStreamInsertRestoring->store(false);
            if (!selfSlots.empty()) {
                restoreSelfStreamInsertIfReady(true);
            } else if (selfStreamInsert) {
                // Clearing self-stream chain on an empty state.
                auto alive = pluginRestoreAlive;
                const uint64_t expectedGen = selfStreamInsertGeneration->load();
                MessageManager::callAsync([this, alive, expectedGen] {
                    if (alive->load() && selfStreamInsertGeneration->load() == expectedGen && selfStreamInsert)
                        selfStreamInsert->clear();
                });
            }
        }
        {
            const auto prepareMasterChain = [&](const String& key,
                                                const std::shared_ptr<roompeerreceive::Insert>& insert,
                                                const std::shared_ptr<std::atomic<uint64_t>>& generation,
                                                const std::shared_ptr<std::atomic<bool>>& restoring,
                                                SlotSnapshotListPtr& savedSlots) {
                std::vector<roomeffectpresets::SlotSnapshot> slots;
                const String xml = extraTree.getProperty(key, String()).toString();
                if (xml.isNotEmpty())
                    slots = roomeffectpresets::slotsFromXmlString(xml);
                {
                    auto sharedSlots = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(slots);
                    std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
                    savedSlots = std::move(sharedSlots);
                }
                generation->fetch_add(1);
                restoring->store(false);
                if (slots.empty() && insert) {
                    auto alive = pluginRestoreAlive;
                    const uint64_t expectedGen = generation->load();
                    MessageManager::callAsync([this, alive, expectedGen, insert, generation] {
                        if (alive->load() && generation->load() == expectedGen && insert)
                            insert->clear();
                    });
                }
                return !slots.empty();
            };
            prepareMasterChain(masterPreInsertKey, masterInsert, masterInsertGeneration, masterInsertRestoring,
                               savedMasterPreInsertSlots);
            prepareMasterChain(masterPostInsertKey, masterPostInsert, masterPostInsertGeneration,
                               masterPostInsertRestoring, savedMasterPostInsertSlots);
            restoreSavedMasterInsertsIfReady(true);
        }
        if (includecache) {
            ValueTree recentsTree = mState.state.getChildWithName(recentsCollectionKey);
            if (recentsTree.isValid()) {
                const ScopedLock lock(mRecentsLock);
                mRecentConnectionInfos.clear();
                if (extraTree.hasProperty(roomServerAddressKey)) {
                    for (auto child : recentsTree) {
                        AooServerConnectionInfo info;
                        info.setFromValueTree(child);
                        mRecentConnectionInfos.add(info);
                    }
                }
            }
            pruneExpiredRecentServerConnectionInfos();
        }

        if (extraTree.isValid()) {
            int port = extraTree.getProperty(useSpecificUdpPortKey, mUseSpecificUdpPort);
            setUseSpecificUdpPort(port);

            bool chqual = extraTree.getProperty(changeQualForAllKey, mChangingDefaultAudioCodecChangesAll);
            setChangingDefaultAudioCodecSetsExisting(chqual);

            bool chrqual = extraTree.getProperty(changeRecvQualForAllKey, mChangingDefaultRecvAudioCodecChangesAll);
            setChangingDefaultRecvAudioCodecSetsExisting(chrqual);

            uint32 opts = (uint32)(int)extraTree.getProperty(defRecordOptionsKey, (int)mDefaultRecordingOptions);
            setDefaultRecordingOptions(opts);

            uint32 fmt = (uint32)(int)extraTree.getProperty(defRecordFormatKey, (int)mDefaultRecordingFormat);
            setDefaultRecordingFormat((RecordFileFormat)fmt);

            int bps = (uint32)(int)extraTree.getProperty(defRecordBitsKey, (int)mDefaultRecordingBitsPerSample);
            setDefaultRecordingBitsPerSample(bps);

            bool linkmon = extraTree.getProperty(linkMonitoringDelayTimesKey, mLinkMonitoringDelayTimes);
            setLinkMonitoringDelayTimes(linkmon);

            bool prefx = extraTree.getProperty(recordSelfPreFxKey, mRecordInputPreFX.load(std::memory_order_relaxed));
            setSelfRecordingPreFX(prefx);

            bool silmute = extraTree.getProperty(recordSelfSilenceMutedKey,
                                                 mRecordInputSilenceWhenMuted.load(std::memory_order_relaxed));
            setSelfRecordingSilenceWhenMuted(silmute);

            setRecordFinishOpens(extraTree.getProperty(recordFinishOpenKey, mRecordFinishOpens));

            String urlstr = extraTree.getProperty(defRecordDirURLKey, "");
            if (urlstr.isNotEmpty()) {
                // doublecheck it's a valid URL due to bad update
                auto url = URL(urlstr);
                if (url.getScheme().isEmpty()) {
                    // assume it's a file
                    DBG("Bad saved record URL: " << urlstr);
                    url = URL(File(urlstr));
                }
                setDefaultRecordingDirectory(url);
            } else {
                // backward compat (but not on android)
                String filestr = extraTree.getProperty(defRecordDirKey, "");
                if (filestr.isNotEmpty()) {
                    File recdir = File(filestr);
                    setDefaultRecordingDirectory(URL(recdir));
                }
            }

            setLastBrowseDirectory(extraTree.getProperty(lastBrowseDirKey, mLastBrowseDir));
            setSlidersSnapToMousePosition(extraTree.getProperty(sliderSnapKey, mSliderSnapToMouse));
            setMixerInsertWellHeight((int)extraTree.getProperty(mixerInsertWellHeightKey, mixerInsertWellHeight));
            setMixerInputBayCollapsed((bool)extraTree.getProperty(mixerInputBayCollapsedKey, mixerInputBayCollapsed));
            setMixerInputBayWidth((int)extraTree.getProperty(mixerInputBayWidthKey, mixerInputBayWidth));
            setLiveModeEnabled((bool)extraTree.getProperty(liveModeEnabledKey, isLiveModeEnabled()));
            setMixerLiveSmoothEnabled((bool)extraTree.getProperty(mixerLiveSmoothEnabledKey, mixerLiveSmoothEnabled));
            setMixerLiveSmoothDurationMs(
                (int)extraTree.getProperty(mixerLiveSmoothDurationMsKey, mixerLiveSmoothDurationMs));
            setAvatarCoachSeen((bool)extraTree.getProperty(avatarCoachSeenKey, avatarCoachSeen));
            setMixerMetronomeModuleVisible(
                (bool)extraTree.getProperty(mixerMetronomeModuleVisibleKey, mixerMetronomeModuleVisible));
            setMixerBackingModuleVisible(
                (bool)extraTree.getProperty(mixerBackingModuleVisibleKey, mixerBackingModuleVisible));
            mixerSharedReverbModuleVisible =
                (bool)extraTree.getProperty(mixerSharedReverbModuleVisibleKey, mixerSharedReverbModuleVisible);
            mixerSharedReverbModuleExplicit =
                (bool)extraTree.getProperty(mixerSharedReverbModuleExplicitKey, mixerSharedReverbModuleExplicit);
            setMixerAux2ModuleVisible(
                (bool)extraTree.getProperty(mixerAux2ModuleVisibleKey, mixerAux2ModuleVisible));
            setMixerModulesCoachSeen(
                (bool)extraTree.getProperty(mixerModulesCoachSeenKey, mixerModulesCoachSeen));
            if (extraTree.hasProperty(vcaGroupGainsKey))
                vcaBank.deserializeGains(extraTree.getProperty(vcaGroupGainsKey).toString().toStdString());
            if (extraTree.hasProperty(vcaGroupMutesKey))
                vcaBank.deserializeMutes(extraTree.getProperty(vcaGroupMutesKey).toString().toStdString());
            selfStreamVcaGroup.store(
                roomvca::clampGroupIndex((int)extraTree.getProperty(selfStreamVcaGroupKey, roomvca::kUnassigned)),
                std::memory_order_release);
            cueMixModeEnabled.store((bool)extraTree.getProperty(cueMixModeEnabledKey, false),
                                    std::memory_order_release);
            cueMasterOffsetGain.store(
                juce::jlimit(0.0f, 2.0f, (float)(double)extraTree.getProperty(cueMasterOffsetGainKey, 1.0)),
                std::memory_order_release);
            setSharedAux2Name(
                extraTree.getProperty(sharedAux2NameKey, String(roomsharedaux::kDefaultAux2Label)).toString());
            sharedAux2ReturnGain.store(
                roomsharedaux::clampReturnGain((float)(double)extraTree.getProperty(sharedAux2ReturnGainKey, 1.0)),
                std::memory_order_release);
            sharedAux2Muted.store((bool)extraTree.getProperty(sharedAux2MutedKey, false), std::memory_order_release);
            sharedAux2Soloed.store((bool)extraTree.getProperty(sharedAux2SoloedKey, false), std::memory_order_release);
            sharedAux2Bypassed.store((bool)extraTree.getProperty(sharedAux2BypassedKey, false),
                                     std::memory_order_release);
            sharedAux2ToMonitor.store((bool)extraTree.getProperty(sharedAux2ToMonitorKey, true),
                                      std::memory_order_release);
            sharedAux2ToStream.store((bool)extraTree.getProperty(sharedAux2ToStreamKey, true),
                                     std::memory_order_release);
            selfSharedAux2SendGain.store(
                roomsharedaux::clampSendGain((float)(double)extraTree.getProperty(sharedAux2SelfSendGainKey, 0.0)),
                std::memory_order_release);
            if (extraTree.hasProperty(inputChannelGainsKey))
                inputChannelGain.deserialize(extraTree.getProperty(inputChannelGainsKey).toString().toStdString());
            else
                inputChannelGain.resetAll();
            {
                roominput::InputDynamicsParams dyn;
                dyn.gateEnabled = (bool)extraTree.getProperty(inputDynGateEnabledKey, dyn.gateEnabled);
                dyn.gateThresholdDb =
                    (float)(double)extraTree.getProperty(inputDynGateThreshDbKey, (double)dyn.gateThresholdDb);
                dyn.gateRatio = (float)(double)extraTree.getProperty(inputDynGateRatioKey, (double)dyn.gateRatio);
                dyn.gateAttackMs =
                    (float)(double)extraTree.getProperty(inputDynGateAttackMsKey, (double)dyn.gateAttackMs);
                dyn.gateReleaseMs =
                    (float)(double)extraTree.getProperty(inputDynGateReleaseMsKey, (double)dyn.gateReleaseMs);
                dyn.compEnabled = (bool)extraTree.getProperty(inputDynCompEnabledKey, dyn.compEnabled);
                dyn.compThresholdDb =
                    (float)(double)extraTree.getProperty(inputDynCompThreshDbKey, (double)dyn.compThresholdDb);
                dyn.compRatio = (float)(double)extraTree.getProperty(inputDynCompRatioKey, (double)dyn.compRatio);
                dyn.compAttackMs =
                    (float)(double)extraTree.getProperty(inputDynCompAttackMsKey, (double)dyn.compAttackMs);
                dyn.compReleaseMs =
                    (float)(double)extraTree.getProperty(inputDynCompReleaseMsKey, (double)dyn.compReleaseMs);
                dyn.compMakeupDb =
                    (float)(double)extraTree.getProperty(inputDynCompMakeupDbKey, (double)dyn.compMakeupDb);
                inputDynamics.setParams(dyn);
            }
            if (extraTree.hasProperty(sharedAux2RackKey)) {
                const String aux2Xml = extraTree.getProperty(sharedAux2RackKey, String()).toString();
                if (aux2Xml.isNotEmpty()) {
                    auto loadedSlots = roomeffectpresets::slotsFromXmlString(aux2Xml);
                    {
                        auto sharedAux2 = std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(
                            std::move(loadedSlots));
                        std::lock_guard<std::mutex> guard(sharedAux2SnapshotMutex);
                        savedSharedAux2Slots = std::move(sharedAux2);
                    }
                    restoreSharedAux2InsertIfReady(true);
                }
            }
            setPeerDisplayMode((PeerDisplayMode)(int)extraTree.getProperty(peerDisplayModeKey, (int)mPeerDisplayMode));
            setLastChatWidth((int)extraTree.getProperty(lastChatWidthKey, (int)mLastChatWidth));
            setLastChatShown(extraTree.getProperty(lastChatShownKey, mLastChatShown));
            {
                const ScopedLock lock(mCurrentUsernameLock);
                mCurrentUsername = extraTree.getProperty(lastUsernameKey, mCurrentUsername);
                mRoomServerAddress = extraTree.getProperty(roomServerAddressKey, mRoomServerAddress);
            }
            setAooServerEnabled((bool)extraTree.getProperty(aooServerEnabledKey, false));
            mLangOverrideCode = extraTree.getProperty(langOverrideCodeKey, mLangOverrideCode);
            mUiScaleFactor =
                jlimit(0.75f, 2.0f, (float)extraTree.getProperty(uiScaleFactorKey, (double)mUiScaleFactor));
            setChatFontSizeOffset((int)extraTree.getProperty(chatFontSizeOffsetKey, (int)mChatFontSizeOffset));
            setChatUseFixedWidthFont(extraTree.getProperty(chatUseFixedWidthFontKey, mChatUseFixedWidthFont));
            ;

            setLastPluginBounds(
                juce::Rectangle<int>(0, 0, extraTree.getProperty(lastWindowWidthKey, (int)mPluginWindowWidth),
                                     extraTree.getProperty(lastWindowHeightKey, (int)mPluginWindowHeight)));

            setAutoresizeBufferDropRateThreshold(
                extraTree.getProperty(autoresizeDropRateThreshKey, (float)mAutoresizeDropRateThresh));

            setReconnectAfterServerLoss(extraTree.getProperty(reconnectServerLossKey, mReconnectAfterServerLoss.get()));

            ValueTree videoinfo = extraTree.getChildWithName(videoLinkInfoKey);
            if (videoinfo.isValid()) {
                mVideoLinkInfo.setFromValueTree(videoinfo);
            }
        }

        if (includeInputGroups) {
            ValueTree inputChannelGroupsTree = mState.state.getChildWithName(inputChannelGroupsStateKey);
            if (inputChannelGroupsTree.isValid()) {

                mInputChannelGroupCount =
                    inputChannelGroupsTree.getProperty(numChanGroupsKey, (int)mInputChannelGroupCount);

                int i = 0;
                for (auto channelGroupTree : inputChannelGroupsTree) {
                    if (!channelGroupTree.isValid())
                        continue;
                    if (i >= MAX_CHANGROUPS)
                        break;

                    mInputChannelGroups[i].params.setFromValueTree(channelGroupTree);

                    ++i;
                }
            }
        }

        ValueTree extraChannelGroupsTree = mState.state.getChildWithName(extraChannelGroupsStateKey);
        if (extraChannelGroupsTree.isValid()) {

            for (auto channelGroupTree : extraChannelGroupsTree) {
                if (!channelGroupTree.isValid())
                    continue;

                auto cid = channelGroupTree.getProperty("chgID");

                ChannelGroupParams params;
                params.setFromValueTree(channelGroupTree);

                if (cid == "met") {
                    mMetChannelGroup.params = params;
                    mMetChannelGroup.commitAllParams();
                    mRecMetChannelGroup.params = params;
                    mRecMetChannelGroup.commitAllParams();
                }
                // Silently ignore legacy "filepb" and "soundboard" channel groups when loading old XML state.
            }
        }

        if (includecache) {
            loadPeerCacheFromState();
        }

        // don't recover the metronome enable state, always default it to off
        mState.getParameter(paramMetEnabled)->setValueNotifyingHost(0.0f);

        // don't recover the recv mute either (actually recover it after all)
        // mState.getParameter(paramMainRecvMute)->setValueNotifyingHost(0.0f);

        // don't recover main solo
        mState.getParameter(paramMainMonitorSolo)->setValueNotifyingHost(0.0f);

        if (mFreshInit) {
            // only do initial auto reconnect on the first state restore

            if (allowAutoReconnect && getAutoReconnectToLast() && !isConnectedToServer()) {
                reconnectToMostRecent();
            }

            mFreshInit = false;
        }
    }
    suppressPersistentStateDirty.store(false, std::memory_order_release);
    persistentDirtyTracker.clear();
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); !mm || mm->isThisTheMessageThread())
        resetPersistentStateTracking();
}

void SonobusAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    setStateInformationWithOptions(data, sizeInBytes, true, true);
}

bool SonobusAudioProcessor::saveCurrentAsDefaultPluginSettings()
{
    MemoryBlock data;
    // as xml, with no cache, and no channel group stuff
    getStateInformationWithOptions(data, false, false, true);
    File defFile = getSupportDir().getChildFile("PluginDefault.xml");

    return defFile.replaceWithData(data.getData(), data.getSize());
}

bool SonobusAudioProcessor::loadDefaultPluginSettings()
{
    File defFile = getSupportDir().getChildFile("PluginDefault.xml");
    MemoryBlock data;
    if (defFile.loadFileAsData(data)) {
        // no cache, no channel group, xml
        setStateInformationWithOptions(data.getData(), (int)data.getSize(), false, false, true);
        return true;
    }
    return false;
}

void SonobusAudioProcessor::resetDefaultPluginSettings()
{
    // remove the default file
    File defFile = getSupportDir().getChildFile("PluginDefault.xml");
    defFile.deleteFile();
}

SonobusAudioProcessor::PeerStateCache::PeerStateCache()
{
    // set up up channel groups with default layout
    for (auto i = 0; i < MAX_CHANGROUPS; ++i) {
        channelGroupParams[i].chanStartIndex = i;
        channelGroupParams[i].numChannels = 1;
    }
}

ValueTree SonobusAudioProcessor::PeerStateCache::getValueTree() const
{
    ValueTree item(peerStateCacheKey);

    item.setProperty(peerNameKey, name, nullptr);
    item.setProperty(peerNetbufKey, netbuf, nullptr);
    item.setProperty(peerNetbufAutoKey, netbufauto, nullptr);
    item.setProperty(peerSendFormatKey, sendFormat, nullptr);
    item.setProperty(numChanGroupsKey, numChanGroups, nullptr);
    item.setProperty(peerLevelKey, mainGain, nullptr);
    item.setProperty(peerOrderPriorityKey, orderPriority, nullptr);

    ValueTree channelGroupsTree(channelGroupsStateKey);

    for (auto i = 0; i < numChanGroups && i < MAX_CHANGROUPS; ++i) {
        channelGroupsTree.appendChild(channelGroupParams[i].getValueTree(), nullptr);
    }

    item.appendChild(channelGroupsTree, nullptr);

    // multichan state
    ValueTree channelGroupsMultiTree(channelGroupsMultiStateKey);

    for (auto i = 0; i < numMultiChanGroups && i < MAX_CHANGROUPS; ++i) {
        channelGroupsMultiTree.appendChild(channelGroupMultiParams[i].getValueTree(), nullptr);
    }
    item.setProperty(numMultiChanGroupsKey, numMultiChanGroups, nullptr);
    item.setProperty(modifiedChanGroupsKey, modifiedChanGroups, nullptr);
    item.appendChild(channelGroupsMultiTree, nullptr);

    item.setProperty(peerSharedReverbTapModeKey, sharedReverbTapMode, nullptr);
    item.setProperty(peerSharedAux2SendGainKey, (double)sharedAux2SendGain, nullptr);
    item.setProperty(peerVcaGroupKey, vcaGroup, nullptr);
    item.setProperty(peerLastUsedTimeKey, lastUsedTimeMs, nullptr);
    if (receiveInsertSlots && !receiveInsertSlots->empty()) {
        const auto xml = roomeffectpresets::slotsToXmlString(*receiveInsertSlots, "ReceiveInsert");
        if (xml.isNotEmpty())
            item.setProperty(peerReceiveInsertKey, xml, nullptr);
    }

    return item;
}

void SonobusAudioProcessor::PeerStateCache::setFromValueTree(const ValueTree& item)
{
    name = item.getProperty(peerNameKey, name);
    netbuf = item.getProperty(peerNetbufKey, netbuf);
    netbufauto = item.getProperty(peerNetbufAutoKey, netbufauto);
    sendFormat = item.getProperty(peerSendFormatKey, sendFormat);
    numChanGroups =
        std::max(0, std::min((int)(MAX_CHANGROUPS - 1), (int)item.getProperty(numChanGroupsKey, numChanGroups)));

    mainGain = item.getProperty(peerLevelKey, mainGain);
    orderPriority = item.getProperty(peerOrderPriorityKey, orderPriority);

    // backwards compat (legacy CompressorState child is silently ignored)
    channelGroupParams[0].pan[0] = item.getProperty(peerMonoPanKey, channelGroupParams[0].pan[0]);
    channelGroupParams[0].panStereo[0] = item.getProperty(peerPan1Key, channelGroupParams[0].panStereo[0]);
    channelGroupParams[0].panStereo[1] = item.getProperty(peerPan2Key, channelGroupParams[0].panStereo[1]);
    channelGroupParams[0].panStereoHalfWidth =
        (channelGroupParams[0].panStereo[1] - channelGroupParams[0].panStereo[0]) * 0.5f;
    // end backwards compat

    // new state
    ValueTree channelGroupsTree = item.getChildWithName(channelGroupsStateKey);
    if (channelGroupsTree.isValid()) {

        int i = 0;
        for (auto channelGroupTree : channelGroupsTree) {
            if (!channelGroupTree.isValid())
                continue;
            if (i >= MAX_CHANGROUPS)
                break;

            channelGroupParams[i].setFromValueTree(channelGroupTree);
            ++i;
        }
    }

    // multistate
    numMultiChanGroups = std::max(
        0, std::min((int)(MAX_CHANGROUPS - 1), (int)item.getProperty(numMultiChanGroupsKey, numMultiChanGroups)));
    modifiedChanGroups = item.getProperty(modifiedChanGroupsKey, modifiedChanGroups);

    ValueTree channelGroupsMultiTree = item.getChildWithName(channelGroupsMultiStateKey);
    if (!channelGroupsMultiTree.isValid())
        channelGroupsMultiTree = item.getChildWithName(channelGroupsStateKey);
    if (channelGroupsMultiTree.isValid()) {

        int i = 0;
        for (auto channelGroupTree : channelGroupsMultiTree) {
            if (!channelGroupTree.isValid())
                continue;
            if (i >= MAX_CHANGROUPS)
                break;

            channelGroupMultiParams[i].setFromValueTree(channelGroupTree);
            ++i;
        }
    }

    sharedReverbTapMode = (int)item.getProperty(peerSharedReverbTapModeKey, sharedReverbTapMode);
    sharedAux2SendGain = roomsharedaux::clampSendGain(
        (float)(double)item.getProperty(peerSharedAux2SendGainKey, (double)sharedAux2SendGain));
    vcaGroup = roomvca::clampGroupIndex((int)item.getProperty(peerVcaGroupKey, vcaGroup));
    lastUsedTimeMs = (int64)item.getProperty(peerLastUsedTimeKey, lastUsedTimeMs);
    receiveInsertSlots.reset();
    const String insertXml = item.getProperty(peerReceiveInsertKey, String()).toString();
    if (insertXml.isNotEmpty()) {
        auto parsed = roomeffectpresets::slotsFromXmlString(insertXml);
        if (!parsed.empty())
            receiveInsertSlots =
                std::make_shared<const std::vector<roomeffectpresets::SlotSnapshot>>(std::move(parsed));
    }
}

void SonobusAudioProcessor::loadPeerCacheFromState()
{
    ValueTree peerCacheMapTree = mState.state.getChildWithName(peerStateCacheMapKey);
    if (peerCacheMapTree.isValid()) {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        mPeerStateCacheMap.clear();
        for (auto child : peerCacheMapTree) {
            PeerStateCache info;
            info.setFromValueTree(child);
            mPeerStateCacheMap.insert(PeerStateCacheMap::value_type(info.name, info));
        }
        roomeffectpresets::evictLeastRecentlyUsed(
            mPeerStateCacheMap, 64,
            [](const PeerStateCacheMap::value_type& entry) { return entry.second.lastUsedTimeMs; });
    }
}

void SonobusAudioProcessor::storePeerCacheToState()
{
    ValueTree peerCacheTree = mState.state.getOrCreateChildWithName(peerStateCacheMapKey, nullptr);
    // update state with our recents info
    peerCacheTree.removeAllChildren(nullptr);
    std::vector<ValueTree> cacheTrees;
    {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        for (auto& info : mPeerStateCacheMap)
            cacheTrees.push_back(info.second.getValueTree());
    }
    for (auto& tree : cacheTrees)
        peerCacheTree.appendChild(tree, nullptr);
}

void SonobusAudioProcessor::loadGlobalState()
{
    File file = mSupportDir.getChildFile("GlobalState.xml");

    if (!file.existsAsFile()) {
        return;
    }

    XmlDocument doc(file);
    auto tree = ValueTree::fromXml(*doc.getDocumentElement());

    if (tree.isValid()) {
        mGlobalState = tree;
    }
}

bool SonobusAudioProcessor::storeGlobalState()
{
    File file = mSupportDir.getChildFile("GlobalState.xml");

    // Make sure  the parent directory exists
    file.getParentDirectory().createDirectory();

    return mGlobalState.createXml()->writeTo(file);
}

bool SonobusAudioProcessor::isAddressBlocked(const String& ipaddr) const
{
    auto blocklist = mGlobalState.getChildWithName(blockedAddressesKey);
    if (!blocklist.isValid())
        return false;

    for (const auto& child : blocklist) {
        auto prop = child.getProperty(addressValueKey);
        if (prop.isString() && ipaddr == prop.toString()) {
            // is blocked
            return true;
        }
    }

    return false;
}

void SonobusAudioProcessor::addBlockedAddress(const String& ipaddr)
{
    auto blocklist = mGlobalState.getOrCreateChildWithName(blockedAddressesKey, nullptr);

    auto newchild = ValueTree(addressKey);
    newchild.setProperty(addressValueKey, ipaddr, nullptr);

    for (const auto& child : blocklist) {
        auto prop = child.getProperty(addressValueKey);
        if (prop.isString() && ipaddr == prop.toString()) {
            // already exists
            return;
        }
    }

    blocklist.appendChild(newchild, nullptr);

    storeGlobalState();
}

void SonobusAudioProcessor::removeBlockedAddress(const String& ipaddr)
{
    auto blocklist = mGlobalState.getOrCreateChildWithName(blockedAddressesKey, nullptr);

    if (blocklist.isValid()) {
        bool gotit = false;
        for (const auto& child : blocklist) {
            auto prop = child.getProperty(addressValueKey);
            if (prop.isString() && ipaddr == prop.toString()) {
                blocklist.removeChild(child, nullptr);
                gotit = true;
                break;
            }
        }

        if (gotit)
            storeGlobalState();
    }
}

StringArray SonobusAudioProcessor::getAllBlockedAddresses() const
{
    StringArray retlist;

    auto blocklist = mGlobalState.getChildWithName(blockedAddressesKey);
    if (blocklist.isValid()) {
        for (const auto& child : blocklist) {
            auto prop = child.getProperty(addressValueKey);
            if (prop.isString()) {
                auto val = prop.toString();
                if (val.isNotEmpty()) {
                    retlist.add(val);
                }
            }
        }
    }
    return retlist;
}

namespace
{
File mixSnapshotsDir()
{
    return roomplugins::dataDirectory().getChildFile(roommixsnapshot::kDirectoryName);
}
} // namespace

roommixsnapshot::MixSnapshotData SonobusAudioProcessor::captureMixSnapshot(const String& name) const
{
    roommixsnapshot::MixSnapshotData data;
    data.version = roommixsnapshot::kFormatVersion;
    data.name = name.trim().toStdString();
    data.roomHint = getCurrentJoinedGroup().toStdString();
    data.savedAtEpochMs = Time::currentTimeMillis();

    data.self.streamGain = getSelfStreamGain();
    data.self.streamPan = getSelfStreamPan();
    data.self.streamMuted = getSelfStreamMuted();
    data.self.streamAudition = getSelfStreamAudition();
    data.self.streamVcaGroup = getSelfStreamVcaGroup();
    data.self.sharedAux2SendGain = getSelfSharedAux2SendGain();

    data.buses.sharedReverbLevel = sharedReverbLevel.get();
    data.buses.sharedReverbHearEnabled = isSharedReverbHearEnabled();
    data.buses.sharedReverbSendMuted = isSharedReverbSendMuted();
    data.buses.sharedReverbBypassed = isSharedReverbBypassed();
    data.buses.sharedReverbPreFader = isSharedReverbPreFader();
    data.buses.sharedAux2ReturnGain = getSharedAux2ReturnGain();
    data.buses.sharedAux2Muted = isSharedAux2Muted();
    data.buses.sharedAux2Soloed = isSharedAux2Soloed();
    data.buses.sharedAux2Bypassed = isSharedAux2Bypassed();
    data.buses.sharedAux2ToMonitor = isSharedAux2ToMonitor();
    data.buses.sharedAux2ToStream = isSharedAux2ToStream();

    for (int i = 0; i < roommixsnapshot::kNumVcaGroups; ++i) {
        const auto idx = static_cast<size_t>(i);
        data.vca.gains[idx] = getVcaGroupGain(i);
        data.vca.mutes[idx] = isVcaGroupMuted(i);
    }

    const ScopedReadLock lock(mCoreLock);
    data.peers.reserve(static_cast<size_t>(mRemotePeers.size()));
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        const auto* peer = mRemotePeers.getUnchecked(i);
        if (!peer || peer->awaitingRoomRoster || peer->userName.isEmpty())
            continue;

        const bool canPan = peer->recvChannels > 0 && peer->numChanGroups > 0;
        const float pan =
            canPan ? roommixer::getParticipantPan(
                         peer->numChanGroups, [&](int group) { return peer->chanGroups[group].params.numChannels; },
                         [&](int group, int channel) { return getRemotePeerChannelPan(i, group, channel); })
                   : 0.0f;

        roommixsnapshot::PeerMixEntry entry;
        entry.userName = peer->userName.toStdString();
        entry.levelGain = peer->gain;
        entry.pan = pan;
        entry.muted = !peer->recvAllow;
        entry.soloed = peer->soloed;
        entry.sharedReverbTapMode = static_cast<int>(peer->sharedReverbTapMode.load(std::memory_order_relaxed));
        entry.sharedAux2SendGain = peer->sharedAux2SendGain.load(std::memory_order_relaxed);
        entry.vcaGroup = static_cast<int>(peer->vcaGroup.load(std::memory_order_relaxed));
        data.peers.push_back(std::move(entry));
    }

    return data;
}

int SonobusAudioProcessor::applyMixSnapshot(const roommixsnapshot::MixSnapshotData& snapshot, bool includeSelfAndBuses)
{
    if (includeSelfAndBuses) {
        setSelfStreamGain(snapshot.self.streamGain);
        setSelfStreamPan(snapshot.self.streamPan);
        setSelfStreamMuted(snapshot.self.streamMuted);
        setSelfStreamAudition(snapshot.self.streamAudition);
        setSelfStreamVcaGroup(snapshot.self.streamVcaGroup);
        setSelfSharedAux2SendGain(snapshot.self.sharedAux2SendGain);

        sharedReverbLevel = jlimit(0.0f, 1.0f, snapshot.buses.sharedReverbLevel);
        setSharedReverbHearEnabled(snapshot.buses.sharedReverbHearEnabled);
        setSharedReverbSendMuted(snapshot.buses.sharedReverbSendMuted);
        setSharedReverbBypassed(snapshot.buses.sharedReverbBypassed);
        setSharedReverbPreFader(snapshot.buses.sharedReverbPreFader);
        setSharedAux2ReturnGain(snapshot.buses.sharedAux2ReturnGain);
        setSharedAux2Muted(snapshot.buses.sharedAux2Muted);
        setSharedAux2Soloed(snapshot.buses.sharedAux2Soloed);
        setSharedAux2Bypassed(snapshot.buses.sharedAux2Bypassed);
        setSharedAux2ToMonitor(snapshot.buses.sharedAux2ToMonitor);
        setSharedAux2ToStream(snapshot.buses.sharedAux2ToStream);

        for (int i = 0; i < roommixsnapshot::kNumVcaGroups; ++i) {
            const auto idx = static_cast<size_t>(i);
            setVcaGroupGain(i, snapshot.vca.gains[idx]);
            setVcaGroupMuted(i, snapshot.vca.mutes[idx]);
        }
    }

    std::unordered_map<std::string, const roommixsnapshot::PeerMixEntry*> byUser;
    byUser.reserve(snapshot.peers.size());
    for (const auto& entry : snapshot.peers) {
        if (!entry.userName.empty())
            byUser.emplace(entry.userName, &entry);
    }

    std::vector<std::pair<std::weak_ptr<roompeerreceive::Insert>, const roommixsnapshot::PeerMixEntry*>> targets;
    {
        const ScopedReadLock lock(mCoreLock);
        targets.reserve(static_cast<size_t>(mRemotePeers.size()));
        for (int i = 0; i < mRemotePeers.size(); ++i) {
            const auto* peer = mRemotePeers.getUnchecked(i);
            if (!peer || peer->awaitingRoomRoster || peer->userName.isEmpty())
                continue;
            const auto it = byUser.find(peer->userName.toStdString());
            if (it != byUser.end())
                targets.emplace_back(peer->receiveInsert, it->second);
        }
    }

    int appliedCount = 0;
    for (const auto& [insertWeak, entry] : targets) {
        setMixerPeerControl(insertWeak, MixerControl::gain, static_cast<double>(entry->levelGain));
        setMixerPeerControl(insertWeak, MixerControl::pan, static_cast<double>(entry->pan));
        setMixerPeerControl(insertWeak, MixerControl::mute, entry->muted ? 1.0 : 0.0);
        setMixerPeerControl(insertWeak, MixerControl::solo, entry->soloed ? 1.0 : 0.0);
        setMixerPeerControl(insertWeak, MixerControl::vcaGroup, static_cast<double>(entry->vcaGroup));
        setMixerPeerControl(insertWeak, MixerControl::sharedAux2Send, static_cast<double>(entry->sharedAux2SendGain));

        const int clampedTap = jlimit(0, 2, entry->sharedReverbTapMode);
        {
            const ScopedReadLock lock(mCoreLock);
            for (int i = 0; i < mRemotePeers.size(); ++i) {
                auto* peer = mRemotePeers.getUnchecked(i);
                const auto& insert = peer->receiveInsert;
                if (!insertWeak.owner_before(insert) && !insert.owner_before(insertWeak)) {
                    peer->sharedReverbTapMode.store(static_cast<uint8_t>(clampedTap), std::memory_order_relaxed);
                    if (peer->userName.isNotEmpty()) {
                        const ScopedLock cacheLock(mPeerStateCacheLock);
                        auto found = mPeerStateCacheMap.find(peer->userName);
                        if (found != mPeerStateCacheMap.end()) {
                            found->second.sharedReverbTapMode = clampedTap;
                            found->second.lastUsedTimeMs = Time::currentTimeMillis();
                        }
                    }
                    break;
                }
            }
        }
        ++appliedCount;
    }

    if (includeSelfAndBuses || appliedCount > 0)
        markPersistentStateDirty();

    return appliedCount;
}

StringArray SonobusAudioProcessor::listMixSnapshots() const
{
    StringArray names;
    const File dir = mixSnapshotsDir();
    if (!dir.isDirectory())
        return names;

    for (const auto& file : dir.findChildFiles(File::findFiles, false, "*.xml")) {
        roommixsnapshot::MixSnapshotData data;
        if (roommixsnapshot::deserializeXml(file.loadFileAsString().toStdString(), data)) {
            const String n = String::fromUTF8(data.name.c_str()).trim();
            if (n.isNotEmpty())
                names.addIfNotAlreadyThere(n);
        }
    }
    names.sort(true);
    return names;
}

bool SonobusAudioProcessor::saveMixSnapshotToFile(const roommixsnapshot::MixSnapshotData& snapshot)
{
    const auto trimmedName = roommixsnapshot::trim(snapshot.name);
    if (trimmedName.empty())
        return false;

    const File dir = mixSnapshotsDir();
    if (!dir.isDirectory() && !dir.createDirectory())
        return false;

    roommixsnapshot::MixSnapshotData copy = snapshot;
    copy.name = trimmedName;
    if (copy.savedAtEpochMs <= 0)
        copy.savedAtEpochMs = Time::currentTimeMillis();

    const std::string xml = roommixsnapshot::serializeXml(copy);
    const String baseName = String::fromUTF8(roommixsnapshot::sanitizeFileName(trimmedName).c_str());
    const File target = dir.getChildFile(baseName + ".xml");
    return target.replaceWithText(String::fromUTF8(xml.c_str()), false, false, "\n");
}

bool SonobusAudioProcessor::loadMixSnapshotFromFile(const String& name,
                                                    roommixsnapshot::MixSnapshotData& outSnapshot) const
{
    const auto trimmed = roommixsnapshot::trim(name.toStdString());
    if (trimmed.empty())
        return false;

    const File dir = mixSnapshotsDir();
    if (!dir.isDirectory())
        return false;

    const File direct = dir.getChildFile(String::fromUTF8(roommixsnapshot::sanitizeFileName(trimmed).c_str()) + ".xml");
    if (direct.existsAsFile()) {
        if (roommixsnapshot::deserializeXml(direct.loadFileAsString().toStdString(), outSnapshot))
            return true;
    }

    for (const auto& file : dir.findChildFiles(File::findFiles, false, "*.xml")) {
        roommixsnapshot::MixSnapshotData data;
        if (roommixsnapshot::deserializeXml(file.loadFileAsString().toStdString(), data) && data.name == trimmed) {
            outSnapshot = std::move(data);
            return true;
        }
    }
    return false;
}

bool SonobusAudioProcessor::deleteMixSnapshotFile(const String& name)
{
    const auto trimmed = roommixsnapshot::trim(name.toStdString());
    if (trimmed.empty())
        return false;

    const File dir = mixSnapshotsDir();
    if (!dir.isDirectory())
        return false;

    const File direct = dir.getChildFile(String::fromUTF8(roommixsnapshot::sanitizeFileName(trimmed).c_str()) + ".xml");
    if (direct.existsAsFile())
        return direct.deleteFile();

    for (const auto& file : dir.findChildFiles(File::findFiles, false, "*.xml")) {
        roommixsnapshot::MixSnapshotData data;
        if (roommixsnapshot::deserializeXml(file.loadFileAsString().toStdString(), data) && data.name == trimmed) {
            return file.deleteFile();
        }
    }
    return false;
}
