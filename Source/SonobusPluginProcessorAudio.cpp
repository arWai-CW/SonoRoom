// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"

using namespace SonoAudio;

void SonobusAudioProcessor::setInputMonitorDelayParams(int changroup, SonoAudio::DelayParams& params)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.monitorDelayParams = params;
        // commit them now
        mInputChannelGroups[changroup].commitMonitorDelayParams();
    }
}

bool SonobusAudioProcessor::getInputMonitorDelayParams(int changroup, SonoAudio::DelayParams& retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.monitorDelayParams;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setInputGroupCount(int count)
{
    int newcnt = std::max(0, std::min(count, MAX_CHANGROUPS - 1));

    if (mInputChannelGroupCount != newcnt) {
        mInputChannelGroupCount = newcnt;
        ensureBuffersAfterLayoutChange();
    }
}

void SonobusAudioProcessor::setInputGroupChannelStartAndCount(int changroup, int start, int count)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.chanStartIndex = start;
        mInputChannelGroups[changroup].params.numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        mInputChannelGroups[changroup].commitMonitorDelayParams();
        ensureBuffersAfterLayoutChange();
    }
}

bool SonobusAudioProcessor::getInputGroupChannelStartAndCount(int changroup, int& retstart, int& retcount)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retstart = mInputChannelGroups[changroup].params.chanStartIndex;
        retcount = mInputChannelGroups[changroup].params.numChannels;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setInputGroupChannelDestStartAndCount(int changroup, int start, int count)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.monDestStartIndex = start;
        mInputChannelGroups[changroup].params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    }
}

bool SonobusAudioProcessor::getInputGroupChannelDestStartAndCount(int changroup, int& retstart, int& retcount)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retstart = mInputChannelGroups[changroup].params.monDestStartIndex;
        retcount = mInputChannelGroups[changroup].params.monDestChannels;
        return true;
    }
    return false;
}

bool SonobusAudioProcessor::insertInputChannelGroup(int atgroup, int chstart, int chcount)
{
    if (atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        // push any existing ones down

        for (auto i = MAX_CHANGROUPS - 1; i > atgroup; --i) {
            mInputChannelGroups[i].copyParametersFrom(mInputChannelGroups[i - 1]);
            // mInputChannelGroups[i].chanStartIndex += chcount;
            // mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        mInputChannelGroups[atgroup].params.chanStartIndex = chstart;
        mInputChannelGroups[atgroup].params.numChannels = std::max(1, std::min(chcount, MAX_CHANNELS));
        mInputChannelGroups[atgroup].params.monDestStartIndex =
            jmax(0, jmin(2 * (chstart / 2), getTotalNumOutputChannels() - 1));
        mInputChannelGroups[atgroup].params.monDestChannels = std::max(
            1, std::min(2, getTotalNumOutputChannels() - mInputChannelGroups[atgroup].params.monDestStartIndex));

        // todo some defaults
        mInputChannelGroups[atgroup].commitMonitorDelayParams(); // need to do this too
        ensureBuffersAfterLayoutChange();
        return true;
    }
    return false;
}

bool SonobusAudioProcessor::removeInputChannelGroup(int atgroup)
{
    if (atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        // move any existing ones after up

        for (auto i = atgroup + 1; i < MAX_CHANGROUPS; ++i) {
            mInputChannelGroups[i - 1].copyParametersFrom(mInputChannelGroups[i]);
            // mInputChannelGroups[i].chanStartIndex += chcount;
            // mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        ensureBuffersAfterLayoutChange();
        return true;
    }
    return false;
}

bool SonobusAudioProcessor::moveInputChannelGroupTo(int atgroup, int togroup)
{
    if (atgroup == togroup || atgroup < 0 || atgroup >= MAX_CHANGROUPS || togroup < 0 || togroup >= MAX_CHANGROUPS) {
        return false;
    }

    // takes group atgroup and rearranges settings
    insertInputChannelGroup(togroup, mInputChannelGroups[atgroup].params.chanStartIndex,
                            mInputChannelGroups[atgroup].params.numChannels);
    int origgroup = atgroup < togroup ? atgroup : atgroup + 1;
    // copy from origgroup to new atgroup
    mInputChannelGroups[togroup].copyParametersFrom(mInputChannelGroups[origgroup]);

    // remove origgroup
    removeInputChannelGroup(origgroup);

    return true;
}

void SonobusAudioProcessor::setInputGroupName(int changroup, const String& name)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.name = name;
    }
}

String SonobusAudioProcessor::getInputGroupName(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.name;
    }
    return "";
}

void SonobusAudioProcessor::setInputChannelPan(int changroup, int chan, float pan)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        if (chan >= 0 && chan < MAX_CHANNELS) {
            if (mInputChannelGroups[changroup].params.numChannels == 2 && chan < 2) {
                mInputChannelGroups[changroup].params.panStereo[chan] = pan;
            } else {
                mInputChannelGroups[changroup].params.pan[chan] = pan;
            }
        }
    }
}

float SonobusAudioProcessor::getInputChannelPan(int changroup, int chan)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        if (chan >= 0 && chan < MAX_CHANNELS) {
            if (mInputChannelGroups[changroup].params.numChannels == 2 && chan < 2) {
                return mInputChannelGroups[changroup].params.panStereo[chan];
            } else {
                return mInputChannelGroups[changroup].params.pan[chan];
            }
        }
    }

    return 0.0f;
}

void SonobusAudioProcessor::setInputGroupGain(int changroup, float gain)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        const float clamped = roominput::ChannelGainController::clampGain(gain);
        if (std::abs(mInputChannelGroups[changroup].params.gain - clamped) > 1e-6f) {
            mInputChannelGroups[changroup].params.gain = clamped;
            markPersistentStateDirty();
        }
    }
}

float SonobusAudioProcessor::getInputGroupGain(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.gain;
    }
    return 0.0f;
}

float SonobusAudioProcessor::getInputChannelGain(int ch) const
{
    if (ch < 0 || ch >= roominput::maxChannels)
        return roominput::ChannelGainController::defaultGain;
    for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        const auto& params = mInputChannelGroups[i].params;
        if (ch >= params.chanStartIndex && ch < params.chanStartIndex + params.numChannels) {
            if (params.numChannels == 1)
                return roominput::ChannelGainController::clampGain(params.gain * inputChannelGain.getGain(ch));
            return roominput::ChannelGainController::clampGain(params.gain * inputChannelGain.getGain(ch));
        }
    }
    return inputChannelGain.getGain(ch);
}

void SonobusAudioProcessor::setInputChannelGain(int ch, float gain)
{
    if (ch < 0 || ch >= roominput::maxChannels)
        return;
    const float clamped = roominput::ChannelGainController::clampGain(gain);
    for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        auto& params = mInputChannelGroups[i].params;
        if (ch >= params.chanStartIndex && ch < params.chanStartIndex + params.numChannels) {
            if (params.numChannels == 1) {
                setInputGroupGain(i, clamped);
                inputChannelGain.setGain(ch, 1.0f);
                return;
            }
            float groupGain = params.gain;
            if (groupGain <= 1e-4f) {
                // Recover from a zeroed group gain by moving existing channels to 0 and setting group gain to unity.
                for (int c = params.chanStartIndex;
                     c < params.chanStartIndex + params.numChannels && c < roominput::maxChannels; ++c)
                    inputChannelGain.setGain(c, 0.0f);
                params.gain = 1.0f;
                groupGain = 1.0f;
            }
            inputChannelGain.setGain(ch, clamped / groupGain);
            markPersistentStateDirty();
            return;
        }
    }
    inputChannelGain.setGain(ch, clamped);
    markPersistentStateDirty();
}

void SonobusAudioProcessor::resetAllInputChannelGains()
{
    for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
        mInputChannelGroups[i].params.gain = 1.0f;
    inputChannelGain.resetAll();
    markPersistentStateDirty();
}

void SonobusAudioProcessor::setInputDynamicsParams(const roominput::InputDynamicsParams& params)
{
    inputDynamics.setParams(params);
    markPersistentStateDirty();
}

void SonobusAudioProcessor::applyInputDynamicsPreset(roominput::InputDynamicsPreset preset)
{
    inputDynamics.setParams(roominput::InputDynamicsParams::forPreset(preset));
    markPersistentStateDirty();
}

void SonobusAudioProcessor::setInputMonitor(int changroup, float mgain)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.monitor = mgain;
    }
}

float SonobusAudioProcessor::getInputMonitor(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.monitor;
    }
    return 0.0f;
}

void SonobusAudioProcessor::setInputGroupMuted(int changroup, bool muted)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.muted = muted;
    }
}

bool SonobusAudioProcessor::getInputGroupMuted(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.muted;
    }
    return false;
}

void SonobusAudioProcessor::setInputGroupSoloed(int changroup, bool soloed)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.soloed = soloed;
    }
}

bool SonobusAudioProcessor::getInputGroupSoloed(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.soloed;
    }
    return false;
}

void SonobusAudioProcessor::setInputPolarityInvert(int changroup, bool invert)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.invertPolarity = invert;
    }
}

bool SonobusAudioProcessor::getInputPolarityInvert(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.invertPolarity;
    }
    return false;
}

void SonobusAudioProcessor::commitInputMonitoringParams(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].commitMonitorDelayParams();
    }
}

// should use shared pointer
foleys::LevelMeterSource* SonobusAudioProcessor::getRemotePeerRecvMeterSource(int index)
{
    if (index >= mRemotePeers.size())
        return nullptr;
    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    return &(remote->recvMeterSource);
}

foleys::LevelMeterSource* SonobusAudioProcessor::getRemotePeerSendMeterSource(int index)
{
    if (index >= mRemotePeers.size())
        return nullptr;
    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    return &(remote->sendMeterSource);
}

float SonobusAudioProcessor::consumeRemotePeerRecvPeak(int index)
{
    const ScopedReadLock lock(mCoreLock);
    if (isPositiveAndBelow(index, mRemotePeers.size()))
        return mRemotePeers.getUnchecked(index)->recvMeterPeak.exchange(0.0f, std::memory_order_relaxed);
    return 0.0f;
}

bool SonobusAudioProcessor::isSharedReverbAvailable() const
{
    return sharedReverbAvailable.load(std::memory_order_acquire);
}

String SonobusAudioProcessor::getSharedReverbHost() const
{
    const ScopedReadLock lock(mCoreLock);
    return sharedReverbHost;
}

void SonobusAudioProcessor::requestSharedReverb(bool enable)
{
    const auto room = getCurrentJoinedGroup();
    if (mAooClient && room.isNotEmpty() && isSharedReverbAvailable())
        mAooClient->group_reverb(room.toRawUTF8(), enable ? 1 : 2);
}

void SonobusAudioProcessor::setSharedReverbSendMuted(bool muted)
{
    sharedReverbSendMuted = muted;
    markSharedReverbDestinationsDirty();
    notifySendThread();
    markPersistentStateDirty();
}

void SonobusAudioProcessor::setSharedReverbBypassed(bool bypassed)
{
    sharedReverbBypassed = bypassed;
    markSharedReverbDestinationsDirty();
    notifySendThread();
    markPersistentStateDirty();
}

void SonobusAudioProcessor::updatePeerSharedReverbCache(RemotePeer& peer) noexcept
{
    const bool inRoom = peer.groupName == sharedReverbRoom;
    const bool isHost = inRoom && sharedReverbHost.isNotEmpty() && peer.userName == sharedReverbHost;
    peer.inSharedReverbRoom.store(inRoom, std::memory_order_release);
    peer.isSharedReverbHost.store(isHost, std::memory_order_release);
}

bool SonobusAudioProcessor::canSendSharedReverbTo(const RemotePeer& peer) const
{
    const roomsharedreverb::SendState state{sharedReverbHosting.load(std::memory_order_acquire), mMainSendMute.get(),
                                            isSharedReverbSendMuted(), isSharedReverbBypassed()};
    return peer.inSharedReverbRoom.load(std::memory_order_acquire) &&
           state.sendToPeer(peer.sharedReverbSinkReady.get(), peer.sendAllowCache, peer.supportsSharedReverb.get());
}

void SonobusAudioProcessor::clearSharedReverbHostPluginOnMessageThread()
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = sharedReverbAlive;
        MessageManager::callAsync([this, alive] {
            if (alive->load())
                clearSharedReverbHostPluginOnMessageThread();
        });
        return;
    }
    closeSharedReverbPluginEditor();
    auto previous = sharedReverbHostPlugin.swapPlugin(nullptr, 0);
    if (previous)
        previous->releaseResources();
}

void SonobusAudioProcessor::setSharedReverbStatus(const String& room, const String& host)
{
    const bool hosting = host.isNotEmpty() && host == getCurrentUsername();
    const ScopedWriteLock lock(mCoreLock);
    if (room != sharedReverbRoom || host != sharedReverbHost) {
        for (auto* peer : mRemotePeers) {
            if (peer && peer->sharedWetSink)
                peer->sharedWetSink->reset();
        }
        if (sharedReverbSource) {
            sharedReverbSource->remove_all();
            sharedReverbSource->stop();
        }
        sharedReverbDestinations.clear();
        sharedReverbSourceRunning = false;
        // NOTE: Do NOT reset sharedReverbHostPlugin / savedSharedReverbPlugin here.
        // Leaving or switching rooms must keep the local shared reverb plugin and
        // its parameters loaded so reopening a room restores them.
    }
    sharedReverbRoom = room;
    sharedReverbHost = host;
    sharedReverbAvailable.store(room.isNotEmpty(), std::memory_order_release);
    sharedReverbHosting.store(hosting, std::memory_order_release);
    sharedReverbHasHost.store(host.isNotEmpty(), std::memory_order_release);
    for (auto* peer : mRemotePeers) {
        if (peer)
            updatePeerSharedReverbCache(*peer);
    }
    markSharedReverbDestinationsDirty();
    notifySendThread();
}

