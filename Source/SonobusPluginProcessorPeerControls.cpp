// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"
#include "RoomLiveMode.h"

using namespace SonoAudio;

void SonobusAudioProcessor::setRemotePeerAudioCodecFormat(int index, int formatIndex)
{
    if (!isPositiveAndBelow(formatIndex, mAudioFormats.size()) || index >= mRemotePeers.size())
        return;
    const ScopedReadLock sl(mCoreLock);

    auto remote = mRemotePeers.getUnchecked(index);
    remote->formatIndex = formatIndex;
    if (remote->lowLatencyFormatSaved)
        remote->savedLowLatencyFormatIndex = formatIndex;
    applyPeerSourceFormat(remote);
}

void SonobusAudioProcessor::applyPeerSourceFormat(RemotePeer* remote)
{
    if (remote->oursource) {
        setupSourceFormat(remote, remote->oursource.get());
        remote->oursource->setup(getSampleRate(), currSamplesPerBlock, remote->sendChannels);
        // remote->oursource->setup(getSampleRate(), remote->packetsize    , getTotalNumOutputChannels());

        remote->latencyDirty = true;
    }
}

int SonobusAudioProcessor::getRemotePeerAudioCodecFormat(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()))
        return -1;
    auto remote = mRemotePeers.getUnchecked(index);
    return getSafeCodecFormat(remote->formatIndex < 0 ? mDefaultAudioFormatIndex : remote->formatIndex);
}

bool SonobusAudioProcessor::getRemotePeerReceiveAudioCodecFormat(int index, AudioCodecFormatInfo& retinfo) const
{
    const ScopedReadLock sl(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()))
        return false;
    auto remote = mRemotePeers.getUnchecked(index);
    retinfo = remote->recvFormat;
    return true;
}

bool SonobusAudioProcessor::setRequestRemotePeerSendAudioCodecFormat(int index, int formatIndex)
{
    if (formatIndex >= mAudioFormats.size() || index >= mRemotePeers.size())
        return false;

    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);

    aoo_format_storage fmt;

    if (formatIndex >= 0) {
        const AudioCodecFormatInfo& info = mAudioFormats.getReference(formatIndex);

        if (formatInfoToAooFormat(info, remote->recvChannels, fmt)) {
            remote->oursink->request_source_codec_change(remote->endpoint, remote->remoteSourceId, fmt.header);

            remote->reqRemoteSendFormatIndex = formatIndex;
            return true;
        } else {
            return false;
        }
    } else {
        remote->reqRemoteSendFormatIndex = -1; // no preference
        return true;
    }
}

int SonobusAudioProcessor::getRequestRemotePeerSendAudioCodecFormat(int index) const
{
    if (index >= mRemotePeers.size())
        return -1;

    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);

    return remote->reqRemoteSendFormatIndex;
}

int SonobusAudioProcessor::getRemotePeerOrderPriority(int index) const
{
    if (index >= mRemotePeers.size())
        return -1;
    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    return remote->orderPriority;
}

void SonobusAudioProcessor::setRemotePeerOrderPriority(int index, int priority)
{
    if (index >= mRemotePeers.size())
        return;

    const ScopedReadLock sl(mCoreLock);

    auto remote = mRemotePeers.getUnchecked(index);
    remote->orderPriority = priority;
}