void SonobusAudioProcessor::updateSharedReverbDestinations()
{
    if (!sharedReverbSource)
        return;
    sharedReverbDestinationsDirty.syncIfDirty([this] {
        auto& destinations = sharedReverbDestinations;
        destinations.erase(std::remove_if(destinations.begin(), destinations.end(),
                                          [&](const auto& item) {
                                              for (auto* peer : mRemotePeers)
                                                  if (canSendSharedReverbTo(*peer) && peer->endpoint == item.first &&
                                                      peer->remoteSinkId + sharedWetSinkOffset == item.second)
                                                      return false;
                                              sharedReverbSource->remove_sink(item.first, item.second);
                                              return true;
                                          }),
                           destinations.end());
        for (auto* peer : mRemotePeers) {
            if (canSendSharedReverbTo(*peer)) {
                const auto item = std::make_pair(peer->endpoint, peer->remoteSinkId + sharedWetSinkOffset);
                if (std::find(destinations.begin(), destinations.end(), item) == destinations.end()) {
                    sharedReverbSource->add_sink(item.first, item.second, endpoint_send);
                    destinations.push_back(item);
                }
            }
        }
    });
}

bool SonobusAudioProcessor::setSharedReverbPlugin(std::unique_ptr<AudioPluginInstance> plugin,
                                                  const MemoryBlock* savedState)
{
    const double sampleRate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    if (plugin) {
        if (sampleRate <= 0 || blockSize <= 0)
            return false;
        if (plugin->getTotalNumInputChannels() != 2 || plugin->getTotalNumOutputChannels() != 2) {
            auto layout = plugin->getBusesLayout();
            if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty())
                return false;
            for (auto& bus : layout.inputBuses)
                bus = AudioChannelSet::disabled();
            for (auto& bus : layout.outputBuses)
                bus = AudioChannelSet::disabled();
            layout.inputBuses.getReference(0) = AudioChannelSet::stereo();
            layout.outputBuses.getReference(0) = AudioChannelSet::stereo();
            if (!plugin->setBusesLayout(layout))
                return false;
        }
        // Apply saved state before preparing, then re-apply after prepareToPlay:
        // some AU/VST3 plugins reset restored parameters inside prepareToPlay().
        if (savedState && savedState->getSize() > 0)
            plugin->setStateInformation(savedState->getData(), (int)savedState->getSize());
        plugin->setRateAndBufferSizeDetails(sampleRate, blockSize);
        plugin->prepareToPlay(sampleRate, blockSize);
        if (savedState && savedState->getSize() > 0)
            plugin->setStateInformation(savedState->getData(), (int)savedState->getSize());
    }
    closeSharedReverbPluginEditor();
    ++sharedReverbGeneration;
    {
        const ScopedLock savedLock(sharedReverbSavedLock);
        if (plugin) {
            auto snap = std::make_shared<roomeffectpresets::SlotSnapshot>();
            snap->description = plugin->getPluginDescription();
            if (savedState && savedState->getSize() > 0)
                snap->state = *savedState;
            else
                plugin->getStateInformation(snap->state);
            savedSharedReverbPlugin = std::move(snap);
        } else {
            savedSharedReverbPlugin.reset();
        }
    }
    auto previous = sharedReverbHostPlugin.swapPlugin(std::move(plugin), blockSize);
    if (previous)
        previous->releaseResources();
    resetPersistentStateTracking();
    markPersistentStateDirty(PersistentStateDirtyLayer::Plugins);
    return true;
}

void SonobusAudioProcessor::clearSharedReverbPlugin()
{
    if (isSharedReverbHosting())
        requestSharedReverb(false);
    sharedReverbWetOnly = false;
    sharedReverbBypassed = false;
    markSharedReverbDestinationsDirty();
    setSharedReverbPlugin(nullptr);
    notifySendThread();
    markPersistentStateDirty(PersistentStateDirtyLayer::Plugins);
}

bool SonobusAudioProcessor::hasSharedReverbPlugin() const
{
    return sharedReverbHostPlugin.hasPlugin();
}

String SonobusAudioProcessor::getSharedReverbPluginName() const
{
    return sharedReverbHostPlugin.getName();
}

String SonobusAudioProcessor::getSharedReverbPluginIdentifier() const
{
    return sharedReverbHostPlugin.getIdentifier();
}

int SonobusAudioProcessor::getSharedReverbLatencySamples() const
{
    return sharedReverbHostPlugin.getLatencySamples();
}

void SonobusAudioProcessor::showSharedReverbPluginEditor(
    const std::function<std::unique_ptr<DocumentWindow>(AudioPluginInstance&)>& create)
{
    // Both setSharedReverbPlugin() and showSharedReverbPluginEditor() run on the message thread.
    JUCE_ASSERT_MESSAGE_THREAD;
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return;
    if (auto* instance = sharedReverbHostPlugin.getForEditorOnMessageThread(); !sharedReverbPluginEditor && instance)
        sharedReverbPluginEditor = create(*instance);
    if (sharedReverbPluginEditor) {
        sharedReverbPluginEditor->setVisible(true);
        sharedReverbPluginEditor->toFront(true);
    }
}

void SonobusAudioProcessor::setupSharedReverbSource(double sampleRate, int blockSize)
{
    if (!sharedReverbSource)
        return;
    aoo_format_storage format;
    if (formatInfoToAooFormat(AudioCodecFormatInfo(96000, 5, 0), 2, format))
        sharedReverbSource->set_format(format.header);
    sharedReverbSource->setup(sampleRate, blockSize, 2);
}

void SonobusAudioProcessor::prepareSharedReverbPlugin(double sampleRate, int blockSize)
{
    if (sampleRate <= 0 || blockSize <= 0)
        return;
    const bool hasPlugin = sharedReverbHostPlugin.reprepare(sampleRate, blockSize);
    if (!hasPlugin) {
        bool hasSaved = false;
        {
            const ScopedLock savedLock(sharedReverbSavedLock);
            hasSaved = savedSharedReverbPlugin != nullptr;
        }
        if (hasSaved && !sharedReverbRestoring.load()) {
            auto alive = sharedReverbAlive;
            MessageManager::callAsync([this, alive] {
                if (alive->load())
                    restoreSavedSharedReverbPluginIfReady();
            });
        }
    }
}

void SonobusAudioProcessor::restoreSavedSharedReverbPluginIfReady()
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = sharedReverbAlive;
        MessageManager::callAsync([this, alive] {
            if (alive->load())
                restoreSavedSharedReverbPluginIfReady();
        });
        return;
    }

    const double sampleRate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    if (sampleRate <= 0 || blockSize <= 0 || sharedReverbHostPlugin.hasPlugin() || sharedReverbRestoring.load())
        return;

    SlotSnapshotPtr snapshot;
    {
        const ScopedLock savedLock(sharedReverbSavedLock);
        snapshot = savedSharedReverbPlugin;
    }
    if (!snapshot)
        return;

    auto formats = getPluginRestoreFormatsFor(snapshot->description);
    if (!formats)
        return;

    const uint64_t generation = sharedReverbGeneration.load();
    sharedReverbRestoring.store(true);
    auto alive = sharedReverbAlive;
    formats->createPluginInstanceAsync(
        snapshot->description, sampleRate, blockSize,
        [this, alive, formats, snapshot = std::move(*snapshot),
         generation](std::unique_ptr<AudioPluginInstance> instance, const String& error) {
            juce::ignoreUnused(formats);
            if (!alive->load())
                return;
            sharedReverbRestoring.store(false);
            if (sharedReverbGeneration.load() != generation || sharedReverbHostPlugin.hasPlugin())
                return;
            if (!instance) {
                DBG("Shared reverb restore failed for " << snapshot.description.name << ": " << error);
                return;
            }
            if (!setSharedReverbPlugin(std::move(instance), &snapshot.state))
                DBG("Shared reverb restore rejected restored plugin: " << snapshot.description.name);
        });
}

void SonobusAudioProcessor::restoreSharedReverbSnapshotAsync(
    const std::optional<roomeffectpresets::SlotSnapshot>& snapshot)
{
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread()) {
        auto alive = sharedReverbAlive;
        const auto copy = snapshot;
        MessageManager::callAsync([this, alive, copy] {
            if (alive->load())
                restoreSharedReverbSnapshotAsync(copy);
        });
        return;
    }
    {
        const ScopedLock savedLock(sharedReverbSavedLock);
        if (snapshot)
            savedSharedReverbPlugin = std::make_shared<const roomeffectpresets::SlotSnapshot>(*snapshot);
        else
            savedSharedReverbPlugin.reset();
    }
    const uint64_t expectedGen = ++sharedReverbGeneration;
    sharedReverbRestoring.store(false);
    if (!snapshot) {
        clearSharedReverbHostPluginOnMessageThread();
        notifyPluginStateChanged();
        return;
    }
    if (sharedReverbHostPlugin.hasPlugin() &&
        sharedReverbHostPlugin.getIdentifier() != snapshot->description.createIdentifierString()) {
        clearSharedReverbHostPluginOnMessageThread();
    }
    const double sampleRate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    if (sampleRate <= 0 || blockSize <= 0)
        return;
    auto formats = getPluginRestoreFormatsFor(snapshot->description);
    if (!formats)
        return;
    auto alive = sharedReverbAlive;
    auto snapshotCopy = *snapshot;
    sharedReverbRestoring.store(true);
    formats->createPluginInstanceAsync(
        snapshotCopy.description, sampleRate, blockSize,
        [this, alive, formats, snapshotCopy, expectedGen](std::unique_ptr<AudioPluginInstance> instance,
                                                          const String& error) mutable {
            juce::ignoreUnused(formats);
            if (!alive->load())
                return;
            if (sharedReverbGeneration.load() != expectedGen)
                return;
            sharedReverbRestoring.store(false);
            if (!instance) {
                DBG("Shared reverb restore failed for " << snapshotCopy.description.name << ": " << error);
                return;
            }
            if (!setSharedReverbPlugin(std::move(instance), &snapshotCopy.state))
                DBG("Shared reverb restore rejected restored plugin: " << snapshotCopy.description.name);
            else
                notifyPluginStateChanged();
        });
}

std::vector<SonobusAudioProcessor::MixerPeer> SonobusAudioProcessor::getMixerPeers() const
{
    const ScopedReadLock lock(mCoreLock);
    std::vector<MixerPeer> result;
    result.reserve(static_cast<size_t>(mRemotePeers.size()));
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (peer->awaitingRoomRoster || (!peer->connected && peer->userName.isEmpty() && peer->recvAllow))
            continue;
        const bool canPan = peer->recvChannels > 0 && peer->numChanGroups > 0;
        const auto pan =
            canPan ? roommixer::getParticipantPan(
                         peer->numChanGroups, [&](int group) { return peer->chanGroups[group].params.numChannels; },
                         [&](int group, int channel) { return getRemotePeerChannelPan(i, group, channel); })
                   : 0.0f;
        const auto peakL = peer->mixerMeterPeak.exchange(0.0f, std::memory_order_relaxed);
        const auto peakR = peer->mixerMeterPeakR.exchange(0.0f, std::memory_order_relaxed);
        const auto tapMode =
            static_cast<roomsharedreverb::SendTapMode>(peer->sharedReverbTapMode.load(std::memory_order_relaxed));
        const bool effectivePreFader = roomsharedreverb::isEffectivePreFader(sharedReverbPreFader.get(), tapMode);
        const bool overridden = tapMode != roomsharedreverb::SendTapMode::inherit;
        result.push_back(
            {peer->receiveInsert, getRemotePeerDisplayName(i), peer->gain, pan, peer->recvAllow ? peakL : 0.0f, canPan,
             !peer->recvAllow, peer->soloed, effectivePreFader, overridden, peer->recvAllow ? peakR : 0.0f,
             peer->recvChannels,
             peer->recvAllow ? peer->mixerLoudnessMeter.getIntegratedLufs() : -std::numeric_limits<float>::infinity(),
             static_cast<int>(peer->vcaGroup.load(std::memory_order_relaxed)),
             peer->sharedAux2SendGain.load(std::memory_order_relaxed)});
    }
    return result;
}

void SonobusAudioProcessor::forEachMixerPeerPeak(
    const std::function<void(const std::weak_ptr<roompeerreceive::Insert>&, float peakL, float peakR, int numChannels)>&
        fn) const
{
    if (!fn)
        return;
    const ScopedReadLock lock(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (peer->awaitingRoomRoster || (!peer->connected && peer->userName.isEmpty() && peer->recvAllow))
            continue;
        const auto peakL = peer->mixerMeterPeak.exchange(0.0f, std::memory_order_relaxed);
        const auto peakR = peer->mixerMeterPeakR.exchange(0.0f, std::memory_order_relaxed);
        if (peer->recvAllow)
            fn(peer->receiveInsert, peakL, peakR, peer->recvChannels);
        else
            fn(peer->receiveInsert, 0.0f, 0.0f, peer->recvChannels);
    }
}

void SonobusAudioProcessor::resetMixerPeerLoudness(const std::weak_ptr<roompeerreceive::Insert>& target)
{
    const ScopedReadLock lock(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        const auto& insert = peer->receiveInsert;
        if (!target.owner_before(insert) && !insert.owner_before(target)) {
            peer->mixerLoudnessMeter.requestReset();
            return;
        }
    }
}

void SonobusAudioProcessor::setMixerPeerControl(const std::weak_ptr<roompeerreceive::Insert>& target,
                                                MixerControl control, double value)
{
    const auto apply = [&](int i) {
        switch (control) {
        case MixerControl::gain:
            setRemotePeerLevelGain(i, static_cast<float>(value));
            break;
        case MixerControl::pan: {
            const auto* peer = mRemotePeers.getUnchecked(i);
            if (peer->recvChannels > 0) {
                roommixer::setParticipantPan(
                    static_cast<float>(value), peer->numChanGroups,
                    [&](int group) { return peer->chanGroups[group].params.numChannels; },
                    [&](int group) { return peer->chanGroups[group].params.panStereoHalfWidth; },
                    [&](int group, int channel, float pan) { setRemotePeerChannelPan(i, group, channel, pan, true); });
            }
            break;
        }
        case MixerControl::mute:
            if (value != 0.0)
                setRemotePeerRecvAllow(i, false);
            else
                setRemotePeerRecvActive(i, true);
            break;
        case MixerControl::solo:
            setRemotePeerSoloed(i, value != 0.0);
            break;
        case MixerControl::reverbPreFader: {
            auto* peer = mRemotePeers.getUnchecked(i);
            const auto nextMode = roomsharedreverb::tapModeForTarget(sharedReverbPreFader.get(), value != 0.0);
            peer->sharedReverbTapMode.store(static_cast<uint8_t>(nextMode), std::memory_order_relaxed);
            if (peer->userName.isNotEmpty()) {
                const ScopedLock cacheLock(mPeerStateCacheLock);
                auto found = mPeerStateCacheMap.find(peer->userName);
                if (found != mPeerStateCacheMap.end()) {
                    found->second.sharedReverbTapMode = static_cast<int>(nextMode);
                    found->second.lastUsedTimeMs = Time::currentTimeMillis();
                }
            }
            markPersistentStateDirty();
            break;
        }
        case MixerControl::vcaGroup: {
            auto* peer = mRemotePeers.getUnchecked(i);
            const int clamped = roomvca::clampGroupIndex(static_cast<int>(std::lround(value)));
            peer->vcaGroup.store(static_cast<int8_t>(clamped), std::memory_order_relaxed);
            if (peer->userName.isNotEmpty()) {
                const ScopedLock cacheLock(mPeerStateCacheLock);
                auto found = mPeerStateCacheMap.find(peer->userName);
                if (found != mPeerStateCacheMap.end()) {
                    found->second.vcaGroup = clamped;
                    found->second.lastUsedTimeMs = Time::currentTimeMillis();
                }
            }
            markPersistentStateDirty();
            break;
        }
        case MixerControl::sharedAux2Send: {
            auto* peer = mRemotePeers.getUnchecked(i);
            const float clamped = roomsharedaux::clampSendGain(static_cast<float>(value));
            peer->sharedAux2SendGain.store(clamped, std::memory_order_relaxed);
            if (peer->userName.isNotEmpty()) {
                const ScopedLock cacheLock(mPeerStateCacheLock);
                auto found = mPeerStateCacheMap.find(peer->userName);
                if (found != mPeerStateCacheMap.end()) {
                    found->second.sharedAux2SendGain = clamped;
                    found->second.lastUsedTimeMs = Time::currentTimeMillis();
                }
            }
            markPersistentStateDirty();
            break;
        }
        }
    };
    const auto findAndApply = [&] {
        for (int i = 0; i < mRemotePeers.size(); ++i) {
            const auto& insert = mRemotePeers.getUnchecked(i)->receiveInsert;
            if (!target.owner_before(insert) && !insert.owner_before(target)) {
                apply(i);
                return;
            }
        }
    };
    if (control == MixerControl::solo) {
        const ScopedWriteLock lock(mCoreLock);
        findAndApply();
    } else {
        const ScopedReadLock lock(mCoreLock);
        findAndApply();
    }
}

void SonobusAudioProcessor::updateDynamicResampling()
{
    const ScopedReadLock sl(mCoreLock);
    bool newval = mDynamicResampling.get();
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        RemotePeer* remote = mRemotePeers.getUnchecked(i);
        remote->oursink->set_dynamic_resampling(newval ? 1 : 0);
        remote->oursource->set_dynamic_resampling(newval ? 1 : 0);
    }
}