int SonobusAudioProcessor::getRemotePeerSendPacketsize(int index) const
{
    if (index >= mRemotePeers.size())
        return -1;
    const ScopedReadLock sl(mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    return remote->packetsize;
}

void SonobusAudioProcessor::setRemotePeerSendPacketsize(int index, int psize)
{
    if (index >= mRemotePeers.size())
        return;

    const ScopedReadLock sl(mCoreLock);

    DBG("Setting packet size to " << psize);

    auto remote = mRemotePeers.getUnchecked(index);
    remote->packetsize = remote->endpoint->relayId ? jmin(psize, aoo::net::relay::max_payload) : psize;

    if (remote->oursource) {
        // setupSourceFormat(remote, remote->oursource.get());

        // remote->oursource->setup(getSampleRate(), remote->packetsize, getTotalNumInputChannels());

        remote->oursource->set_packetsize(remote->packetsize);
    }
}

void SonobusAudioProcessor::updateSafetyMuting(RemotePeer* peer)
{
    // assumed corelock already held
    // const float droprate =  (peer->dataPacketsDropped) / ((nowtime - peer->resetDroptime)*1e-3);
    const float droprate = peer->fastDropRate.xbar;
    const float safetyunmutethreshrate = 2.0f;
    const float safetyunmutethreshmintime = 0.5f;
    const float safetyunmutethreshtime = 0.75f;
    const float jitterbufthresh = 15.0f;

    double nowtime = Time::getMillisecondCounterHiRes();
    double timesincereset = (nowtime - peer->resetDroptime) * 1e-3;
    double deltadroptime = peer->lastDroptime > 0 ? (nowtime - peer->lastDroptime) * 1e-3 : timesincereset;

    if ((timesincereset > safetyunmutethreshmintime) &&
        ((droprate > 0.0f && droprate < safetyunmutethreshrate) ||
         (droprate == 0.0f && deltadroptime > safetyunmutethreshtime) || (peer->buffertimeMs > jitterbufthresh))) {
        DBG("Droprate: " << droprate << "  deltatime: " << deltadroptime << " buftimems: " << peer->buffertimeMs);
        DBG("Unmuting after reset drop");
        peer->resetSafetyMuted = false;
    }

    peer->fastDropRate.Z *= 0.965;

    float realdroprate = (peer->dataPacketsDropped - peer->lastDropCount) / deltadroptime;
    peer->fastDropRate.push(realdroprate);
}

int SonobusAudioProcessor::getNumberRemotePeers() const
{
    return mRemotePeers.size();
}

void SonobusAudioProcessor::setRemotePeerLevelGain(int index, float levelgain)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->gain = levelgain;
    }
}

float SonobusAudioProcessor::getRemotePeerLevelGain(int index) const
{
    float levelgain = 0.0f;

    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        levelgain = remote->gain;
    }
    return levelgain;
}

void SonobusAudioProcessor::setRemotePeerChannelGain(int index, int changroup, float levelgain)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.gain = levelgain;
    }
}

float SonobusAudioProcessor::getRemotePeerChannelGain(int index, int changroup) const
{
    float levelgain = 0.0f;

    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        levelgain = remote->chanGroups[changroup].params.gain;
    }
    return levelgain;
}

void SonobusAudioProcessor::setRemotePeerPolarityInvert(int index, int changroup, bool invert)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.invertPolarity = invert;
    }
}

bool SonobusAudioProcessor::getRemotePeerPolarityInvert(int index, int changroup)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.invertPolarity;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerChannelMuted(int index, int changroup, bool muted)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.muted = muted;
    }
}

bool SonobusAudioProcessor::getRemotePeerChannelMuted(int index, int changroup) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.muted;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerChannelSoloed(int index, int changroup, bool soloed)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.soloed = soloed;
    }
}

bool SonobusAudioProcessor::getRemotePeerChannelSoloed(int index, int changroup) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index >= 0 && index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        if (changroup < 0) {
            // check all groups for any soloed
            bool anysoloed = false;
            for (int i = 0; i < remote->numChanGroups && i < MAX_CHANGROUPS; ++i) {
                if (remote->chanGroups[i].params.soloed) {
                    anysoloed = true;
                    break;
                }
            }
            return anysoloed;
        } else if (changroup < MAX_CHANGROUPS) {
            return remote->chanGroups[changroup].params.soloed;
        }
    }
    return false;
}

String SonobusAudioProcessor::getRemotePeerChannelGroupName(int index, int changroup) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.name;
    }
    return "";
}

void SonobusAudioProcessor::setRemotePeerChannelGroupName(int index, int changroup, const String& name)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.name = name;
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}

void SonobusAudioProcessor::setRemotePeerChannelGroupCount(int index, int count)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        int newcnt = std::max(0, std::min(count, MAX_CHANGROUPS - 1));
        remote->numChanGroups = newcnt;
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}

void SonobusAudioProcessor::setRemotePeerUserName(int index, const String& name)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        auto* remote = mRemotePeers.getUnchecked(index);
        remote->userName = name;
        updatePeerSharedReverbCache(*remote);
    }
}