void SonobusAudioProcessor::processBlock(AudioBuffer<float>& buffer, MidiBuffer& midiMessages)
{
    // SonoRoom: record RT heartbeat for audio watchdog
    mLastProcessBlockMs.store((std::int64_t)Time::getMillisecondCounter(), std::memory_order_relaxed);
    ScopedNoDenormals noDenormals;
    auto totalInputChannels = getTotalNumInputChannels();
    auto mainBusInputChannels = getMainBusNumInputChannels();
    auto mainBusOutputChannels = getMainBusNumOutputChannels();

    auto totalOutputChannels = getTotalNumOutputChannels();

    const int hostSamples = buffer.getNumSamples();
    const auto clearOutput = [&](int start, int count) {
        for (int channel = 0; channel < totalOutputChannels; ++channel)
            buffer.clear(channel, start, count);
    };
    const SpinLock::ScopedTryLockType bufferLock(mAudioBufferLock);
    if (!bufferLock.isLocked()) {
        clearOutput(0, hostSamples);
        return;
    }

    float inGain = mInGain.get();
    float drynow = mDry.get(); // DB_CO(dry_level);
    float wetnow = mWet.get(); // DB_CO(wet_level);
    float inmonMonoPan = mInMonMonoPan.get();
    float inmonPan1 = mInMonPan1.get();
    float inmonPan2 = mInMonPan2.get();

    int sendChans = mSendChannels.get();
    bool sendmet = mSendMet.get();

    inGain = mMainInMute.get() ? 0.0f : inGain;

    drynow = (mAnythingSoloed.get() && !mMainMonitorSolo.get()) ? 0.0f : drynow;

    if (hostSamples == 0)
        return;

    if (hostSamples != lastSamplesPerBlock) {
        // DBG("blocksize changed from " << lastSamplesPerBlock << " to " << numSamples);
        blocksizeCounter = 0;
    } else if (blocksizeCounter >= 0) {
        ++blocksizeCounter;

        if (blocksizeCounter > 30) { // change currblocksize if stable
            // SonoRoom RT fix: no DBG logging on the audio thread (locks the stderr/log mutex
            // and builds strings). The stabilization event is still observable via state.
            // DBG("sample frames stabilized at: " << numSamples);
            currSamplesPerBlock = hostSamples;
            blocksizeCounter = -1;
            mNeedsSampleSetup = true;

            // setupSourceFormatsForAll();
        }
    }
    lastSamplesPerBlock = hostSamples;

    int inputChannels = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        inputChannels += mInputChannelGroups[i].params.numChannels;
    }
    int totsendchans = inputChannels;
    // plus a possible metronome send
    if (sendmet) {
        totsendchans += 1;
    }

    const int realsendchans = sendChans <= 0 ? totsendchans : sendChans + (sendmet ? 1 : 0);
    const auto requestResize = [&] {
        if (hostSamples > mRequestedBufferSamples.load(std::memory_order_relaxed))
            mRequestedBufferSamples.store(hostSamples, std::memory_order_relaxed);
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    };

    const int numSamples =
        std::min({hostSamples, inputPostBuffer.getNumSamples(), inputBuffer.getNumSamples(),
                  sendWorkBuffer.getNumSamples(), tempBuffer.getNumSamples(), silentBuffer.getNumSamples()});
    if (numSamples < hostSamples || inputChannels != mActiveInputChannels.load(std::memory_order_relaxed) ||
        totsendchans != getActiveSendChannelCount() || !roomaudio::fits(inputPostBuffer, inputChannels, numSamples) ||
        !roomaudio::fits(sendWorkBuffer, realsendchans, numSamples) || sendMeterSource.getNumChannels() < realsendchans)
        requestResize();

    if (numSamples == 0 || !roomaudio::fits(inputBuffer, totalOutputChannels, numSamples) ||
        !roomaudio::fits(tempBuffer, totalOutputChannels, numSamples)) {
        requestResize();
        clearOutput(0, hostSamples);
        return;
    }

    const auto fits = [&](const AudioSampleBuffer& scratch, int channels) {
        if (roomaudio::fits(scratch, channels, numSamples))
            return true;
        requestResize();
        return false;
    };

    const bool recordingBlock = mRecorderEngine.beginBlock();

    double useBpm = mMetTempo.get();
    bool syncmethost = mSyncMetToHost.get();

    AudioPlayHead* playhead = getPlayHead();
    Optional<AudioPlayHead::PositionInfo> rposInfo;

    if (playhead) {
        rposInfo = playhead->getPosition();
    }

    bool hostPlaying = rposInfo && rposInfo->getIsPlaying();
    auto hostBpm = rposInfo ? rposInfo->getBpm() : Optional<double>{};
    if (hostBpm && *hostBpm > 0.0) {
        useBpm = *hostBpm;
    }

    if (syncmethost) {
        if (rposInfo && fabs(useBpm - mMetTempo.get()) > 0.001) {
            mMetTempo = useBpm;
            mPendingHostTempo.store(static_cast<float>(useBpm), std::memory_order_relaxed);
            mPendingHostTempoDirty.store(true, std::memory_order_release);
        }
    }

    // main bus only

    for (auto i = mainBusInputChannels; i < mainBusOutputChannels; ++i) {
        // replicate last input channel (basically only if it's the 2nd channel)
        if (mainBusInputChannels > 0 && i < 2) {
            buffer.copyFrom(i, 0, buffer, mainBusInputChannels - 1, 0, numSamples);
        } else {
            buffer.clear(i, 0, numSamples);
        }
    }

    // other buses need clearing
    for (auto i = jmax(mainBusOutputChannels, totalInputChannels); i < jmax(totalOutputChannels, totalInputChannels);
         ++i) {
        buffer.clear(i, 0, numSamples);
    }

    // This is the place where you'd normally do the guts of your plugin's
    // audio processing...
    // Make sure to reset the state if your inner loop is processing
    // the samples and the outer loop is handling the channels.
    // Alternatively, you can process the samples with the channels
    // interleaved by keeping the same state.

    uint64_t t = aoo_osctime_get();

    // meter input pre everything
    inputMeterSource.measureBlock(buffer, 0, numSamples, totalInputChannels);

    const bool micTestLoopback = mMicTestLoopback.get() && fits(monitorBuffer, mainBusOutputChannels);
    if (micTestLoopback && mainBusInputChannels > 0)
        for (int channel = 0; channel < mainBusOutputChannels; ++channel)
            monitorBuffer.copyFrom(channel, 0, buffer, jmin(channel, mainBusInputChannels - 1), 0, numSamples);

    // Per-input channel output mute: applied after the pre-mute input meter
    // and mic-test loopback, before input gain/FX and all outgoing paths.
    {
        const int activeInputMuteChans = jmin(totalInputChannels, buffer.getNumChannels());
        inputChannelMute.applyToBlock(buffer.getArrayOfWritePointers(), activeInputMuteChans, numSamples);
    }

    inputPostBuffer.clear(0, numSamples);
    const bool recordInputPreFx = mRecordInputPreFX.load(std::memory_order_relaxed);
    const bool recordPreFX = recordingBlock && recordInputPreFx && fits(inputPreBuffer, inputChannels);
    if (recordPreFX) {
        inputPreBuffer.clear(0, numSamples);
    }

    // Input Gain processing
    int destch = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        const int groupChans = jlimit(0, MAX_CHANNELS, mInputChannelGroups[i].params.numChannels);
        const int startCh = mInputChannelGroups[i].params.chanStartIndex;

        mInputChannelGroups[i].processBlock(buffer, inputPostBuffer, destch, groupChans, numSamples, inGain);

        if (recordPreFX) {
            // copy input as-is (pre-gain, pre-dynamics) for later recording
            for (int ch = 0; ch < groupChans && destch + ch >= 0 && destch + ch < inputPreBuffer.getNumChannels();
                 ++ch) {
                const int usech = (startCh >= 0 && startCh < MAX_CHANNELS) ? (startCh + ch) : -1;
                const auto* srcbuf = (usech >= 0 && usech < buffer.getNumChannels()) ? buffer.getReadPointer(usech)
                                                                                     : silentBuffer.getReadPointer(0);
                inputPreBuffer.copyFrom(destch + ch, 0, srcbuf, numSamples);
            }
        }

        // Per-physical-channel input gain trim (smooth linear ramp, RT-safe)
        for (int ch = 0; ch < groupChans && destch + ch >= 0 && destch + ch < inputPostBuffer.getNumChannels(); ++ch) {
            const int usech = (startCh >= 0 && startCh < roominput::maxChannels) ? (startCh + ch) : -1;
            if (usech >= 0)
                inputChannelGain.applyToChannel(inputPostBuffer.getWritePointer(destch + ch), usech, numSamples);
        }

        destch += groupChans;
    }

    // Built-in zero-latency JUCE DSP input dynamics (Noise Gate -> Compressor):
    // runs after inputChannelMute & input gain, before sendWorkBuffer & inputBuffer routing.
    if (destch > 0)
        inputDynamics.processBlock(inputPostBuffer, destch, numSamples);

    postinputMeterSource.measureBlock(inputPostBuffer, 0, numSamples);

    // do the input panning before everything else
    int sendCh = sendChans;
    // int sendPanChannels = sendCh == 0 ?  inputBuffer.getNumChannels() : jmin(inputBuffer.getNumChannels(),
    // jmax(mainBusOutputChannels, sendCh));
    int sendPanChannels = jmin(sendWorkBuffer.getNumChannels(), realsendchans);
    const int voiceSendChannels = (sendCh <= 0) ? jmin(sendPanChannels, inputChannels) : jmin(sendPanChannels, sendCh);
    // int panChannels = jmin(inputBuffer.getNumChannels(), jmax(mainBusOutputChannels, sendCh));
    //  if sending as mono, split the difference about applying gain attenuation for the number of input channels
    const int mixedInputChannels = jmin(inputChannels, inputPostBuffer.getNumChannels());
    const float tgain = voiceSendChannels == 1 ? 1.0f / jmax(1.0f, mixedInputChannels * 0.5f) : 1.0f;

    sendWorkBuffer.clear(0, numSamples);

    if (sendCh == 0 || voiceSendChannels > 2) {
        // copy straight-thru
        for (auto i = 0; i < voiceSendChannels && i < inputChannels && i < inputPostBuffer.getNumChannels(); ++i) {
            sendWorkBuffer.copyFrom(i, 0, inputPostBuffer, i, 0, numSamples);
        }
    } else {
        int srcstart = 0;

        for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
            // change dest ch target
            int dstch = mInputChannelGroups[i].params.panDestStartIndex; // todo change dest ch target
            int dstcnt = jmin(voiceSendChannels, mInputChannelGroups[i].params.panDestChannels);

            mInputChannelGroups[i].processPan(inputPostBuffer, srcstart, sendWorkBuffer, dstch, dstcnt, numSamples,
                                              tgain);
            srcstart += mInputChannelGroups[i].params.numChannels;
        }
    }

    // handle what's going to be monitored
    inputBuffer.clear(0, numSamples);

    bool anyinputsoloed = false;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        if (mInputChannelGroups[i].params.soloed) {
            anyinputsoloed = true;
            break;
        }
    }

    int monPanChannels = jmin(inputBuffer.getNumChannels(), totalOutputChannels);
    float tmgain = monPanChannels == 1 && mainBusInputChannels > 0
                       ? (1.0f / std::max(1.0f, (float)(mainBusInputChannels * 0.5f)))
                       : 1.0f;
    int srcstart = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        float utmgain = anyinputsoloed && !mInputChannelGroups[i].params.soloed ? 0.0f : tmgain;
        int dstch = mInputChannelGroups[i].params.monDestStartIndex;
        int dstcnt = jmin(monPanChannels, mInputChannelGroups[i].params.monDestChannels);

        mInputChannelGroups[i].processMonitor(inputPostBuffer, srcstart, inputBuffer, dstch, dstcnt, numSamples,
                                              utmgain);

        srcstart += mInputChannelGroups[i].params.numChannels;
    }

    // for multichannel send, metronome follows the last input channel
    auto metstartch = srcstart;
    const int metSendChannel = sendmet ? ((sendCh <= 0) ? metstartch : voiceSendChannels) : -1;

    // process metronome (rendered at unity reference level so remote peers are unaffected by local mute/gain)
    bool metenabled = mMetEnabled.get();
    float metgain = mMetGain.get();
    bool metmuted = mMetMuted.get();
    bool metsendtostream = mMetSendToStream.get();
    double mettempo = mMetTempo.get();
    bool metrecorded = mMetIsRecorded.get();
    bool syncmet = (syncmethost && hostPlaying);

    float metRenderGain = metenabled ? 1.0f : 0.0f;
    if (metenabled != mLastMetEnabled) {
        if (metenabled) {
            mMetronome->setGain(1.0f, true);
            if (!syncmet) {
                mMetronome->resetRelativeStart();
            }
        } else {
            metRenderGain = 0.0f;
            mMetronome->setGain(0.0f);
        }
    }
    const bool hasMetBuffer = (mLastMetEnabled || metenabled) && fits(metBuffer, 2);
    const bool hasMetMixBuffer = fits(metMixBuffer, 2);
    if (hasMetMixBuffer)
        metMixBuffer.clear(0, numSamples);

    if (hasMetBuffer) {
        metBuffer.clear(0, numSamples);
        mMetronome->setGain(metRenderGain);
        mMetronome->setTempo(mettempo);
        const auto& metTs = SonoAudio::Metronome::getTimeSignaturePreset(mMetTimeSig.get());
        mMetronome->setTimeSignature(metTs.beatsPerBar, metTs.beatUnit);
        mMetronome->setSubdivision(SonoAudio::Metronome::subdivisionFactorFromIndex(mMetSubdivision.get()));
        double beattime = 0.0;
        if (syncmethost && hostPlaying && rposInfo->getPpqPosition()) {
            beattime = *rposInfo->getPpqPosition();
        }
        mMetronome->processMix(numSamples, metBuffer.getWritePointer(0),
                               metBuffer.getWritePointer(mainBusOutputChannels > 1 ? 1 : 0), beattime, !syncmet);

        if (metenabled && hasMetMixBuffer) {
            metMixBuffer.copyFrom(0, 0, metBuffer, 0, 0, numSamples);
        }
    }
    mLastMetEnabled = metenabled;

    // SonoRoom: sanitize outgoing send buffer before metering/encoding so NaN/Inf is never transmitted
    RoomSafetyGuard::sanitizeBlock(sendWorkBuffer.getArrayOfWritePointers(), sendWorkBuffer.getNumChannels(),
                                   numSamples);

    // send meter post panning (excluding the dedicated metronome send channel)
    sendMeterSource.measureBlock(sendWorkBuffer, 0, numSamples, sendPanChannels);

    // Add the dedicated metronome send channel after voice/send metering so the
    // unity-level metronome feed never covers or latches the user's input meter.
    if (hasMetBuffer && sendmet && metSendChannel >= 0 && metSendChannel < sendPanChannels) {
        sendWorkBuffer.addFrom(metSendChannel, 0, metBuffer, 0, 0, numSamples);
        float* metChanPtr = sendWorkBuffer.getWritePointer(metSendChannel);
        RoomSafetyGuard::sanitizeBlock(&metChanPtr, 1, numSamples);
    }

    // SonoRoom: lock-free backing track decode read & three-way routing.
    // Reads from SPSC ring buffer into pre-allocated stereo backingTrackBuffer (zero locks/allocs).
    const bool backingMuted = mBackingTrackMuted.get();
    const bool backingSendToRoom = mBackingTrackSendToRoom.get();
    const bool backingSendToStream = mBackingTrackSendToStream.get();
    const float backingLocalGain = backingMuted ? 0.0f : jlimit(0.0f, 1.0f, mBackingTrackGain.get());
    const float backingSendGain =
        (!backingMuted && backingSendToRoom) ? jlimit(0.0f, 1.0f, mBackingTrackSendGain.get()) : 0.0f;
    const bool hasBackingBuf = fits(backingTrackBuffer, 2);
    const bool backingActive = hasBackingBuf && mBackingTrackPlayer.processBlock(backingTrackBuffer, numSamples);

    if (backingActive) {
        RoomSafetyGuard::sanitizeBlock(backingTrackBuffer.getArrayOfWritePointers(), 2, numSamples);

        // Update stereo peak meter atomics (post-fader local level).
        const float peakL = backingTrackBuffer.getMagnitude(0, 0, numSamples) * backingLocalGain;
        const float peakR = backingTrackBuffer.getMagnitude(1, 0, numSamples) * backingLocalGain;
        float prevL = mBackingTrackPeakL.load(std::memory_order_relaxed);
        while (peakL > prevL && !mBackingTrackPeakL.compare_exchange_weak(prevL, peakL, std::memory_order_relaxed)) {
        }
        float prevR = mBackingTrackPeakR.load(std::memory_order_relaxed);
        while (peakR > prevR && !mBackingTrackPeakR.compare_exchange_weak(prevR, peakR, std::memory_order_relaxed)) {
        }
    } else {
        mBackingTrackPeakL.store(0.0f, std::memory_order_relaxed);
        mBackingTrackPeakR.store(0.0f, std::memory_order_relaxed);
    }

    bool anysoloed = mAnythingSoloed.get();
    float sharedWetLevel = 0.0f;
    bool sharedReverbReadyForMix = false;
    bool anyRemoteMet = false;

    // push data for going out
    {
        // SonoRoom: never block the RT audio thread on mCoreLock
        tempBuffer.clear(0, numSamples);
        mAudioPeerRoster.withPeers([&](const std::vector<RemotePeer*>& audioPeers) {
            // mAooSource->process( buffer.getArrayOfReadPointers(), numSamples, t);

            anysoloed =
                mMainMonitorSolo.get() || std::any_of(audioPeers.begin(), audioPeers.end(), [](const RemotePeer* peer) {
                    return peer->soloed && (peer->recvActive || !peer->awaitingRoomRoster);
                });

            // SonoRoom RT fix: pre-clear sharedReverbBuffer before the peer loop so
            // pre-fader peers can accumulate directly into it before channel faders
            // are applied in-place, without any extra per-peer buffer allocation.
            const bool canProcessSharedReverb =
                numSamples > 0 && sharedReverbHasHost.load(std::memory_order_acquire) && fits(sharedReverbBuffer, 2);
            const bool sharedReverbPreFaderGlobal = sharedReverbPreFader.get();
            if (canProcessSharedReverb)
                sharedReverbBuffer.clear(0, numSamples);

            int rindex = 0;

            for (auto* remote : audioPeers) {
                remote->workBufferReady.store(false, std::memory_order_relaxed);
                const ScopedTryReadLock sinkSl(remote->sinkLock);

                if (!sinkSl.isLocked() || !remote->oursink) {
                    ++rindex;
                    continue;
                }

                const int channels = jmax(mainBusOutputChannels, remote->recvChannels);
                jassert(channels <= remote->workBuffer.getNumChannels());
                if (!roomaudio::fits(remote->workBuffer, channels, hostSamples)) {
                    requestResize();
                    ++rindex;
                    continue;
                }

                remote->workBuffer.clear(0, numSamples);

                // calculate fill ratio before processing the sink
                float retratio = 0.0f;
                if (remote->oursink->get_sourceoption(remote->endpoint, remote->remoteSourceId,
                                                      aoo_opt_buffer_fill_ratio, &retratio, sizeof(retratio)) > 0) {
                    remote->fillRatio.Z *= 0.95;
                    remote->fillRatio.push(retratio);
                    remote->fillRatioSlow.Z *= 0.99;
                    remote->fillRatioSlow.push(retratio);
                }

                remote->oursink->process((float**)remote->workBuffer.getArrayOfWritePointers(), numSamples, t);
                remote->workBufferReady.store(true, std::memory_order_relaxed);

                // SonoRoom: extract any remote metronome channel into the shared local metronome
                // mix bus before peer gain/mute/insert/metering so every listener independently
                // controls mute, volume, and stream output for remote metronomes.
                const int remoteGroupCount = jlimit(0, MAX_CHANGROUPS, remote->numChanGroups);
                for (auto cgi = 0; cgi < remoteGroupCount; ++cgi) {
                    const auto& cgParams = remote->chanGroups[cgi].params;
                    if (!cgParams.isMetronome)
                        continue;
                    anyRemoteMet = true;
                    if (cgParams.chanStartIndex < 0 || cgParams.chanStartIndex >= MAX_CHANNELS)
                        continue;
                    const int safeNumChans = jlimit(0, MAX_CHANNELS - cgParams.chanStartIndex, cgParams.numChannels);
                    for (int c = 0; c < safeNumChans; ++c) {
                        const int ch = cgParams.chanStartIndex + c;
                        if (ch >= 0 && ch < remote->workBuffer.getNumChannels()) {
                            if (!remote->resetSafetyMuted && !mMainRecvMute.get() && hasMetMixBuffer)
                                metMixBuffer.addFrom(0, 0, remote->workBuffer, ch, 0, numSamples);
                            remote->workBuffer.clear(ch, 0, numSamples);
                        }
                    }
                }

                // record individual tracks pre-compressor/level/pan, ignoring muting/solo, raw material
                if (recordingBlock && remote->recorderId != 0 && mRecorderEngine.isPeerActive(remote->recorderId)) {
                    const float* tmpbuf[MAX_PANNERS];
                    const int peerChans = jlimit(1, MAX_PANNERS, remote->recvChannels > 0 ? remote->recvChannels : 2);
                    const int workChans = remote->workBuffer.getNumChannels();
                    for (int i = 0; i < peerChans; ++i) {
                        tmpbuf[i] = (i < remote->recvChannels && i < workChans) ? remote->workBuffer.getReadPointer(i)
                                                                                : silentBuffer.getReadPointer(0);
                    }
                    mRecorderEngine.writePeer(remote->recorderId, tmpbuf, peerChans, numSamples);
                }

                // write out per-user output bus
                if (remote->recvActive && remote->recvChannels > 0) {
                    if (auto userbus = getBus(false, OutUserBaseBusIndex + rindex)) {
                        if (userbus->isEnabled()) {
                            int index = getChannelIndexInProcessBlockBuffer(false, OutUserBaseBusIndex + rindex, 0);
                            int cnt = getChannelCountOfBus(false, OutUserBaseBusIndex + rindex);
                            for (int i = 0; i < cnt; ++i) {
                                if (i < remote->recvChannels) {
                                    buffer.copyFrom(index + i, 0, remote->workBuffer, i, 0, numSamples);
                                } else {
                                    // it should already be clear
                                    // buffer.clear(index+i, 0, numSamples);
                                }
                            }
                        }
                    }
                }

                // SonoRoom: mix pre-fader shared reverb sends before peer gain/fader is applied.
                // Mute (recvAllow/recvActive/resetSafetyMuted/mainRecvMute) still gates the send.
                if (canProcessSharedReverb && sharedReverbHosting.load(std::memory_order_acquire)) {
                    const auto tapMode = static_cast<roomsharedreverb::SendTapMode>(
                        remote->sharedReverbTapMode.load(std::memory_order_relaxed));
                    const bool effectivePreFader =
                        roomsharedreverb::isEffectivePreFader(sharedReverbPreFaderGlobal, tapMode);
                    if (roomsharedreverb::shouldMixPeerPreFader(
                            true, remote->inSharedReverbRoom.load(std::memory_order_acquire), remote->recvAllow,
                            remote->recvActive, remote->resetSafetyMuted, mMainRecvMute.get(), effectivePreFader)) {
                        const int chans = jmin(remote->recvChannels, remote->workBuffer.getNumChannels());
                        for (int c = 0; c < chans; ++c)
                            sharedReverbBuffer.addFrom(c % 2, 0, remote->workBuffer, c, 0, numSamples);
                        if (chans == 1)
                            sharedReverbBuffer.addFrom(1, 0, remote->workBuffer, 0, 0, numSamples);
                    }
                }

                // apply effects

                float usegain =
                    remote->gain * vcaBank.getEffectiveGain(remote->vcaGroup.load(std::memory_order_relaxed));
                bool wasSilent = false;

                bool forceSilent = false;

                // we get the stuff, but ignore it (either muted or others soloed)
                if (!remote->recvActive || (anysoloed && !remote->soloed) || remote->resetSafetyMuted) {

                    usegain = 0.0f;
                    forceSilent = true;

                    if (remote->_lastgain <= 0.0f) {
                        wasSilent = true;
                    }
                }

                if (wasSilent) {
                    // Steady-state muted / solo-excluded peer: skip the gain ramp, meter scan and peak fold.
                    // workBufferReady is cleared because skipping the in-place ChannelGroup pass no longer
                    // zeroes workBuffer for solo-muted peers whose receive sink is still active; post-fader
                    // shared reverb and Aux 2 must never mix that raw audio.
                    remote->workBufferReady.store(false, std::memory_order_relaxed);
                    remote->_lastgain = 0.0f;
                    for (auto cgi = 0; cgi < remoteGroupCount; ++cgi)
                        remote->chanGroups[cgi].mainProcState.lastlevel = 0.0f;
                    remote->recvMeterSource.measureSilence();
                    remote->mixerLoudnessMeter.processSilence(numSamples);
                    ++rindex;
                    continue;
                }

                bool anysubsolo = false;
                for (auto cgi = 0; cgi < remoteGroupCount; ++cgi) {
                    if (remote->chanGroups[cgi].params.soloed) {
                        anysubsolo = true;
                        break;
                    }
                }

                for (auto cgi = 0; cgi < remoteGroupCount; ++cgi) {
                    remote->chanGroups[cgi].processBlock(
                        remote->workBuffer, remote->workBuffer, remote->chanGroups[cgi].params.chanStartIndex,
                        remote->chanGroups[cgi].params.numChannels, numSamples, usegain);
                }

                remote->_lastgain = usegain;

                const int workChans = remote->workBuffer.getNumChannels();
                const int activeChans = remote->recvChannels > 0 ? jmin(remote->recvChannels, workChans) : workChans;
                float channelPeaks[MAX_CHANNELS] = {0.0f};
                remote->recvMeterSource.measureBlock(remote->workBuffer, 0, numSamples, activeChans, channelPeaks,
                                                     MAX_CHANNELS);
                // Peaks are only supplied by measureBlock() for its configured, non-suspended channels;
                // fall back to a direct scan for any remaining active channels.
                const int measuredPeakChannels =
                    remote->recvMeterSource.isSuspended()
                        ? 0
                        : jmin(jmin(MAX_CHANNELS, activeChans), remote->recvMeterSource.getNumChannels());
                float peakL = 0.0f;
                float peakR = 0.0f;
                for (int ch = 0; ch < activeChans; ++ch) {
                    const float chPeak = ch < measuredPeakChannels ? channelPeaks[ch]
                                                                   : remote->workBuffer.getMagnitude(ch, 0, numSamples);
                    if ((ch & 1) == 0)
                        peakL = jmax(peakL, chPeak);
                    else
                        peakR = jmax(peakR, chPeak);
                }
                const auto storeMaxPeak = [](std::atomic<float>& target, float value) noexcept {
                    auto pending = target.load(std::memory_order_relaxed);
                    while (pending < value) {
                        if (target.compare_exchange_weak(pending, value, std::memory_order_relaxed))
                            break;
                    }
                };
                storeMaxPeak(remote->mixerMeterPeak, peakL);
                storeMaxPeak(remote->mixerMeterPeakR, peakR);
                if (remote->recvAllow && !wasSilent) {
                    const float* const* meterChannels = remote->workBuffer.getArrayOfReadPointers();
                    remote->mixerLoudnessMeter.processBlock(meterChannels, jmin(2, activeChans), numSamples);
                } else {
                    remote->mixerLoudnessMeter.processSilence(numSamples);
                }
                const float blockPeak = jmax(peakL, peakR);
                storeMaxPeak(remote->recvMeterPeak, blockPeak);

                ++rindex;

                if (wasSilent)
                    continue; // can skip the rest, already fully muted/absent

                float tgain =
                    mainBusOutputChannels == 1 && remote->recvChannels > 0 ? 1.0f / (float)remote->recvChannels : 1.0f;
                tgain *= usegain; // handles main solo

                remote->receiveInsert->withLocalAudio(
                    remote->workBuffer, remote->recvChannels, numSamples, [&](auto& localAudio) {
                        for (auto i = 0; i < remoteGroupCount; ++i) {
                            // apply solo muting to the gain here
                            float adjgain = anysubsolo && !remote->chanGroups[i].params.soloed ? 0.0f : tgain;
                            // todo change dest ch target
                            int dstch = remote->chanGroups[i].params.panDestStartIndex;
                            int dstcnt = jmin(totalOutputChannels, remote->chanGroups[i].params.panDestChannels);
                            remote->chanGroups[i].processPan(localAudio, remote->chanGroups[i].params.chanStartIndex,
                                                             tempBuffer, dstch, dstcnt, numSamples, adjgain);
                        }
                    });
            }

            // send out final outputs.
            // Mix backing track into a dedicated peer-send copy (backingSendWorkBuffer) so
            // sendWorkBuffer stays purely user voice and never leaks into SelfStream,
            // selfStreamInsert, shared reverb, or Aux 2.
            const bool mixBackingToPeers =
                !audioPeers.empty() && backingActive && (backingSendGain > 0.0f || mLastBackingTrackSendGain > 0.0f) &&
                sendWorkBuffer.getNumChannels() >= 1 &&
                roomaudio::fits(backingSendWorkBuffer, sendWorkBuffer.getNumChannels(), numSamples);
            if (mixBackingToPeers) {
                const int sendBufChans = sendWorkBuffer.getNumChannels();
                for (int ch = 0; ch < sendBufChans; ++ch)
                    backingSendWorkBuffer.copyFrom(ch, 0, sendWorkBuffer, ch, 0, numSamples);
                const int targetSendCh = jmin(2, sendBufChans);
                if (targetSendCh >= 2 && sendPanChannels >= 2) {
                    for (int ch = 0; ch < 2; ++ch) {
                        if (backingSendGain != mLastBackingTrackSendGain) {
                            backingSendWorkBuffer.addFromWithRamp(ch, 0, backingTrackBuffer.getReadPointer(ch),
                                                                  numSamples, mLastBackingTrackSendGain,
                                                                  backingSendGain);
                        } else {
                            backingSendWorkBuffer.addFrom(ch, 0, backingTrackBuffer, ch, 0, numSamples,
                                                          backingSendGain);
                        }
                    }
                    float* sendPtrs[2] = {backingSendWorkBuffer.getWritePointer(0),
                                          backingSendWorkBuffer.getWritePointer(1)};
                    RoomSafetyGuard::sanitizeBlock(sendPtrs, 2, numSamples);
                } else {
                    // Mono send: sum stereo backing track L+R at -6 dB into channel 0.
                    if (backingSendGain != mLastBackingTrackSendGain) {
                        backingSendWorkBuffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(0), numSamples,
                                                              0.5f * mLastBackingTrackSendGain, 0.5f * backingSendGain);
                        backingSendWorkBuffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(1), numSamples,
                                                              0.5f * mLastBackingTrackSendGain, 0.5f * backingSendGain);
                    } else {
                        backingSendWorkBuffer.addFrom(0, 0, backingTrackBuffer, 0, 0, numSamples,
                                                      0.5f * backingSendGain);
                        backingSendWorkBuffer.addFrom(0, 0, backingTrackBuffer, 1, 0, numSamples,
                                                      0.5f * backingSendGain);
                    }
                    float* sendPtr0 = backingSendWorkBuffer.getWritePointer(0);
                    RoomSafetyGuard::sanitizeBlock(&sendPtr0, 1, numSamples);
                }
            }
            const auto& peerSendSrc = mixBackingToPeers ? backingSendWorkBuffer : sendWorkBuffer;
            for (auto* remote : audioPeers) {
                if (!remote->oursource)
                    continue;
                const int reqChans = jmax(1, remote->sendChannels);
                if (roomaudio::fits(peerSendSrc, reqChans, numSamples)) {
                    remote->oursource->process(const_cast<const float**>(peerSendSrc.getArrayOfReadPointers()),
                                               numSamples, t);
                } else if (fits(workBuffer, reqChans)) {
                    const int copyChans = jmin(reqChans, peerSendSrc.getNumChannels());
                    for (int channel = 0; channel < copyChans; ++channel)
                        workBuffer.copyFrom(channel, 0, peerSendSrc, channel, 0, numSamples);
                    for (int channel = copyChans; channel < reqChans; ++channel)
                        workBuffer.clear(channel, 0, numSamples);
                    remote->oursource->process(const_cast<const float**>(workBuffer.getArrayOfReadPointers()),
                                               numSamples, t);
                }
            }

            // update last state
            for (auto* remote : audioPeers) {
                for (int i = 0; i < remote->recvChannels; ++i) {
                    const float pan = remote->recvChannels == 2 ? remote->recvStereoPan[i] : remote->recvPan[i];

                    remote->recvPanLast[i] = pan;
                }
            }

            if (numSamples > 0 && sharedReverbHasHost.load(std::memory_order_acquire)) {
                // SonoRoom RT fix: never allocate here on the audio thread. The buffer is
                // pre-sized in ensureBuffers() and pre-cleared before the peer loop above.
                if (canProcessSharedReverb && sharedReverbHosting.load(std::memory_order_acquire)) {
                    const roomsharedreverb::SendState state{true, mMainSendMute.get(), isSharedReverbSendMuted(),
                                                            isSharedReverbBypassed()};
                    const int hostMeterChannels =
                        roomsharedreverb::hostMeterChannelCount(sendCh > 0 ? voiceSendChannels : realsendchans);
                    if (state.mixHostInput())
                        sharedReverbHostMeter.measureBlock(sendWorkBuffer, 0, numSamples, hostMeterChannels);
                    bool wetProcessed = false;
                    if (!state.processPlugin()) {
                        // Bypassed: never run the plugin or leak dry audio into the wet return.
                        sharedReverbBuffer.clear(0, numSamples);
                    } else {
                        auto addStereoFolded = [](AudioSampleBuffer& dest, const AudioSampleBuffer& src, int srcChans,
                                                  int samples) {
                            const int chans = jmin(srcChans, src.getNumChannels());
                            for (int c = 0; c < chans; ++c)
                                dest.addFrom(c % 2, 0, src, c, 0, samples);
                            if (chans == 1)
                                dest.addFrom(1, 0, src, 0, 0, samples);
                        };
                        const bool processed = sharedReverbHostPlugin.tryProcessOnAudioThread(
                            [&](AudioPluginInstance& plugin, int pluginBlockSize, MidiBuffer& midi) {
                                const int ownChannels = jmin(sendPanChannels, sendWorkBuffer.getNumChannels());
                                if (state.mixHostInput()) {
                                    int mixedOwn = 0;
                                    int firstOwnChan = -1;
                                    for (int c = 0; c < ownChannels; ++c) {
                                        if (c == metSendChannel)
                                            continue;
                                        if (firstOwnChan < 0)
                                            firstOwnChan = c;
                                        sharedReverbBuffer.addFrom(mixedOwn % 2, 0, sendWorkBuffer, c, 0, numSamples);
                                        ++mixedOwn;
                                    }
                                    if (mixedOwn == 1 && firstOwnChan >= 0)
                                        sharedReverbBuffer.addFrom(1, 0, sendWorkBuffer, firstOwnChan, 0, numSamples);
                                }
                                for (auto* peer : audioPeers) {
                                    const auto tapMode = static_cast<roomsharedreverb::SendTapMode>(
                                        peer->sharedReverbTapMode.load(std::memory_order_relaxed));
                                    const roomsharedreverb::PeerMixContext mixCtx{
                                        true,
                                        peer->inSharedReverbRoom.load(std::memory_order_acquire),
                                        peer->recvAllow,
                                        peer->recvActive,
                                        peer->resetSafetyMuted,
                                        mMainRecvMute.get(),
                                        roomsharedreverb::isEffectivePreFader(sharedReverbPreFaderGlobal, tapMode)};
                                    if (!mixCtx.shouldMixPostFader())
                                        continue;
                                    const ScopedTryReadLock sinkLock(peer->sinkLock);
                                    if (!sinkLock.isLocked() || !peer->workBufferReady.load(std::memory_order_relaxed))
                                        continue;
                                    addStereoFolded(sharedReverbBuffer, peer->workBuffer, peer->recvChannels,
                                                    numSamples);
                                }
                                for (int offset = 0; offset < numSamples;) {
                                    const int count = jmin(pluginBlockSize, numSamples - offset);
                                    AudioBuffer<float> wet(sharedReverbBuffer.getArrayOfWritePointers(), 2, offset,
                                                           count);
                                    midi.clear();
                                    plugin.processBlock(wet, midi);
                                    offset += count;
                                }
                                if (state.sendWetAudio()) {
                                    if (auto* wetSource = sharedReverbSourceAudio.load(std::memory_order_acquire)) {
                                        const float* channels[]{sharedReverbBuffer.getReadPointer(0),
                                                                sharedReverbBuffer.getReadPointer(1)};
                                        wetSource->process(channels, numSamples, t);
                                    }
                                }
                            });
                        if (!processed) {
                            // Never leak pre-fader dry audio into the wet return if the plugin is unavailable/paused.
                            sharedReverbBuffer.clear(0, numSamples);
                        }
                        wetProcessed = processed;
                    }
                    // Pre-fader 100% wet stereo output (Host PRE meter view).
                    sharedReverbSendMeter.measureBlock(sharedReverbBuffer, 0, numSamples);
                    if (state.processPlugin() && wetProcessed) {
                        const float* const* hostLoudnessChannels = sharedReverbBuffer.getArrayOfReadPointers();
                        sharedReverbHostLoudnessMeter.processBlock(hostLoudnessChannels, 2, numSamples);
                    } else {
                        sharedReverbHostLoudnessMeter.processSilence(numSamples);
                    }
                } else if (canProcessSharedReverb) {
                    for (auto* peer : audioPeers) {
                        if (peer->isSharedReverbHost.load(std::memory_order_acquire) && peer->recvAllow &&
                            !mMainRecvMute.get()) {
                            const ScopedTryReadLock sinkLock(peer->sinkLock);
                            if (sinkLock.isLocked() && peer->sharedWetSink &&
                                numSamples <= peer->sharedWetSinkBlockSize) {
                                float* channels[]{sharedReverbBuffer.getWritePointer(0),
                                                  sharedReverbBuffer.getWritePointer(1)};
                                peer->sharedWetSink->process(channels, numSamples, t);
                            }
                            break;
                        }
                    }
                }
                if (canProcessSharedReverb) {
                    sharedWetLevel =
                        roomsharedreverb::localWetOutputGain(sharedReverbHearEnabled.get(), sharedReverbLevel.get());
                    const bool sharedReverbRamp = fabsf(sharedWetLevel - mLastSharedReverbLevel) > 0.00001f;
                    for (int ch = 0; ch < 2; ++ch) {
                        if (sharedReverbRamp)
                            sharedReverbBuffer.applyGainRamp(ch, 0, numSamples, mLastSharedReverbLevel, sharedWetLevel);
                        else
                            sharedReverbBuffer.applyGain(ch, 0, numSamples, sharedWetLevel);
                    }
                    sharedReverbReadyForMix = true;
                    sharedReverbReturnMeter.measureBlock(sharedReverbBuffer, 0, numSamples);
                    if (sharedWetLevel > 0.0f || mLastSharedReverbLevel > 0.0f) {
                        const float* const* returnChannels = sharedReverbBuffer.getArrayOfReadPointers();
                        sharedReverbReturnLoudnessMeter.processBlock(returnChannels, 2, numSamples);
                    } else {
                        sharedReverbReturnLoudnessMeter.processSilence(numSamples);
                    }
                    if (!sharedReverbHosting.load(std::memory_order_acquire))
                        sharedReverbHostLoudnessMeter.processSilence(numSamples);
                }
            } else if (numSamples > 0) {
                sharedReverbHostLoudnessMeter.processSilence(numSamples);
                sharedReverbReturnLoudnessMeter.processSilence(numSamples);
            }
        }); // SonoRoom: end mAudioPeerRoster.withPeers

        // end scoped lock
    }

    // BEGIN MAIN OUTPUT BUFFER WRITING

    bool dryrampit = (fabsf(drynow - mLastDry) > 0.00001);

    // process monitoring

    clearOutput(0, numSamples);

    // add from tempBuffer (audio from remote peers)
    for (int channel = 0; channel < totalOutputChannels; ++channel) {

        buffer.addFrom(channel, 0, tempBuffer, channel, 0, numSamples);
    }
    if (sharedReverbReadyForMix && (sharedWetLevel != 0.0f || mLastSharedReverbLevel != 0.0f)) {
        for (int channel = 0; channel < jmin(2, mainBusOutputChannels); ++channel)
            buffer.addFrom(channel, 0, sharedReverbBuffer, channel, 0, numSamples);
    }

    mHasRemoteMetronome.store(anyRemoteMet, std::memory_order_relaxed);
    const bool hasAnyMet = (hasMetBuffer && metenabled) || anyRemoteMet;
    const float effectiveMetGain = metmuted ? 0.0f : metgain;
    if (hasMetMixBuffer) {
        if (hasAnyMet) {
            if (fabsf(effectiveMetGain - mLastMetGain) > 0.00001f)
                metMixBuffer.applyGainRamp(0, 0, numSamples, mLastMetGain, effectiveMetGain);
            else
                metMixBuffer.applyGain(0, 0, numSamples, effectiveMetGain);
        }
        metMeterSource.measureBlock(metMixBuffer, 0, numSamples);
        if (hasAnyMet && (effectiveMetGain != 0.0f || mLastMetGain != 0.0f)) {
            const float* const* metChannels = metMixBuffer.getArrayOfReadPointers();
            metLoudnessMeter.processBlock(metChannels, 1, numSamples);
        } else {
            metLoudnessMeter.processSilence(numSamples);
        }
    }

    const auto applyOutputGain = [&](auto& mix, int channels) {
        for (int channel = 0; channel < channels; ++channel) {
            if (fabsf(wetnow - mLastWet) > 0.00001)
                mix.applyGainRamp(channel, 0, numSamples, mLastWet, wetnow);
            else
                mix.applyGain(channel, 0, numSamples, wetnow);
        }
    };

    const bool streamMuted = selfStreamMuted.load(std::memory_order_acquire);
    const bool sendMuted = mMainSendMute.get();
    const bool audition = selfStreamAudition.load(std::memory_order_acquire);
    const auto masterTarget = getMasterInsertTarget();
    const bool monitorStreamMix = isMasterMonitorStreamMixEnabled();
    const bool externalStreamConsumer = externalStreamConsumerActive.load(std::memory_order_acquire);

    // Snapshot Shared Aux 2 state once so demand gating and Aux 2 routing stay consistent.
    bool aux2HasOutput = false;
    roomsharedaux::BusRuntimeState aux2State{};
    aux2State.bypassed = sharedAux2Bypassed.load(std::memory_order_acquire);
    aux2State.muted = sharedAux2Muted.load(std::memory_order_acquire);
    aux2State.soloed = sharedAux2Soloed.load(std::memory_order_acquire);
    aux2State.hasPlugins = mSharedAux2Rack && mSharedAux2Rack->hasAnySlot();
    aux2State.returnGain = roomsharedaux::clampReturnGain(sharedAux2ReturnGain.load(std::memory_order_acquire));
    const bool aux2BufferOk = numSamples > 0 && fits(sharedAux2BusBuffer, 2);
    const bool aux2CanRun = !aux2State.bypassed && !aux2State.muted && aux2State.hasPlugins && aux2BufferOk;
    const float selfAux2Send = aux2CanRun ? selfSharedAux2SendGain.load(std::memory_order_acquire) : 0.0f;
    const bool sharedAux2WantsSelf = aux2CanRun && roomsharedaux::shouldRouteSelfToAux(sendMuted, selfAux2Send);

    const auto streamDemand = roomstream::evaluateStreamDemand({
        fits(streamMixBuffer, 2),
        fits(selfStreamWorkBuffer, 2),
        externalStreamConsumer,
        masterTarget == MasterInsertTarget::StreamMix,
        monitorStreamMix,
        micTestLoopback,
        streamMuted,
        audition,
        sharedAux2WantsSelf,
    });
    const auto streamTransitions = mStreamDemandTracker.update(streamDemand);
    const bool needStreamMix = streamDemand.needStreamMix;
    const bool needSelfStream = streamDemand.needSelfStream;

    if (!needSelfStream) {
        selfStreamPeakL.store(0.0f, std::memory_order_relaxed);
        selfStreamPeakR.store(0.0f, std::memory_order_relaxed);
        selfStreamLoudnessMeter.processSilence(numSamples);
        mLastSelfStreamGain = 0.0f;
        mLastSelfStreamPanL = 1.0f;
        mLastSelfStreamPanR = 1.0f;
    } else {
        selfStreamWorkBuffer.clear(0, numSamples);
        if (!sendMuted) {
            int voiceIdx = 0;
            for (int ch = 0; ch < sendPanChannels; ++ch) {
                if (ch == metSendChannel)
                    continue;
                if (voiceIdx < 2)
                    selfStreamWorkBuffer.copyFrom(voiceIdx, 0, sendWorkBuffer, ch, 0, numSamples);
                else
                    selfStreamWorkBuffer.addFrom(voiceIdx % 2, 0, sendWorkBuffer, ch, 0, numSamples);
                ++voiceIdx;
            }
            if (voiceIdx == 1)
                selfStreamWorkBuffer.copyFrom(1, 0, selfStreamWorkBuffer, 0, 0, numSamples);
        }
        RoomSafetyGuard::sanitizeBlock(selfStreamWorkBuffer.getArrayOfWritePointers(), 2, numSamples);

        const float sgain = selfStreamGain.load(std::memory_order_acquire) *
                            vcaBank.getEffectiveGain(selfStreamVcaGroup.load(std::memory_order_relaxed));
        const float span = selfStreamPan.load(std::memory_order_acquire);
        const float panL = span >= 0.0f ? (1.0f - span) : 1.0f;
        const float panR = span >= 0.0f ? 1.0f : (1.0f + span);
        if (streamTransitions.selfStreamWokeUp) {
            mLastSelfStreamGain = 0.0f;
            mLastSelfStreamPanL = panL;
            mLastSelfStreamPanR = panR;
        }

        selfStreamInsert->withLocalAudio(selfStreamWorkBuffer, 2, numSamples, [&](auto& audio) {
            const float gainL = sgain * panL;
            const float gainR = sgain * panR;
            const float lastGainL = mLastSelfStreamGain * mLastSelfStreamPanL;
            const float lastGainR = mLastSelfStreamGain * mLastSelfStreamPanR;
            if (fabsf(gainL - lastGainL) > 0.00001f)
                audio.applyGainRamp(0, 0, numSamples, lastGainL, gainL);
            else
                audio.applyGain(0, 0, numSamples, gainL);
            if (audio.getNumChannels() > 1) {
                if (fabsf(gainR - lastGainR) > 0.00001f)
                    audio.applyGainRamp(1, 0, numSamples, lastGainR, gainR);
                else
                    audio.applyGain(1, 0, numSamples, gainR);
            }
            mLastSelfStreamGain = sgain;
            mLastSelfStreamPanL = panL;
            mLastSelfStreamPanR = panR;
            if (!streamMuted) {
                const float peakL = audio.getMagnitude(0, 0, numSamples);
                const float peakR = audio.getNumChannels() > 1 ? audio.getMagnitude(1, 0, numSamples) : peakL;
                selfStreamPeakL.store(peakL, std::memory_order_relaxed);
                selfStreamPeakR.store(peakR, std::memory_order_relaxed);
                const float* const* loudnessChannels = audio.getArrayOfReadPointers();
                selfStreamLoudnessMeter.processBlock(loudnessChannels, jmin(2, audio.getNumChannels()), numSamples);
            } else {
                selfStreamPeakL.store(0.0f, std::memory_order_relaxed);
                selfStreamPeakR.store(0.0f, std::memory_order_relaxed);
                selfStreamLoudnessMeter.processSilence(numSamples);
            }
            if (&audio != &selfStreamWorkBuffer) {
                for (int ch = 0; ch < 2 && ch < audio.getNumChannels(); ++ch)
                    selfStreamWorkBuffer.copyFrom(ch, 0, audio, ch, 0, numSamples);
            }
        });
    }

    const bool hasMetOut = hasAnyMet && !metmuted && hasMetMixBuffer && fits(metOutBuffer, totalOutputChannels);
    if (hasMetOut) {
        metOutBuffer.clear(0, numSamples);
        const int dstch = mMetChannelGroup.params.monDestStartIndex;
        const int dstcnt = jmin(totalOutputChannels, mMetChannelGroup.params.monDestChannels);
        const auto metOutGain = mMetChannelGroup.params.gain;
        mMetChannelGroup.processMonitor(metMixBuffer, 0, metOutBuffer, dstch, dstcnt, numSamples, metOutGain);
    }

    // SonoRoom P4-2: Aux 2 (Shared Delay / Glue Bus) — strictly lock-free & allocation-free.
    // Fast-path skips clearing/processing when bypassed, muted, empty rack, or all sends are zero.
    if (aux2CanRun) {
        sharedAux2BusBuffer.clear(0, numSamples);
        for (auto* peer : mRemotePeers) {
            const float peerAux2Send = peer->sharedAux2SendGain.load(std::memory_order_relaxed);
            if (!roomsharedaux::shouldRoutePeerToAux(peer->recvAllow, peer->recvActive, peer->resetSafetyMuted,
                                                     mMainRecvMute.get(), peerAux2Send)) {
                continue;
            }
            const ScopedTryReadLock sinkLock(peer->sinkLock);
            if (!sinkLock.isLocked() || !peer->workBufferReady.load(std::memory_order_relaxed))
                continue;
            const int chans = jmin(peer->recvChannels, peer->workBuffer.getNumChannels());
            if (chans <= 0)
                continue;
            for (int c = 0; c < chans; ++c)
                sharedAux2BusBuffer.addFrom(c % 2, 0, peer->workBuffer, c, 0, numSamples, peerAux2Send);
            if (chans == 1)
                sharedAux2BusBuffer.addFrom(1, 0, peer->workBuffer, 0, 0, numSamples, peerAux2Send);
            aux2State.anySendActive = true;
        }
        if (needSelfStream && sharedAux2WantsSelf) {
            for (int ch = 0; ch < 2; ++ch)
                sharedAux2BusBuffer.addFrom(ch, 0, selfStreamWorkBuffer, ch, 0, numSamples, selfAux2Send);
            aux2State.anySendActive = true;
        }
    }
    if (roomsharedaux::shouldProcessBus(aux2State) && aux2BufferOk) {
        RoomSafetyGuard::sanitizeBlock(sharedAux2BusBuffer.getArrayOfWritePointers(), 2, numSamples);
        mSharedAux2Rack->withLocalAudio(sharedAux2BusBuffer, 2, numSamples, [&](auto& audio) {
            const float retGain = aux2State.returnGain;
            if (fabsf(retGain - mLastSharedAux2ReturnGain) > 0.00001f) {
                for (int ch = 0; ch < 2 && ch < audio.getNumChannels(); ++ch)
                    audio.applyGainRamp(ch, 0, numSamples, mLastSharedAux2ReturnGain, retGain);
            } else {
                for (int ch = 0; ch < 2 && ch < audio.getNumChannels(); ++ch)
                    audio.applyGain(ch, 0, numSamples, retGain);
            }
            mLastSharedAux2ReturnGain = retGain;
            RoomSafetyGuard::sanitizeBlock(audio.getArrayOfWritePointers(), jmin(2, audio.getNumChannels()),
                                           numSamples);
            if (&audio != &sharedAux2BusBuffer) {
                for (int ch = 0; ch < 2 && ch < audio.getNumChannels(); ++ch)
                    sharedAux2BusBuffer.copyFrom(ch, 0, audio, ch, 0, numSamples);
            }
        });
        const float peakL = sharedAux2BusBuffer.getMagnitude(0, 0, numSamples);
        const float peakR = sharedAux2BusBuffer.getMagnitude(1, 0, numSamples);
        sharedAux2PeakL.store(peakL, std::memory_order_relaxed);
        sharedAux2PeakR.store(peakR, std::memory_order_relaxed);
        sharedAux2ReturnMeter.measureBlock(sharedAux2BusBuffer, 0, numSamples);
        sharedAux2LoudnessMeter.processBlock(sharedAux2BusBuffer.getArrayOfReadPointers(), 2, numSamples);
        aux2HasOutput = true;
    } else {
        mLastSharedAux2ReturnGain = 0.0f;
        sharedAux2PeakL.store(0.0f, std::memory_order_relaxed);
        sharedAux2PeakR.store(0.0f, std::memory_order_relaxed);
        sharedAux2LoudnessMeter.processSilence(numSamples);
    }

    if (needStreamMix) {
        const int streamChannels = jmin(2, totalOutputChannels);
        streamMixBuffer.clear(0, numSamples);
        for (int channel = 0; channel < streamChannels; ++channel)
            streamMixBuffer.copyFrom(channel, 0, buffer, channel, 0, numSamples);
        if (streamChannels == 1)
            streamMixBuffer.copyFrom(1, 0, streamMixBuffer, 0, 0, numSamples);
        if (needSelfStream && !streamMuted) {
            for (int ch = 0; ch < 2; ++ch)
                streamMixBuffer.addFrom(ch, 0, selfStreamWorkBuffer, ch, 0, numSamples);
        }
        if (aux2HasOutput &&
            roomsharedaux::shouldOutputToStream(aux2State, sharedAux2ToStream.load(std::memory_order_acquire))) {
            for (int ch = 0; ch < 2; ++ch)
                streamMixBuffer.addFrom(ch, 0, sharedAux2BusBuffer, ch, 0, numSamples);
        }
        if (hasMetOut && metsendtostream) {
            const int metChannels = jmin(2, totalOutputChannels);
            for (int ch = 0; ch < metChannels; ++ch)
                streamMixBuffer.addFrom(ch, 0, metOutBuffer, ch, 0, numSamples);
            if (metChannels == 1)
                streamMixBuffer.addFrom(1, 0, metOutBuffer, 0, 0, numSamples);
        }
        const float backingStreamGain = (backingActive && backingSendToStream) ? backingLocalGain : 0.0f;
        if (backingActive && (backingStreamGain > 0.0f || mLastBackingTrackStreamGain > 0.0f)) {
            for (int ch = 0; ch < 2; ++ch) {
                if (backingStreamGain != mLastBackingTrackStreamGain) {
                    streamMixBuffer.addFromWithRamp(ch, 0, backingTrackBuffer.getReadPointer(ch), numSamples,
                                                    mLastBackingTrackStreamGain, backingStreamGain);
                } else {
                    streamMixBuffer.addFrom(ch, 0, backingTrackBuffer, ch, 0, numSamples, backingStreamGain);
                }
            }
        }
        mLastBackingTrackStreamGain = backingStreamGain;
        applyOutputGain(streamMixBuffer, 2);
    } else {
        mLastBackingTrackStreamGain = 0.0f;
    }

    for (int channel = 0; channel < totalOutputChannels; ++channel) {
        if (dryrampit)
            buffer.addFromWithRamp(channel, 0, inputBuffer.getReadPointer(channel), numSamples, mLastDry, drynow);
        else
            buffer.addFrom(channel, 0, inputBuffer, channel, 0, numSamples, drynow);
    }
    if (needSelfStream && !streamMuted && audition && !micTestLoopback) {
        for (int ch = 0; ch < jmin(2, totalOutputChannels); ++ch)
            buffer.addFrom(ch, 0, selfStreamWorkBuffer, ch, 0, numSamples);
    }
    if (aux2HasOutput && !micTestLoopback &&
        roomsharedaux::shouldOutputToMonitor(aux2State, sharedAux2ToMonitor.load(std::memory_order_acquire))) {
        for (int ch = 0; ch < jmin(2, totalOutputChannels); ++ch)
            buffer.addFrom(ch, 0, sharedAux2BusBuffer, ch, 0, numSamples);
    }
    if (hasMetOut && !micTestLoopback) {
        for (int ch = 0; ch < totalOutputChannels; ++ch)
            buffer.addFrom(ch, 0, metOutBuffer, ch, 0, numSamples);
    }
    const float backingMonitorGain = (backingActive && !micTestLoopback) ? backingLocalGain : 0.0f;
    if (backingActive && !micTestLoopback && (backingMonitorGain > 0.0f || mLastBackingTrackMonitorGain > 0.0f)) {
        if (totalOutputChannels >= 2) {
            for (int ch = 0; ch < 2; ++ch) {
                if (backingMonitorGain != mLastBackingTrackMonitorGain) {
                    buffer.addFromWithRamp(ch, 0, backingTrackBuffer.getReadPointer(ch), numSamples,
                                           mLastBackingTrackMonitorGain, backingMonitorGain);
                } else {
                    buffer.addFrom(ch, 0, backingTrackBuffer, ch, 0, numSamples, backingMonitorGain);
                }
            }
        } else if (totalOutputChannels == 1) {
            if (backingMonitorGain != mLastBackingTrackMonitorGain) {
                buffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(0), numSamples,
                                       0.5f * mLastBackingTrackMonitorGain, 0.5f * backingMonitorGain);
                buffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(1), numSamples,
                                       0.5f * mLastBackingTrackMonitorGain, 0.5f * backingMonitorGain);
            } else {
                buffer.addFrom(0, 0, backingTrackBuffer, 0, 0, numSamples, 0.5f * backingMonitorGain);
                buffer.addFrom(0, 0, backingTrackBuffer, 1, 0, numSamples, 0.5f * backingMonitorGain);
            }
        }
    }
    mLastBackingTrackMonitorGain = backingMonitorGain;
    mLastBackingTrackSendGain = backingActive ? backingSendGain : 0.0f;
    applyOutputGain(buffer, mainBusOutputChannels);

    // output to lock-free multitrack recorder if active
    if (recordingBlock) {
        const bool recSelf = mRecorderEngine.isBusActive(roomrecorder::BusStem::Self);
        const bool recMixMinus = mRecorderEngine.isBusActive(roomrecorder::BusStem::MixMinus);
        const bool recMaster = mRecorderEngine.isBusActive(roomrecorder::BusStem::Master);
        const bool recAux1 = mRecorderEngine.isBusActive(roomrecorder::BusStem::SharedAux1);
        const bool recAux2 = mRecorderEngine.isBusActive(roomrecorder::BusStem::SharedAux2);

        if (recSelf && (!recordInputPreFx || recordPreFX)) {
            const auto& selfBuffer = recordPreFX ? inputPreBuffer : inputPostBuffer;
            const float* const* inbufs = selfBuffer.getArrayOfReadPointers();
            const bool silenceWhenMuted = mRecordInputSilenceWhenMuted.load(std::memory_order_relaxed);
            const float* useinbufs[MAX_PANNERS];
            int outIdx = 0;
            int chindex = 0;
            for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
                const int chcnt = mInputChannelGroups[i].params.numChannels;
                const bool silenceIns = silenceWhenMuted && (inGain == 0.0f || mInputChannelGroups[i].params.muted);
                const int groupRecChans = mSelfRecordChans[i];
                for (int j = 0; j < groupRecChans && outIdx < MAX_PANNERS; ++j) {
                    useinbufs[outIdx++] = (j < chcnt && chindex + j < selfBuffer.getNumChannels() && !silenceIns)
                                              ? inbufs[chindex + j]
                                              : silentBuffer.getReadPointer(0);
                }
                chindex += chcnt;
            }
            while (outIdx < mSelfRecordChannels && outIdx < MAX_PANNERS)
                useinbufs[outIdx++] = silentBuffer.getReadPointer(0);

            if (outIdx > 0)
                mRecorderEngine.writeBus(roomrecorder::BusStem::Self, useinbufs, outIdx, numSamples);
        }

        if (recAux1 && sharedReverbReadyForMix && fits(sharedReverbBuffer, 2)) {
            mRecorderEngine.writeBus(roomrecorder::BusStem::SharedAux1, sharedReverbBuffer.getArrayOfReadPointers(), 2,
                                     numSamples);
        }

        if (recAux2 && aux2HasOutput && aux2BufferOk) {
            mRecorderEngine.writeBus(roomrecorder::BusStem::SharedAux2, sharedAux2BusBuffer.getArrayOfReadPointers(), 2,
                                     numSamples);
        }

        if ((recMixMinus || recMaster) && fits(workBuffer, totalRecordingChannels) &&
            fits(tempBuffer, totalRecordingChannels)) {
            // we need to mix the input and audio from remote peers together here
            workBuffer.clear(0, numSamples);

            const bool rampit = (fabsf(wetnow - mLastWet) > 0.00001f);

            for (int channel = 0; channel < totalRecordingChannels; ++channel) {
                if (rampit) {
                    workBuffer.addFromWithRamp(channel, 0, tempBuffer.getReadPointer(channel), numSamples, mLastWet,
                                               wetnow);
                } else {
                    workBuffer.addFrom(channel, 0, tempBuffer, channel, 0, numSamples, wetnow);
                }
            }

            if (hasAnyMet && !metmuted && metrecorded && hasMetMixBuffer) {
                const int dstch = mRecMetChannelGroup.params.monDestStartIndex;
                const int dstcnt = jmin(totalOutputChannels, mRecMetChannelGroup.params.monDestChannels);
                const auto fgain = mRecMetChannelGroup.params.gain * wetnow;
                mRecMetChannelGroup.processMonitor(metMixBuffer, 0, workBuffer, dstch, dstcnt, numSamples, fgain);
            }

            // Include backing track in both MixMinus and Master recording stems (scaled by local gain * wetnow).
            const float backingRecEndGain = backingActive ? (backingLocalGain * wetnow) : 0.0f;
            if (backingActive && (mLastBackingTrackRecGain > 0.0f || backingRecEndGain > 0.0f)) {
                if (totalRecordingChannels >= 2) {
                    for (int ch = 0; ch < 2; ++ch) {
                        if (backingRecEndGain != mLastBackingTrackRecGain) {
                            workBuffer.addFromWithRamp(ch, 0, backingTrackBuffer.getReadPointer(ch), numSamples,
                                                       mLastBackingTrackRecGain, backingRecEndGain);
                        } else {
                            workBuffer.addFrom(ch, 0, backingTrackBuffer, ch, 0, numSamples, backingRecEndGain);
                        }
                    }
                } else if (totalRecordingChannels == 1) {
                    if (backingRecEndGain != mLastBackingTrackRecGain) {
                        workBuffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(0), numSamples,
                                                   0.5f * mLastBackingTrackRecGain, 0.5f * backingRecEndGain);
                        workBuffer.addFromWithRamp(0, 0, backingTrackBuffer.getReadPointer(1), numSamples,
                                                   0.5f * mLastBackingTrackRecGain, 0.5f * backingRecEndGain);
                    } else {
                        workBuffer.addFrom(0, 0, backingTrackBuffer, 0, 0, numSamples, 0.5f * backingRecEndGain);
                        workBuffer.addFrom(0, 0, backingTrackBuffer, 1, 0, numSamples, 0.5f * backingRecEndGain);
                    }
                }
            }

            if (recMixMinus) {
                mRecorderEngine.writeBus(roomrecorder::BusStem::MixMinus, workBuffer.getArrayOfReadPointers(),
                                         totalRecordingChannels, numSamples);
            }

            // mix in local input at unity gain so adjusting headphone self-monitoring (paramDry)
            // never attenuates or overdrives the self track in the Master recording.
            for (int channel = 0; channel < totalRecordingChannels; ++channel) {
                if (channel >= inputBuffer.getNumChannels())
                    continue;
                const auto usechan = channel;

                if (!anysoloed || mMainMonitorSolo.get() || mDry.get() > 0.0f) {
                    workBuffer.addFrom(channel, 0, inputBuffer.getReadPointer(usechan), numSamples);
                }
            }

            if (recMaster) {
                if (sharedReverbReadyForMix && (sharedWetLevel != 0.0f || mLastSharedReverbLevel != 0.0f)) {
                    for (int channel = 0; channel < jmin(2, jmin(mainBusOutputChannels, totalRecordingChannels));
                         ++channel)
                        workBuffer.addFrom(channel, 0, sharedReverbBuffer, channel, 0, numSamples);
                }
                if (aux2HasOutput && aux2BufferOk &&
                    (roomsharedaux::shouldOutputToMonitor(aux2State,
                                                          sharedAux2ToMonitor.load(std::memory_order_acquire)) ||
                     roomsharedaux::shouldOutputToStream(aux2State,
                                                         sharedAux2ToStream.load(std::memory_order_acquire)))) {
                    for (int channel = 0; channel < jmin(2, jmin(mainBusOutputChannels, totalRecordingChannels));
                         ++channel)
                        workBuffer.addFrom(channel, 0, sharedAux2BusBuffer, channel, 0, numSamples);
                }
                mRecorderEngine.writeBus(roomrecorder::BusStem::Master, workBuffer.getArrayOfReadPointers(),
                                         totalRecordingChannels, numSamples);
            }
        }

        // Advance every active stem by exactly numSamples (auto-pads silence for any skipped slot).
        mRecorderEngine.commitBlock(numSamples);
    }
    mLastBackingTrackRecGain = (recordingBlock && backingActive) ? (backingLocalGain * wetnow) : 0.0f;

    if (micTestLoopback) {
        for (int channel = 0; channel < totalOutputChannels; ++channel) {
            if (channel < mainBusOutputChannels && mainBusInputChannels > 0) {
                buffer.copyFrom(channel, 0, monitorBuffer, channel, 0, numSamples);
                buffer.applyGain(channel, 0, numSamples, 0.2f);
            } else {
                buffer.clear(channel, 0, numSamples);
            }
        }
        // micTestLoopback is a pure 0.2x raw-input test: do not mix in the
        // un-gained selfStream audition path here.
    }

    // SonoRoom: P4-1 Independent Cue Mix offset for personal headphone monitor output.
    // Applied strictly to `buffer`, never touching `streamMixBuffer` (OBS/room stream).
    if (!micTestLoopback && cueMixModeEnabled.load(std::memory_order_relaxed) && !isMasterMonitorStreamMixEnabled()) {
        const float cueGain = cueMasterOffsetGain.load(std::memory_order_relaxed);
        if (fabsf(cueGain - 1.0f) > 0.0001f)
            buffer.applyGain(0, numSamples, cueGain);
    }

    // SonoRoom: master bus DSP chain (pre-insert -> configurable soft limiter ->
    // post-insert -> non-finite guard), with selectable StreamMix / LocalOutput target.
    {
        const auto limiterParams = getMasterLimiterParams();
        const auto target = masterTarget;
        const int localInsertChannels = jmin(2, totalOutputChannels);
        const float blockSeconds = static_cast<float>(numSamples) / jmax(1.0f, static_cast<float>(getSampleRate()));
        const float grDecay = 12.0f * blockSeconds;

        const auto processInsert = [&](const auto& insert, auto& targetBuffer, int channels, auto&& effect) {
            if (!insert || channels <= 0)
                return;
            insert->withLocalAudio(targetBuffer, channels, numSamples, [&](auto& audio) {
                effect(audio);
                if (&audio != &targetBuffer) {
                    for (int ch = 0; ch < channels && ch < audio.getNumChannels(); ++ch)
                        targetBuffer.copyFrom(ch, 0, audio, ch, 0, numSamples);
                }
            });
        };

        const auto updateMasterTelemetry = [&](const RoomSafetyGuard::SoftLimiterResult& res,
                                               const juce::AudioBuffer<float>& processedBuffer, int channels) {
            float postInsertPeak = 0.0f;
            for (int ch = 0; ch < channels && ch < processedBuffer.getNumChannels(); ++ch)
                postInsertPeak = jmax(postInsertPeak, processedBuffer.getMagnitude(ch, 0, numSamples));
            const float prePeakDb =
                res.prePeakLinear > 0.0f ? jmax(-100.0f, 20.0f * std::log10(res.prePeakLinear)) : -100.0f;
            masterPrePeakDb.store(prePeakDb, std::memory_order_release);
            const float previousGr = masterGainReductionDb.load(std::memory_order_relaxed);
            const float decayedGr = jmax(0.0f, previousGr - grDecay);
            masterGainReductionDb.store(jmax(res.maxGainReductionDb, decayedGr), std::memory_order_release);
            if (res.prePeakLinear >= 1.0f || res.postPeakLinear >= 1.0f || postInsertPeak >= 1.0f)
                masterClipLatched.store(true, std::memory_order_release);
        };

        const auto accumulateSafety = [&](const RoomSafetyGuard::SoftLimiterResult& res,
                                          std::uint64_t sanitizedNonFinite) {
            const std::uint64_t nonFinite = res.nonFiniteSamples + sanitizedNonFinite;
            if (nonFinite > 0)
                mSafetyNonFiniteCount.fetch_add(nonFinite, std::memory_order_relaxed);
            if (res.softClippedSamples > 0)
                mSafetySoftClipCount.fetch_add(res.softClippedSamples, std::memory_order_relaxed);
        };

        if (streamTransitions.streamMixWokeUp)
            masterStreamSoftLimiter.reset();

        if (target == MasterInsertTarget::StreamMix) {
            bool streamTelemetryUpdated = false;
            if (needStreamMix) {
                processInsert(masterInsert, streamMixBuffer, 2, [](auto&) {});
                const auto streamRes = masterStreamSoftLimiter.processBlock(streamMixBuffer.getArrayOfWritePointers(),
                                                                            2, numSamples, limiterParams);
                processInsert(masterPostInsert, streamMixBuffer, 2, [](auto&) {});
                const auto streamSanitized =
                    RoomSafetyGuard::sanitizeNonFiniteBlock(streamMixBuffer.getArrayOfWritePointers(), 2, numSamples);
                updateMasterTelemetry(streamRes, streamMixBuffer, 2);
                accumulateSafety(streamRes, streamSanitized);
                streamTelemetryUpdated = true;
                streamMixReady.publish(numSamples);
            }
            if (monitorStreamMix && needStreamMix && !micTestLoopback) {
                const int copyChannels = jmin(2, totalOutputChannels);
                for (int ch = 0; ch < copyChannels; ++ch)
                    buffer.copyFrom(ch, 0, streamMixBuffer, ch, 0, numSamples);
                for (int ch = copyChannels; ch < totalOutputChannels; ++ch)
                    buffer.clear(ch, 0, numSamples);
            } else {
                const auto localRes = masterLocalSoftLimiter.processBlock(
                    buffer.getArrayOfWritePointers(), totalOutputChannels, numSamples, limiterParams);
                const auto localSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(buffer.getArrayOfWritePointers(),
                                                                                    totalOutputChannels, numSamples);
                if (!streamTelemetryUpdated)
                    updateMasterTelemetry(localRes, buffer, totalOutputChannels);
                accumulateSafety(localRes, localSanitized);
            }
        } else {
            const bool useStereoScratch = localInsertChannels == 1 && roomaudio::fits(masterWorkBuffer, 2, numSamples);
            const auto processLocalInsert = [&](const auto& insert) {
                if (!insert)
                    return;
                if (useStereoScratch) {
                    masterWorkBuffer.copyFrom(0, 0, buffer, 0, 0, numSamples);
                    masterWorkBuffer.copyFrom(1, 0, buffer, 0, 0, numSamples);
                    processInsert(insert, masterWorkBuffer, 2, [](auto&) {});
                    buffer.copyFrom(0, 0, masterWorkBuffer, 0, 0, numSamples);
                } else {
                    processInsert(insert, buffer, localInsertChannels, [](auto&) {});
                }
            };
            processLocalInsert(masterInsert);
            const auto localRes = masterLocalSoftLimiter.processBlock(buffer.getArrayOfWritePointers(),
                                                                      totalOutputChannels, numSamples, limiterParams);
            processLocalInsert(masterPostInsert);
            const auto localSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(buffer.getArrayOfWritePointers(),
                                                                                totalOutputChannels, numSamples);
            updateMasterTelemetry(localRes, buffer, totalOutputChannels);
            accumulateSafety(localRes, localSanitized);
            if (needStreamMix) {
                const auto streamRes = masterStreamSoftLimiter.processBlock(streamMixBuffer.getArrayOfWritePointers(),
                                                                            2, numSamples, limiterParams);
                const auto streamSanitized =
                    RoomSafetyGuard::sanitizeNonFiniteBlock(streamMixBuffer.getArrayOfWritePointers(), 2, numSamples);
                accumulateSafety(streamRes, streamSanitized);
                streamMixReady.publish(numSamples);
            }
        }
        if (!needStreamMix)
            streamMixReady.reset();
    }
    outputMeterSource.measureBlock(buffer, 0, numSamples);
    {
        const float* const* outputChannels = buffer.getArrayOfReadPointers();
        outputLoudnessMeter.processBlock(outputChannels, jmin(2, totalOutputChannels), numSamples);
    }

    if (numSamples < hostSamples)
        clearOutput(numSamples, hostSamples - numSamples);

    notifySendThread();

    mLastWet = wetnow;
    mLastDry = drynow;
    mLastSharedReverbLevel = sharedWetLevel;
    mLastMetGain = effectiveMetGain;
    mLastInputGain = inGain;
    mLastInMonPan1 = inmonPan1;
    mLastInMonPan2 = inmonPan2;
    mLastInMonMonoPan = inmonMonoPan;
    mAnythingSoloed = anysoloed;
}