String SonobusAudioProcessor::getRemotePeerUserName(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        auto* remote = mRemotePeers.getUnchecked(index);
        return remote->userName;
    }
    return "";
}

bool SonobusAudioProcessor::getRemotePeerRelayed(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size()) && mRemotePeers.getUnchecked(index)->endpoint->relayId != 0;
}

int32_t SonobusAudioProcessor::getRemotePeerTransportMode(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return aoo::net::PEER_TRANSPORT_AUTO;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return aoo::net::PEER_TRANSPORT_AUTO;
    return mAooClient->get_peer_transport_mode(peer->groupName.toRawUTF8(), peer->userName.toRawUTF8());
}

bool SonobusAudioProcessor::setRemotePeerTransportMode(int index, int32_t mode)
{
    const ScopedWriteLock sl(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return false;
    if (mode != aoo::net::PEER_TRANSPORT_AUTO && mode != aoo::net::PEER_TRANSPORT_DIRECT &&
        mode != aoo::net::PEER_TRANSPORT_RELAY)
        return false;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return false;
    const int32_t result =
        mAooClient->set_peer_transport_mode(peer->groupName.toRawUTF8(), peer->userName.toRawUTF8(), mode);
    if (result > 0)
        peer->transportModeFailed = false;
    return result > 0;
}

bool SonobusAudioProcessor::isRemotePeerRelayAvailable(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return false;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return false;
    return mAooClient->is_peer_relay_available(peer->groupName.toRawUTF8(), peer->userName.toRawUTF8()) != 0;
}

bool SonobusAudioProcessor::isRemotePeerTransportModeFailed(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size()) && mRemotePeers.getUnchecked(index)->transportModeFailed;
}

std::weak_ptr<roompeerreceive::Insert> SonobusAudioProcessor::getRemotePeerReceiveInsert(int index,
                                                                                         String& displayName) const
{
    const ScopedReadLock lock(mCoreLock);
    if (isPositiveAndBelow(index, mRemotePeers.size())) {
        displayName = getRemotePeerDisplayName(index);
        return mRemotePeers.getUnchecked(index)->receiveInsert;
    }
    displayName.clear();
    return {};
}

String SonobusAudioProcessor::getRemotePeerDisplayName(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (isPositiveAndBelow(index, mRemotePeers.size())) {
        auto* peer = mRemotePeers.getUnchecked(index);
        if (peer->userName.isNotEmpty())
            return peer->userName;
        const ScopedLock lock(peer->advertisedNicknameLock);
        if (peer->advertisedNickname.isNotEmpty())
            return peer->advertisedNickname;
        return String::fromUTF8(roomlivemode::formatPeerAddressForDisplay(
                                    isLiveModeEnabled(), peer->endpoint->ipaddr.toStdString(),
                                    peer->endpoint->port)
                                    .c_str());
    }
    return {};
}

bool SonobusAudioProcessor::isRemotePeerAwaitingRoomRoster(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size()) && mRemotePeers.getUnchecked(index)->awaitingRoomRoster;
}

bool SonobusAudioProcessor::isRemotePeerRetrying(int index) const
{
    const ScopedReadLock lock(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()))
        return false;
    const auto* peer = mRemotePeers.getUnchecked(index);
    const auto lastAck = peer->lastPingAckMs.load();
    return peer->groupName.isNotEmpty() && lastAck > 0 && Time::getMillisecondCounterHiRes() - lastAck > 10000.0;
}

bool SonobusAudioProcessor::isRemotePeerUserInGroup(const String& name) const
{
    const ScopedReadLock sl(mCoreLock);
    for (int index = 0; index < mRemotePeers.size(); ++index) {
        auto* remote = mRemotePeers.getUnchecked(index);
        if (remote->userName == name)
            return true;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerChannelPan(int index, int changroup, int chan, float pan,
                                                    bool preserveStereoWidth)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        if (changroup < MAX_CHANGROUPS) {
            if (remote->chanGroups[changroup].params.numChannels == 2 && chan < 2) {
                remote->chanGroups[changroup].params.panStereo[chan] = pan;
                if (!preserveStereoWidth) {
                    const auto& stereo = remote->chanGroups[changroup].params.panStereo;
                    remote->chanGroups[changroup].params.panStereoHalfWidth = (stereo[1] - stereo[0]) * 0.5f;
                }
            } else if (chan < MAX_CHANNELS) {
                remote->chanGroups[changroup].params.pan[chan] = pan;
            }
            remote->modifiedChanGroups = true;
            remote->modifiedMultiChanGroups = true;
        }
    }
}

float SonobusAudioProcessor::getRemotePeerChannelPan(int index, int changroup, int chan) const
{
    float pan = 0.0f;

    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        if (chan >= 0 && chan < MAX_CHANNELS) {
            if (remote->chanGroups[changroup].params.numChannels == 2 && chan < 2) {
                pan = remote->chanGroups[changroup].params.panStereo[chan];
            } else {
                pan = remote->chanGroups[changroup].params.pan[chan];
            }
        }
    }
    return pan;
}

void SonobusAudioProcessor::setRemotePeerChannelGroupStartAndCount(int index, int changroup, int start, int count)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.chanStartIndex = start;
        remote->chanGroups[changroup].params.numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}

bool SonobusAudioProcessor::getRemotePeerChannelGroupStartAndCount(int index, int changroup, int& retstart,
                                                                   int& retcount)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        retstart = remote->chanGroups[changroup].params.chanStartIndex;
        retcount = remote->chanGroups[changroup].params.numChannels;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int start, int count)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.panDestStartIndex = start;
        remote->chanGroups[changroup].params.panDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}

bool SonobusAudioProcessor::getRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int& retstart,
                                                                       int& retcount)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        retstart = remote->chanGroups[changroup].params.panDestStartIndex;
        retcount = remote->chanGroups[changroup].params.panDestChannels;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerChannelGroupSendMainMix(int index, int changroup, bool mainmix)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.sendMainMix = mainmix;
    }
}

bool SonobusAudioProcessor::getRemotePeerChannelGroupSendMainMix(int index, int changroup)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        return remote->chanGroups[changroup].params.sendMainMix;
    }
    return 0;
}

bool SonobusAudioProcessor::insertRemotePeerChannelGroup(int index, int atgroup, int chstart, int chcount)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        // push any existing ones down

        for (auto i = MAX_CHANGROUPS - 1; i > atgroup; --i) {
            remote->chanGroups[i].copyParametersFrom(remote->chanGroups[i - 1]);
            // mInputChannelGroups[i].chanStartIndex += chcount;
            // mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        remote->chanGroups[atgroup].params.chanStartIndex = chstart;
        remote->chanGroups[atgroup].params.numChannels = std::max(1, std::min(chcount, MAX_CHANNELS));
        remote->chanGroups[atgroup].params.panDestStartIndex = 0;
        remote->chanGroups[atgroup].params.panDestChannels = std::max(1, std::min(2, getTotalNumOutputChannels()));

        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
        // todo some defaults
    }

    return false;
}

bool SonobusAudioProcessor::removeRemotePeerChannelGroup(int index, int atgroup)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        // move any existing ones after up

        for (auto i = atgroup + 1; i < MAX_CHANGROUPS; ++i) {
            remote->chanGroups[i - 1].copyParametersFrom(remote->chanGroups[i]);
            // mInputChannelGroups[i].chanStartIndex += chcount;
            // mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }

    return false;
}

bool SonobusAudioProcessor::copyRemotePeerChannelGroup(int index, int fromgroup, int togroup)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && fromgroup < MAX_CHANGROUPS && togroup < MAX_CHANGROUPS) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        remote->chanGroups[togroup].copyParametersFrom(remote->chanGroups[fromgroup]);
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
    return false;
}

int SonobusAudioProcessor::getRemotePeerRecvChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->recvChannels;
    }
    return ret;
}

int SonobusAudioProcessor::getRemotePeerChannelGroupCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->numChanGroups;
    }
    return ret;
}

bool SonobusAudioProcessor::getRemotePeerViewExpanded(int index) const
{
    bool ret = false;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->viewExpanded;
    }
    return ret;
}

void SonobusAudioProcessor::setRemotePeerViewExpanded(int index, bool expanded)
{
    const ScopedReadLock sl(mCoreLock);
    // could be -1 as index meaning all remote peers
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer* remote = mRemotePeers.getUnchecked(i);
            remote->viewExpanded = expanded;
        }
    }
}

bool SonobusAudioProcessor::getLayoutFormatChangedForRemotePeer(int index) const
{
    bool ret = false;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->modifiedChanGroups;
    }
    return ret;
}

void SonobusAudioProcessor::restoreLayoutFormatForRemotePeer(int index)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        restoreLayoutFormatForPeer(remote, true);
    }
}

int SonobusAudioProcessor::getRemotePeerNominalSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->nominalSendChannels;
    }
    return ret;
}

void SonobusAudioProcessor::setRemotePeerNominalSendChannelCount(int index, int numchans)
{
    const ScopedReadLock sl(mCoreLock);
    // could be -1 as index meaning all remote peers
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer* remote = mRemotePeers.getUnchecked(i);
            remote->nominalSendChannels = numchans;
            updateRemotePeerSendChannels(i, remote);
        }
    }
}

int SonobusAudioProcessor::getRemotePeerActualSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->sendChannels;
    }
    return ret;
}

int SonobusAudioProcessor::getRemotePeerOverrideSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        ret = remote->sendChannelsOverride;
    }
    return ret;
}

void SonobusAudioProcessor::setRemotePeerOverrideSendChannelCount(int index, int numchans)
{
    const ScopedReadLock sl(mCoreLock);
    // could be -1 as index meaning all remote peers
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer* remote = mRemotePeers.getUnchecked(i);
            remote->sendChannelsOverride = numchans;

            updateRemotePeerSendChannels(i, remote);
        }
    }
}

void SonobusAudioProcessor::updateRemotePeerSendChannels(int index, RemotePeer* remote)
{
    // this is called while the corereadlock is already held
    int newchancnt = remote->sendChannels;

    if (remote->sendChannelsOverride < 0) {
        int totinchans = 0;
        for (int cgi = 0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS; ++cgi) {
            totinchans += mInputChannelGroups[cgi].params.numChannels;
        }
        // met
        if (mSendMet.get()) {
            totinchans += 1;
        }

        newchancnt = isAnythingRoutedToPeer(index)      ? getMainBusNumOutputChannels()
                     : remote->nominalSendChannels <= 0 ? totinchans
                                                        : remote->nominalSendChannels + (mSendMet.get() ? 1 : 0);
    } else {
        newchancnt = jmin(getMainBusNumOutputChannels(), remote->sendChannelsOverride);
    }

    if (remote->sendChannels != newchancnt) {
        remote->sendChannels = newchancnt;
        DBG("Peer " << index << "  has new sendChannel count: " << remote->sendChannels);
        if (remote->oursource) {
            setupSourceFormat(remote, remote->oursource.get());
            // setupSourceUserFormat(remote, remote->oursource.get());

            remote->oursource->setup(getSampleRate(), currSamplesPerBlock, remote->sendChannels);

            updateRemotePeerUserFormat(index);
        }
    }
}

float SonobusAudioProcessor::getMinimumRemotePeerBufferTime() const
{
    const auto rate = getSampleRate();
    return rate > 0.0 ? static_cast<float>(std::ceil(jmax(5.0, 2000.0 * currSamplesPerBlock / rate))) : 5.0f;
}

void SonobusAudioProcessor::setRemotePeerBufferTime(int index, float bufferMs)
{
    const ScopedReadLock sl(mCoreLock);
    if (index >= 0 && index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->buffertimeMs = jmax(getMinimumRemotePeerBufferTime(), bufferMs);
        const double rate = getSampleRate();
        const double blockMs = rate > 0.0 ? 1e3 * currSamplesPerBlock / rate : 0.0;
        remote->totalEstLatency = remote->smoothPingTime.xbar + 2 * remote->buffertimeMs + blockMs;
        int32_t buffer = remote->buffertimeMs;
        remote->oursink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
        remote->fillRatioSlow.reset();
        remote->fillRatio.reset();
        remote->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
        remote->latencyDirty = true;
        remote->autoNetbufInitCompleted = false;
        remote->lastDroptime = Time::getMillisecondCounterHiRes();
        remote->lastDropRateSampleTime = remote->lastDroptime;
        remote->resetSafetyMuted = false;
        remote->latencyMatched = false;
        remote->updatePlayoutDrain();

        // if (remote->autosizeBufferMode == AutoNetBufferModeOff) {
        //  clear drop count
        remote->dataPacketsResent = 0;
        remote->dataPacketsDropped = 0;
        remote->resetDroptime = remote->lastDroptime;
        remote->fastDropRate.resetInitVal(0.0f);
        remote->lastDropCount = 0;
        //}

        if (remote->hasRealLatency) {
            remote->totalEstLatency = remote->totalLatency + (remote->buffertimeMs - remote->bufferTimeAtRealLatency);
        }

        sendRemotePeerInfoUpdate(index);
    }
}

float SonobusAudioProcessor::getRemotePeerBufferTime(int index) const
{
    float buftimeMs = 30.0f;

    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        buftimeMs = remote->buffertimeMs;
        // reflect actual truth
        const double rate = getSampleRate();
        const double blockMs = rate > 0.0 ? 1000.0 * currSamplesPerBlock / rate : 0.0;
        buftimeMs = static_cast<float>(jmax(static_cast<double>(buftimeMs), blockMs));
    }
    return buftimeMs;
}

void SonobusAudioProcessor::setRemotePeerAutoresizeBufferMode(int index, SonobusAudioProcessor::AutoNetBufferMode flag)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->autosizeBufferMode = flag;
        remote->updatePlayoutDrain();

        if (flag == AutoNetBufferModeAutoFull) {
            remote->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
        } else if (flag == AutoNetBufferModeInitAuto) {
            setRemotePeerBufferTime(index, getMinimumRemotePeerBufferTime());
        }

        // clear drop count
        remote->dataPacketsResent = 0;
        remote->dataPacketsDropped = 0;
        remote->lastDropCount = 0;
        remote->resetDroptime = Time::getMillisecondCounterHiRes();
        remote->lastDropRateSampleTime = remote->resetDroptime;
        remote->fastDropRate.resetInitVal(0.0f);

        // remote->lastDroptime = 0;
    }
}

SonobusAudioProcessor::AutoNetBufferMode
SonobusAudioProcessor::getRemotePeerAutoresizeBufferMode(int index, bool& initCompleted) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        initCompleted = remote->autoNetbufInitCompleted;
        return remote->autosizeBufferMode;
    }
    return AutoNetBufferModeOff;
}

// acceptable limit for drop rate in dropinstance/second, above which it will adjust the jitter buffer in Auto modes
void SonobusAudioProcessor::setAutoresizeBufferDropRateThreshold(float thresh)
{
    mAutoresizeDropRateThresh = thresh;
}

bool SonobusAudioProcessor::getRemotePeerReceiveBufferFillRatio(int index, float& retratio, float& retstddev) const
{
    retratio = 0.0f;
    retstddev = 0.0f;
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        retratio = remote->fillRatio.xbar;
        retstddev = remote->fillRatioSlow.s2xx;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerRecvActive(int index, bool active)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        // remote->recvActive = active;

        if (active) {
            remote->recvAllow = true;
            remote->recvAllowCache = true;
        }

        // TODO
#if 1
        if (active) {
            DBG("inviting peer " << remote->ourId << " source " << remote->remoteSourceId);
            remote->oursink->invite_source(remote->endpoint, remote->remoteSourceId, endpoint_send);
        } else {
            DBG("uninviting peer " << remote->ourId << " source " << remote->remoteSourceId);
            remote->oursink->uninvite_source(remote->endpoint, remote->remoteSourceId, endpoint_send);
        }
#endif
    }
}

bool SonobusAudioProcessor::getRemotePeerRecvActive(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->recvActive;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerSendAllow(int index, bool allow)
{
    const ScopedWriteLock sl(mCoreLock);
    if (index < mRemotePeers.size() && index >= 0) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->sendAllowCache = allow;
        markSharedReverbDestinationsDirty();
        remote->sendAllow = allow && !mMainSendMute.get();
        if (!remote->sendAllow) {
            remote->sendActive = false;
            remote->oursource->stop();
        }
    }
}

bool SonobusAudioProcessor::getRemotePeerSendAllow(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->sendAllow;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerRecvAllow(int index, bool allow, bool cached)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size() && index >= 0) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        if (cached) {
            remote->recvAllowCache = allow;
        } else {
            remote->recvAllow = allow;

            if (!allow) {
                setRemotePeerRecvActive(index, allow);
            }
        }
    }
}

bool SonobusAudioProcessor::getRemotePeerRecvAllow(int index, bool cached) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return cached ? remote->recvAllowCache : remote->recvAllow;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerSoloed(int index, bool soloed)
{
    const ScopedWriteLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        remote->soloed = soloed;
    }

    mAnythingSoloed = hasActiveSolo();
}

bool SonobusAudioProcessor::hasActiveSolo() const
{
    const ScopedReadLock sl(mCoreLock);
    return mMainMonitorSolo.get() || std::any_of(mRemotePeers.begin(), mRemotePeers.end(), [](const RemotePeer* peer) {
               return peer->soloed && (peer->recvActive || !peer->awaitingRoomRoster);
           });
}

bool SonobusAudioProcessor::getRemotePeerSoloed(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->soloed;
    }
    return false;
}

int64_t SonobusAudioProcessor::getRemotePeerPacketsReceived(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsReceived;
    }
    return 0;
}

int64_t SonobusAudioProcessor::getRemotePeerPacketsSent(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsSent;
    }
    return 0;
}

int64_t SonobusAudioProcessor::getRemotePeerBytesSent(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->endpoint->sentBytes.load(std::memory_order_relaxed);
    }
    return 0;
}

int64_t SonobusAudioProcessor::getRemotePeerBytesReceived(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->endpoint->recvBytes.load(std::memory_order_relaxed);
    }
    return 0;
}

int64_t SonobusAudioProcessor::getRemotePeerPacketsDropped(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsDropped;
    }
    return 0;
}

int64_t SonobusAudioProcessor::getRemotePeerPacketsResent(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsResent;
    }
    return 0;
}

bool SonobusAudioProcessor::getRemotePeerSafetyMuted(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->resetSafetyMuted;
    }
    return false;
}

bool SonobusAudioProcessor::getRemotePeerBlockedUs(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->blockedUs;
    }
    return false;
}

void SonobusAudioProcessor::resetRemotePeerPacketStats(int index)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->dataPacketsResent = 0;
        remote->dataPacketsDropped = 0;
        remote->resetDroptime = Time::getMillisecondCounterHiRes();
        remote->fastDropRate.resetInitVal(0.0f);
    }
}

float SonobusAudioProcessor::estimateIncomingLatencyMs(const RemotePeer& peer, float bufferTimeMs) const
{
    const double rate = getSampleRate();
    const auto blockMs = rate > 0.0 ? static_cast<float>(1e3 * currSamplesPerBlock / rate) : 0.0f;
    const auto baseMs = peer.smoothPingTime.xbar * 0.5f + jmax(bufferTimeMs, blockMs);
    if (!peer.hasRemoteInfo)
        return baseMs + 2 * blockMs;

    const auto codecMs = peer.recvFormat.codec == CodecOpus ? 2.5f : 0.0f;
    return baseMs + blockMs + deviceOutputLatencyMs.get() + codecMs + peer.remoteInLatMs;
}

bool SonobusAudioProcessor::getRemotePeerLatencyInfo(int index, LatencyInfo& retinfo) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);

        retinfo.pingMs = remote->smoothPingTime.xbar;

        if (remote->hasRemoteInfo) {
            const double rate = getSampleRate();
            const double absizeMs = rate > 0.0 ? 1e3 * currSamplesPerBlock / rate : 0.0;
            float buftimeMs = static_cast<float>(jmax(static_cast<double>(remote->buffertimeMs), absizeMs));
            auto halfping = retinfo.pingMs * 0.5f;
            const int sendformatIndex =
                getSafeCodecFormat(remote->formatIndex < 0 ? mDefaultAudioFormatIndex : remote->formatIndex);
            const AudioCodecFormatInfo& sendformatinfo = mAudioFormats.getReference(sendformatIndex);
            auto sendcodecLat = sendformatinfo.codec == CodecOpus ? 2.5f : 0.0f; // Opus adds codec latency

            // new style
            retinfo.incomingMs = estimateIncomingLatencyMs(*remote, remote->buffertimeMs);
            retinfo.outgoingMs = absizeMs + deviceInputLatencyMs.get() + sendcodecLat + remote->remoteOutLatMs +
                                 halfping + remote->remoteJitterBufMs;
            retinfo.jitterMs = 2 * remote->fillRatioSlow.s2xx * buftimeMs; // can't find a good estimate for this yet

            retinfo.isreal = true;
            retinfo.estimated = true;
            retinfo.legacy = false;
            retinfo.totalRoundtripMs = retinfo.incomingMs + retinfo.outgoingMs;
        } else {
            // OLD LEGACY TEST MODE
            if (remote->hasRealLatency) {
                retinfo.estimated = remote->latencyDirty;
                retinfo.isreal = true;
                if (remote->latencyDirty) {
                    // is a good estimate
                    retinfo.totalRoundtripMs = remote->totalEstLatency;
                } else {
                    retinfo.totalRoundtripMs = remote->totalLatency;
                }

            } else {
                retinfo.isreal = false;
                retinfo.estimated = true;
                retinfo.totalRoundtripMs = remote->totalEstLatency;
            }

            // given a roundtrip, a ping time, and our known internal buffering latency
            // we can get decent estimates for the each-direction latencies
            // outgoing = internal_input_latency + 0.5*pingtime + ??? remote buffering + ??? remote_output_latency
            // incoming = internal_output_latency + 0.5*pingtime + receivejitterbuffer + ??? remote_input_latency
            // roundtrip = incoming + outgoing
            // reflect actual truth
            const double rate = getSampleRate();
            const double blockMs = rate > 0.0 ? 1000.0 * currSamplesPerBlock / rate : 0.0;
            float buftimeMs = static_cast<float>(jmax(static_cast<double>(remote->buffertimeMs), blockMs));

            retinfo.incomingMs = estimateIncomingLatencyMs(*remote, remote->buffertimeMs);
            retinfo.outgoingMs = /* unknwon_remote_output_latency + */ retinfo.totalRoundtripMs - retinfo.incomingMs;
            retinfo.jitterMs = 2 * remote->fillRatioSlow.s2xx * buftimeMs; // can't find a good estimate for this yet
            retinfo.legacy = true;
        }

        return true;
    }
    return false;
}

bool SonobusAudioProcessor::isAnyRemotePeerRecording() const
{
    const ScopedReadLock sl(mCoreLock);
    for (int index = 0; index < mRemotePeers.size(); ++index) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        if (remote->remoteIsRecording)
            return true;
    }
    return false;
}

bool SonobusAudioProcessor::isRemotePeerRecording(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index > 0 && index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->remoteIsRecording;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerSendActive(int index, bool active)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        if (active) {
            remote->sendAllowCache = true;
            markSharedReverbDestinationsDirty();
            remote->sendAllow = !mMainSendMute.get();
        }
        remote->sendActive = active && remote->sendAllow;
        if (remote->sendActive) {
            remote->oursource->start();
        } else {
            remote->oursource->stop();
        }
    }
}

bool SonobusAudioProcessor::getRemotePeerSendActive(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->sendActive;
    }
    return false;
}

void SonobusAudioProcessor::setRemotePeerConnected(int index, bool active)
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        remote->connected = active;
    }
}

bool SonobusAudioProcessor::getRemotePeerConnected(int index) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        return remote->connected;
    }
    return false;
}

bool SonobusAudioProcessor::getRemotePeerAddressInfo(int index, String& rethost, int& retport) const
{
    const ScopedReadLock sl(mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer* remote = mRemotePeers.getUnchecked(index);
        rethost = remote->endpoint->ipaddr;
        retport = remote->endpoint->port;
        return true;
    }
    return false;
}
