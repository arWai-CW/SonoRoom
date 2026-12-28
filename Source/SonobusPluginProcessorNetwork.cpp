// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell


#include "SonobusPluginProcessorInternal.h"


void SonobusAudioProcessor::initializeAoo(int udpPort)
{
    int udpport = udpPort; // defaults to letting system choose it  // DEFAULT_UDP_PORT;
    
    // we have both an AOO source and sink
        
    aoo_initialize();
    

    const ScopedWriteLock sl (mCoreLock);        

    sharedReverbDestinations.clear();
    sharedReverbSourceRunning = false;

    //mAooSink.reset(aoo::isink::create(1));

    mAooDummySource.reset(aoo::isource::create(0));
    sharedReverbSource.reset(aoo::isource::create(sharedWetSourceId));
    sharedReverbSource->set_packetsize(600);
    sharedReverbSource->set_respect_codec_change_requests(false);
    if (getSampleRate() > 0 && currSamplesPerBlock > 0)
        setupSharedReverbSource(getSampleRate(), currSamplesPerBlock);


    
    //mAooSink->set_buffersize(mBufferTime.get()); // ms
    //mAooSource->set_buffersize(mBufferTime.get()); // ms
    
    //mAooSink->set_packetsize(1024);
    //mAooSource->set_packetsize(1024);
    

    
    mUdpSocket = std::make_unique<DatagramSocket>();
    mUdpSocket->setSendBufferSize(1048576);
    mUdpSocket->setReceiveBufferSize(1048576);

    /*
    int tos_local = 0x38; // QOS realtime DSCP
    int opterr = setsockopt(mUdpSocket->getRawSocketHandle(), IPPROTO_IP, IP_TOS,  &tos_local, sizeof(tos_local));
    if (opterr != 0) {
        DBG("Error setting QOS on socket: " << opterr);
    }
     */

    if (udpport > 0) {
        int attempts = 100;
        while (attempts > 0) {
            if (mUdpSocket->bindToPort(udpport)) {
                udpport = mUdpSocket->getBoundPort();
                DBG("Bound udp port to " << udpport);
                break;
            }
            ++udpport;
            --attempts;
        }

        if (attempts <= 0) {
            DBG("COULD NOT BIND TO PORT!");
            udpport = 0;
        }
    }
    else {
        // system assigned
        if (!mUdpSocket->bindToPort(0)) {
            DBG("Error binding to any udp port!");
        }
        else {
            udpport = mUdpSocket->getBoundPort();
            DBG("Bound system chosen udp port to " << udpport);
        }
    }
    
    
    mUdpLocalPort = udpport;
    // SonoRoom: mark real-time audio UDP socket with DSCP EF (46) for WMM/router low-latency queuing
    sonoroom::applyLowLatencyDscp(mUdpSocket->getRawSocketHandle());

    //mLocalIPAddress = IPAddress::getLocalAddress();

#if JUCE_IOS    
    auto addresses = IPAddress::getAllInterfaceAddresses (false);
    for (auto& a : addresses) {
        // look for local wifi interface address first
        if (a.first != IPAddress::local(false) && ( a.second == "en0" || a.second == "en1")) {
            mLocalIPAddress = a.first;
            break;
        }        
    }
    if (mLocalIPAddress.isNull()) {
        // now accept anything
        for (auto& a : addresses) {
            // look for local wifi interface address first
            if (a.first != IPAddress::local(false)) {
                mLocalIPAddress = a.first;
                break;
            }
        }        
    }
#else
    auto addresses = IPAddress::getAllAddresses (false);
    for (auto& a : addresses) {
        if (a != IPAddress::local(false)) {
            mLocalIPAddress = a;
            break;
        }
    }
#endif
    
    mServerEndpoint = std::make_unique<EndpointState>();
    mServerEndpoint->owner = mUdpSocket.get();
    
    if (mUdpLocalPort > 0) {
        mAooClient.reset(aoo::net::iclient::create(mServerEndpoint.get(), client_send, mUdpLocalPort));
    }

    
    mSendThread = std::make_unique<SendThread>(*this);
    mRecvThread = std::make_unique<RecvThread>(*this);
    mEventThread = std::make_unique<EventThread>(*this);

    if (mAooClient) {
        mClientThread = std::make_unique<ClientThread>(*this);
    }
    
    uint32_t estWorkDurationMs = 10; // just a guess
    int rtprio = 1; // all that is necessary

#if JUCE_WINDOWS
    // do not use startRealtimeThread() call because it triggers the whole process to be realtime, which we don't want
    mSendThread->startThread(Thread::Priority::highest);
    mRecvThread->startThread(Thread::Priority::highest);
#else
    if (!mSendThread->startRealtimeThread( juce::Thread::RealtimeOptions{}.withPriority(rtprio).withMaximumProcessingTimeMs(estWorkDurationMs)))
    {
        DBG("Send thread failed to start realtime: trying regular");
        mSendThread->startThread(Thread::Priority::highest);
    }

    if (!mRecvThread->startRealtimeThread(juce::Thread::RealtimeOptions{}.withPriority(rtprio).withMaximumProcessingTimeMs(estWorkDurationMs)))
    {
        DBG("Recv thread failed to start realtime: trying regular");
        mRecvThread->startThread(Thread::Priority::highest);
    }
#endif

    mEventThread->startThread(Thread::Priority::normal);

    if (mAooClient) {
        mClientThread->startThread();
    }
    
}


void SonobusAudioProcessor::resetAooClientEngine(bool preserveMetronome)
{
    mReconnectTimer.stopTimer();
    mRecoveringFromServerLoss = false;
    mPendingReconnect = false;
    mCancellingReconnect = false;

    if (mRecvThread) {
        DBG("waiting on recv thread to die");
        mRecvThread->stopThread(400);
    }
    if (mSendThread) {
        DBG("waiting on send thread to die");
        mSendThread->stopThread(400);
    }
    if (mEventThread) {
        DBG("waiting on event thread to die");
        mEventThread->stopThread(400);
    }

    if (mAooClient) {
        mAooClient->disconnect();
        mAooClient->quit();
        if (mClientThread) {
            mClientThread->stopThread(400);
        }
    }

    if (!preserveMetronome && mMetEnabled.get()) {
        mMetEnabled = false;
        if (auto* param = mState.getParameter(paramMetEnabled))
            param->setValueNotifyingHost(0.0f);
    }

    {
        const ScopedWriteLock sl (mCoreLock);

        mAooClient.reset();
        mUdpSocket.reset();
        mServerEndpoint.reset();
        mAooDummySource.reset();
        mRemotePeers.clear();
        mEndpoints.clear();
        for (int i = 0; i < MAX_PEERS; ++i)
            for (int j = 0; j < MAX_PEERS; ++j)
                mRemoteSendMatrix[i][j] = false;

        sharedReverbDestinations.clear();
        sharedReverbSourceRunning = false;
        sharedReverbRoom.clear();
        sharedReverbHost.clear();
        sharedReverbAvailable.store(false, std::memory_order_release);
        sharedReverbHosting.store(false, std::memory_order_release);

        mAnythingSoloed = mMainMonitorSolo.get();
    }

    {
        const ScopedLock sl (mClientLock);
        mIsConnectedToServer = false;
        mSessionConnectionStamp = 0.0;
        mCurrentJoinedGroup.clear();
    }

    {
        const ScopedLock sl (mPublicGroupsLock);
        mPublicGroupInfos.clear();
        mWatchPublicGroups = false;
        mPublicGroupSnapshotReady = false;
    }

    notifySendThread();
}


void SonobusAudioProcessor::cleanupAoo()
{
    disconnectFromServer();
    resetAooClientEngine(false);
    stopAooServer();    
}


void SonobusAudioProcessor::startAooServer()
{
    if (mAooServer)
        return;
    
    {
        const ScopedWriteLock sl (mCoreLock);
        int32_t err;
        mAooServer.reset(aoo::net::iserver::create(10999, &err));
        
        if (err != 0) {
            DBG("Error creating Aoo Server: " << err);
        }
    }
    
    if (mAooServer) {
        mServerThread = std::make_unique<ServerThread>(*this);    
        mServerThread->startThread();
    }
}


    
void SonobusAudioProcessor::stopAooServer()
{
    if (mAooServer) {
        DBG("waiting on recv thread to die");
        mAooServer->quit();
        mServerThread->stopThread(400);    

        const ScopedWriteLock sl (mCoreLock);
        mAooServer.reset();
    }
}


bool SonobusAudioProcessor::setCurrentUsername(const String & name)
{
    if (mIsConnectedToServer) return false;

    const ScopedLock lock (mCurrentUsernameLock);
    mCurrentUsername = name;
    return true;
}


bool SonobusAudioProcessor::connectToServer(const String & host, int port, const String & username, const String & passwd)
{
    if (!mAooClient || username.trim().isEmpty() || username.length() > AooServerConnectionInfo::maxNicknameLength)
        return false;
    if (!mCancellingReconnect && sendServerConnect(host, port, username, passwd))
        return true;

    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, false,
                         TRANS("A previous connection is still closing. Try again shortly."), false);
    return false;
}


bool SonobusAudioProcessor::sendServerConnect(const String & host, int port, const String & username, const String & passwd)
{
    const auto result = mAooClient->connect(host.toRawUTF8(), port, username.toRawUTF8(), passwd.toRawUTF8());
    if (result <= 0)
        return false;

    mMicTestLoopback = false;
    {
        const ScopedWriteLock sl (mCoreLock);
        if (!mRecoveringFromServerLoss.get() || mServerEndpoint->ipaddr != host || mServerEndpoint->port != port)
            removeAllRemotePeers();

        mServerEndpoint->ipaddr = host;
        mServerEndpoint->port = port;
        mServerEndpoint->peer.reset();
    }

    {
        const ScopedLock lock (mCurrentUsernameLock);
        mCurrentUsername = username;
    }

    {
        const ScopedLock lock(mClientLock);
        mActiveConnectionInfo.serverHost = host;
        mActiveConnectionInfo.serverPort = port;
        mActiveConnectionInfo.userName = username;
        mActiveConnectionInfo.userPassword = passwd;
    }

    return true;
}


bool SonobusAudioProcessor::isConnectedToServer() const
{
    if (!mAooClient) return false;

    return mIsConnectedToServer;    
}


bool SonobusAudioProcessor::disconnectFromServer()
{
    cancelInPlaceRoomRebuild();

    if (!mAooClient) return false;
 
    mRecoveringFromServerLoss = false;
    mReconnectTimer.stopTimer();
    if (mPendingReconnect)
        mCancellingReconnect = true;
    mPendingReconnect = false;
    if (mAooClient->disconnect() <= 0)
        mCancellingReconnect = false;
    
    // disconnect from everything else!
    removeAllRemotePeers();

    // SonoRoom: leaving the room returns to LowLatency without broadcasting.
    setSessionMode(RoomSessionMode::Mode::LowLatency, false);
    setRoomTitle({}, false);

    if (mMetEnabled.get()) {
        mMetEnabled = false;
        if (auto* param = mState.getParameter(paramMetEnabled))
            param->setValueNotifyingHost(0.0f);
    }

    {
        const ScopedLock sl (mClientLock);

        mIsConnectedToServer = false;
        mSessionConnectionStamp = 0.0;

        mCurrentJoinedGroup.clear();
    }

    {
        const ScopedLock sl (mPublicGroupsLock);

        mPublicGroupInfos.clear();
        mWatchPublicGroups = false;
        mPublicGroupSnapshotReady = false;
    }


    return true;
}


bool SonobusAudioProcessor::getActiveRoomConnectionInfo(AooServerConnectionInfo& out) const
{
    const ScopedLock lock(mClientLock);

    const auto isValidRoomInfo = [](const AooServerConnectionInfo& info) {
        return info.serverHost.isNotEmpty() && info.serverPort > 0
            && info.userName.isNotEmpty() && info.groupName.isNotEmpty();
    };

    if (isValidRoomInfo(mJoinedConnectionInfo)) {
        out = mJoinedConnectionInfo;
        return true;
    }
    if (isValidRoomInfo(mActiveConnectionInfo)) {
        out = mActiveConnectionInfo;
        return true;
    }
    return false;
}


bool SonobusAudioProcessor::beginInPlaceRoomRebuild(const AooServerConnectionInfo& info)
{
    if (info.serverHost.isEmpty() || info.serverPort <= 0
        || info.userName.trim().isEmpty() || info.groupName.isEmpty()) {
        return false;
    }

    const bool wasHostingSharedReverb = isSharedReverbHosting();
    mInPlaceRoomRebuildActive.store(true, std::memory_order_release);

    RoomReconnectState::RoomRebuildPreserver<std::shared_ptr<roompeerreceive::Insert>>::SnapshotMap discarded;
    {
        const ScopedWriteLock sl(mCoreLock);

        discarded = mPreservedPeerRebuildStates.extractAll();
        mPreservedPeerRebuildStates.begin(info.groupName.toStdString());

        for (auto* peer : mRemotePeers) {
            if (!peer)
                continue;

            commitCacheForPeer(peer);

            if (peer->userName.isNotEmpty() && peer->groupName == info.groupName) {
                RoomReconnectState::PeerRebuildSnapshot<std::shared_ptr<roompeerreceive::Insert>> snapshot;
                snapshot.receiveInsert = peer->receiveInsert;
                snapshot.recvAllow = peer->recvAllow;
                snapshot.soloed = peer->soloed;
                snapshot.sharedReverbTapMode = peer->sharedReverbTapMode.load(std::memory_order_relaxed);
                snapshot.autosizeBufferMode = static_cast<int>(peer->autosizeBufferMode);
                snapshot.fixedBufferTimeMs = peer->buffertimeMs;
                mPreservedPeerRebuildStates.save(peer->userName.toStdString(), std::move(snapshot));
            }

            if (peer->oursink) {
                peer->oursink->uninvite_all();
                peer->oursink->send();
                peer->oursink->detach_all();
            }
            if (peer->oursource) {
                peer->oursource->stop();
                peer->oursource->send();
                peer->oursource->remove_all();
            }
        }
    }

    {
        const ScopedLock lock(mClientLock);
        mRebuildSharedReverbRoom = wasHostingSharedReverb ? info.groupName : String();
    }

    resetAooClientEngine(true);
    initializeAoo(mUseSpecificUdpPort);

    {
        const ScopedLock lock(mCurrentUsernameLock);
        mCurrentUsername = info.userName;
    }

    return true;
}


void SonobusAudioProcessor::cancelInPlaceRoomRebuild()
{
    mInPlaceRoomRebuildActive.store(false, std::memory_order_release);
    RoomReconnectState::RoomRebuildPreserver<std::shared_ptr<roompeerreceive::Insert>>::SnapshotMap discarded;
    {
        const ScopedWriteLock sl(mCoreLock);
        discarded = mPreservedPeerRebuildStates.extractAll();
    }
    {
        const ScopedLock lock(mClientLock);
        mRebuildSharedReverbRoom.clear();
    }
}


void SonobusAudioProcessor::addRecentServerConnectionInfo(const AooServerConnectionInfo & cinfo)
{
    const ScopedLock sl (mRecentsLock);

    // look for existing match, and update only timestamp if found, otherwise add to end
    int index = mRecentConnectionInfos.indexOf(cinfo);
    if (index >= 0) {
        // already there
        mRecentConnectionInfos.getReference(index).timestamp = cinfo.timestamp;
    } else {
        // add it
        mRecentConnectionInfos.add(cinfo);
    }
    // resort
    mRecentConnectionInfos.sort();
    
    // limit to 10
    if (mRecentConnectionInfos.size() > 10) {
        mRecentConnectionInfos.removeRange(10, mRecentConnectionInfos.size() - 10);
    }
}


int SonobusAudioProcessor::getRecentServerConnectionInfos(Array<AooServerConnectionInfo> & retarray)
{
    const ScopedLock sl (mRecentsLock);
    retarray = mRecentConnectionInfos;
    return retarray.size();
}


void SonobusAudioProcessor::clearRecentServerConnectionInfos()
{
    const ScopedLock sl (mRecentsLock);
    mRecentConnectionInfos.clear();
}


void SonobusAudioProcessor::removeRecentServerConnectionInfo(int index)
{
    const ScopedLock sl (mRecentsLock);
    if (index < mRecentConnectionInfos.size()) {
        mRecentConnectionInfos.remove(index);
    }
}


int SonobusAudioProcessor::getPublicGroupInfos(Array<AooPublicGroupInfo> & retarray)
{
    retarray.clearQuick();

    const ScopedLock sl (mPublicGroupsLock);
    for (auto & item : mPublicGroupInfos) {
        retarray.add(item.second);
    }
    return retarray.size();
}


void SonobusAudioProcessor::setAutoconnectToGroupPeers(bool flag)
{
    mAutoconnectGroupPeers = flag;
}


bool SonobusAudioProcessor::setWatchPublicGroups(bool flag)
{
    if (!mAooClient) return false;

    const ScopedLock sl (mPublicGroupsLock);
    mPublicGroupInfos.clear();
    mWatchPublicGroups = flag;
    mPublicGroupSnapshotReady = false;
    int32_t retval = mAooClient->group_watch_public(flag);


    if (retval < 0) {
        DBG("Error watching public groups: " << retval);
    }

    return retval >= 0;

}


bool SonobusAudioProcessor::joinServerGroup(const String & group, const String & groupsecret, bool isPublic)
{
    if (!mAooClient || group.trim().isEmpty() || group.length() > AooServerConnectionInfo::maxRoomNameLength)
        return false;
    return sendServerGroupJoin(group, groupsecret, isPublic);
}


bool SonobusAudioProcessor::sendServerGroupJoin(const String & group, const String & groupsecret, bool isPublic)
{
    {
        const ScopedLock lock(mClientLock);
        mActiveConnectionInfo.groupName = group;
        mActiveConnectionInfo.groupPassword = groupsecret;
        mActiveConnectionInfo.groupIsPublic = isPublic;
    }
    int32_t retval = mAooClient->group_join(group.toRawUTF8(), groupsecret.toRawUTF8(), isPublic);
    
    if (retval < 0) {
        DBG("Error joining group " << group << " : " << retval);
    }
    
    return retval >= 0;
}


bool SonobusAudioProcessor::leaveServerGroup(const String & group)
{
    const bool wasInPlaceRebuild = isInPlaceRoomRebuildActive();
    cancelInPlaceRoomRebuild();

    if (!mAooClient) return false;

    int32_t retval = mAooClient->group_leave(group.toRawUTF8());
    if (retval >= 0 && !wasInPlaceRebuild) {
        setSessionMode(RoomSessionMode::Mode::LowLatency, false);
        setRoomTitle({}, false);
    }
    
    if (retval < 0) {
        DBG("Error leaving group " << group << " : " << retval);
    }

    const ScopedLock sl (mClientLock);        
    
    if (mCurrentJoinedGroup == group) {
        mCurrentJoinedGroup.clear();
    }

    if (mMetEnabled.get()) {
        mMetEnabled = false;
        if (auto* param = mState.getParameter(paramMetEnabled))
            param->setValueNotifyingHost(0.0f);
    }
    
    return retval >= 0;
}


String SonobusAudioProcessor::getCurrentJoinedGroup() const { 
    const ScopedLock sl (mClientLock);        
    return mCurrentJoinedGroup;     
}


void SonobusAudioProcessor::setRemotePeerAudioCodecFormat(int index, int formatIndex)
{
    if (!isPositiveAndBelow(formatIndex, mAudioFormats.size()) || index >= mRemotePeers.size()) return;
    const ScopedReadLock sl (mCoreLock);        
 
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
        //remote->oursource->setup(getSampleRate(), remote->packetsize    , getTotalNumOutputChannels());        
        
        setupSourceFormat(remote, remote->latencysource.get(), true);
        remote->latencysource->setup(getSampleRate(), currSamplesPerBlock, 1);
        setupSourceFormat(remote, remote->echosource.get(), true);
        remote->echosource->setup(getSampleRate(), currSamplesPerBlock, 1);
        
        remote->latencyDirty = true;
    }
}


int SonobusAudioProcessor::getRemotePeerAudioCodecFormat(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (!isPositiveAndBelow(index, mRemotePeers.size())) return -1;
    auto remote = mRemotePeers.getUnchecked(index);
    return getSafeCodecFormat(remote->formatIndex < 0 ? mDefaultAudioFormatIndex : remote->formatIndex);
}


bool SonobusAudioProcessor::getRemotePeerReceiveAudioCodecFormat(int index, AudioCodecFormatInfo & retinfo) const
{
    const ScopedReadLock sl (mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size())) return false;
    auto remote = mRemotePeers.getUnchecked(index);
    retinfo = remote->recvFormat;
    return true;
}


bool SonobusAudioProcessor::setRequestRemotePeerSendAudioCodecFormat(int index, int formatIndex)
{
    if (formatIndex >= mAudioFormats.size() || index >= mRemotePeers.size()) return false;
    

    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);

    aoo_format_storage fmt;
    
    
    if (formatIndex >= 0) {
        const AudioCodecFormatInfo & info = mAudioFormats.getReference(formatIndex);

        if (formatInfoToAooFormat(info, remote->recvChannels, fmt)) {
            remote->oursink->request_source_codec_change(remote->endpoint, remote->remoteSourceId, fmt.header);

            remote->reqRemoteSendFormatIndex = formatIndex; 
            return true;
        }
        else {
            return false;
        }
    } else {
        remote->reqRemoteSendFormatIndex = -1; // no preference
        return true;
    }
}


int SonobusAudioProcessor::getRequestRemotePeerSendAudioCodecFormat(int index) const
{
    if (index >= mRemotePeers.size()) return -1;
    
    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);

    return remote->reqRemoteSendFormatIndex;    
}


int SonobusAudioProcessor::getRemotePeerOrderPriority(int index) const
{
    if (index >= mRemotePeers.size()) return -1;
    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    return remote->orderPriority;
}


void SonobusAudioProcessor::setRemotePeerOrderPriority(int index, int priority)
{
    if (index >= mRemotePeers.size()) return;

    const ScopedReadLock sl (mCoreLock);

    auto remote = mRemotePeers.getUnchecked(index);
    remote->orderPriority = priority;
}


int SonobusAudioProcessor::getRemotePeerSendPacketsize(int index) const
{
    if (index >= mRemotePeers.size()) return -1;
    const ScopedReadLock sl (mCoreLock);        
    auto remote = mRemotePeers.getUnchecked(index);
    return remote->packetsize;
}


void SonobusAudioProcessor::setRemotePeerSendPacketsize(int index, int psize)
{
    if (index >= mRemotePeers.size()) return;
    
    const ScopedReadLock sl (mCoreLock);        

    DBG("Setting packet size to " << psize);
    
    auto remote = mRemotePeers.getUnchecked(index);
    remote->packetsize = remote->endpoint->relayId ? jmin(psize, aoo::net::relay::max_payload) : psize;
    
    if (remote->oursource) {
        //setupSourceFormat(remote, remote->oursource.get());

        //remote->oursource->setup(getSampleRate(), remote->packetsize, getTotalNumInputChannels());

        remote->oursource->set_packetsize(remote->packetsize);
    }
    
}


void SonobusAudioProcessor::setRemotePeerCompressorParams(int index, int changroup, CompressorParams & params)
{
    if (index >= mRemotePeers.size()) return;
    
    const ScopedReadLock sl (mCoreLock);        

    auto remote = mRemotePeers.getUnchecked(index);

    // sanity check and compute automakeupgain if necessary    
    params.ratio = jlimit(1.0f, 120.0f, params.ratio);
    if (params.automakeupGain) {
        // makeupgain = (-thresh -  abs(thresh/ratio))/2
        params.makeupGainDb = (-params.thresholdDb - abs(params.thresholdDb/params.ratio)) * 0.5f;
    }

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        remote->chanGroups[changroup].params.compressorParams = params;
        remote->chanGroups[changroup].compressorParamsChanged = true;
    }
}


bool SonobusAudioProcessor::getRemotePeerCompressorParams(int index, int changroup, CompressorParams & retparams)
{
    if (index >= mRemotePeers.size()) return false;
    const ScopedReadLock sl (mCoreLock);        
    auto remote = mRemotePeers.getUnchecked(index);
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = remote->chanGroups[changroup].params.compressorParams;
        return true;
    }
    return false;

}


void SonobusAudioProcessor::setRemotePeerExpanderParams(int index, int changroup, SonoAudio::CompressorParams & params)
{
    if (index >= mRemotePeers.size()) return;

    const ScopedReadLock sl (mCoreLock);

    auto remote = mRemotePeers.getUnchecked(index);

    // sanity check and compute automakeupgain if necessary
    params.ratio = jlimit(1.0f, 120.0f, params.ratio);

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        remote->chanGroups[changroup].params.expanderParams = params;
        remote->chanGroups[changroup].expanderParamsChanged = true;
    }
}


bool SonobusAudioProcessor::getRemotePeerExpanderParams(int index, int changroup, SonoAudio::CompressorParams & retparams)\
{
    if (index >= mRemotePeers.size()) return false;
    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = remote->chanGroups[changroup].params.expanderParams;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerEqParams(int index, int changroup, SonoAudio::ParametricEqParams & params)
{
    if (index >= mRemotePeers.size()) return;

    const ScopedReadLock sl (mCoreLock);

    auto remote = mRemotePeers.getUnchecked(index);

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        remote->chanGroups[changroup].params.eqParams = params;
        remote->chanGroups[changroup].eqParamsChanged = true;
    }
}


bool SonobusAudioProcessor::getRemotePeerEqParams(int index, int changroup, SonoAudio::ParametricEqParams & retparams)
{
    if (index >= mRemotePeers.size()) return false;
    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = remote->chanGroups[changroup].params.eqParams;
        return true;
    }
    return false;
}


bool SonobusAudioProcessor::getRemotePeerEffectsActive(int index, int changroup)
{
    if (index >= mRemotePeers.size()) return false;
    const ScopedReadLock sl (mCoreLock);
    auto remote = mRemotePeers.getUnchecked(index);
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return remote->chanGroups[changroup].params.compressorParams.enabled || remote->chanGroups[changroup].params.expanderParams.enabled || remote->chanGroups[changroup].params.eqParams.enabled || remote->chanGroups[changroup].params.invertPolarity || (remote->chanGroups[changroup].params.monReverbSend > 0.0f);
    }
    return false;


}


SonobusAudioProcessor::EndpointState * SonobusAudioProcessor::findOrAddRawEndpoint(void * rawaddr, int64_t relayId)
{
    String ipaddr;
    int port = 0 ;

    char hostip[INET6_ADDRSTRLEN];
    if (inet_ntop(AF_INET, get_in_addr((struct sockaddr *)rawaddr), hostip, sizeof(hostip)) == nullptr) {
        DBG("Error converting raw addr to IP");
        return nullptr;
    } else {
        ipaddr = hostip;
        port = ntohs(get_in_port((struct sockaddr *)rawaddr));        
        return findOrAddEndpoint(ipaddr, port, relayId);
    }    
}


SonobusAudioProcessor::EndpointState * SonobusAudioProcessor::findOrAddEndpoint(const String & host, int port, int64_t relayId)
{
    const ScopedLock sl (mEndpointsLock);        
    
    EndpointState * endpoint = 0;
    
    for (auto ep : mEndpoints) {
        if (relayId ? ep->relayId == relayId : !ep->relayId && ep->ipaddr == host && ep->port == port) {
            endpoint = ep;
            break;
        }
    }
    
    if (!endpoint) {
        // add it as new
        endpoint = mEndpoints.add(new EndpointState(host, port));
        endpoint->owner = mUdpSocket.get();
        endpoint->relayId = relayId;
        if (relayId)
            endpoint->relayClient = mAooClient.get();
        else
            endpoint->peer = std::make_unique<DatagramSocket::RemoteAddrInfo>(host, port);
        DBG("Added new endpoint for " << host << ":" << port);
    }
    return endpoint;
}


void SonobusAudioProcessor::updateSafetyMuting(RemotePeer * peer)
{
    // assumed corelock already held
    //const float droprate =  (peer->dataPacketsDropped) / ((nowtime - peer->resetDroptime)*1e-3);
    const float droprate = peer->fastDropRate.xbar;
    const float safetyunmutethreshrate = 2.0f;
    const float safetyunmutethreshmintime = 0.5f;
    const float safetyunmutethreshtime = 0.75f;
    const float jitterbufthresh = 15.0f;

    double nowtime = Time::getMillisecondCounterHiRes();
    double timesincereset = (nowtime - peer->resetDroptime) * 1e-3;
    double deltadroptime = peer->lastDroptime > 0 ? (nowtime - peer->lastDroptime) * 1e-3 : timesincereset;


    if ((timesincereset > safetyunmutethreshmintime)
        && ((droprate > 0.0f && droprate < safetyunmutethreshrate)
            || (droprate == 0.0f && deltadroptime > safetyunmutethreshtime)
            || (peer->buffertimeMs > jitterbufthresh))) {
        DBG("Droprate: " << droprate << "  deltatime: " << deltadroptime << " buftimems: " << peer->buffertimeMs);
        DBG("Unmuting after reset drop");
        peer->resetSafetyMuted = false;
    }

    peer->fastDropRate.Z *= 0.965;

    float realdroprate =  (peer->dataPacketsDropped - peer->lastDropCount) / deltadroptime;
    peer->fastDropRate.push(realdroprate);

}


void SonobusAudioProcessor::doReceiveData()
{
    // receive from udp port, and parse packet
    char buf[AOO_MAXPACKETSIZE];
    String senderIP;
    int senderPort;
    
    int nbytes = mUdpSocket->read(buf, AOO_MAXPACKETSIZE, false, senderIP, senderPort);

    if (nbytes == 0) return;
    else if (nbytes < 0) {
        DBG("Error receiving UDP");
        return;
    }
    
    // find endpoint from sender info
    EndpointState * endpoint = findOrAddEndpoint(senderIP, senderPort);
    constexpr char relayPrefix[] = "/aoo/client/relay/";
    if (mAooClient && nbytes >= sizeof(relayPrefix) && !memcmp(buf, relayPrefix, sizeof(relayPrefix) - 1)) {
        int32_t payloadSize = nbytes;
        const auto relayId = mAooClient->unwrap_relay(buf, payloadSize, endpoint->getRawAddr());
        if (!relayId)
            return;
        const ScopedLock lock(mEndpointsLock);
        endpoint = nullptr;
        for (auto* candidate : mEndpoints) {
            if (candidate->relayId == relayId) {
                endpoint = candidate;
                break;
            }
        }
        if (!endpoint)
            return;
        nbytes = payloadSize;
    }
    
    endpoint->recvBytes += nbytes + UDP_OVERHEAD_BYTES;
    
    // parse packet for AOO events
    
    int32_t type, id = AOO_ID_NONE, dummyid;
    if ((aoo_parse_pattern(buf, nbytes, &type, &id) > 0)
        || (aoonet_parse_pattern(buf, nbytes, &type) > 0))
    {
        if ((type == AOO_TYPE_SINK && id >= sharedWetSinkOffset)
            || (type == AOO_TYPE_SOURCE && id == sharedWetSourceId)) {
            const ScopedReadLock lock(mCoreLock);
            for (auto* peer : mRemotePeers) {
                if (peer->endpoint != endpoint || peer->groupName != sharedReverbRoom)
                    continue;
                if (type == AOO_TYPE_SINK && peer->ourId + sharedWetSinkOffset == id
                    && sharedReverbHost.isNotEmpty() && peer->userName == sharedReverbHost
                    && !sharedReverbHosting.load(std::memory_order_acquire) && peer->recvAllow) {
                    peer->sharedWetSink->handle_message(buf, nbytes, endpoint, endpoint_send);
                    break;
                }
                if (type == AOO_TYPE_SOURCE && canSendSharedReverbTo(*peer)) {
                    sharedReverbSource->handle_message(buf, nbytes, endpoint, endpoint_send);
                    break;
                }
            }
            return;
        }
        {
            
            if (type == AOO_TYPE_SINK){
                // forward OSC packet to matching sink(s)
                const ScopedReadLock sl (mCoreLock);        
                
                for (auto & remote : mRemotePeers) {
                    if (!remote->oursink) continue;
                    
                    if (id == AOO_ID_NONE) {
                        // this is a compact data message, try them all
                        if (remote->oursink->handle_message(buf, nbytes, endpoint, endpoint_send)) {
                            remote->dataPacketsReceived += 1;
                            if (remote->recvAllow && !remote->recvActive) {
                                remote->recvActive = true;
                            }
                            if (remote->resetSafetyMuted) {
                                updateSafetyMuting(remote);
                            }
                            break;
                        }
                    }
                    
                    if (id == AOO_ID_WILDCARD || (remote->oursink->get_id(dummyid) && id == dummyid) ) {
                        if (remote->oursink->handle_message(buf, nbytes, endpoint, endpoint_send)) {
                            remote->dataPacketsReceived += 1;
                            if (remote->recvAllow && !remote->recvActive) {
                                remote->recvActive = true;
                            }
                            if (remote->resetSafetyMuted) {
                                updateSafetyMuting(remote);
                            }
                        }
                        
                        if (id != AOO_ID_WILDCARD) break;
                    }
                    
                    if (remote->echosink->get_id(dummyid) && id == dummyid) {
                        remote->echosink->handle_message(buf, nbytes, endpoint, endpoint_send);
                        break;
                    }
                    else if (remote->latencysink->get_id(dummyid) && id == dummyid) {
                        remote->latencysink->handle_message(buf, nbytes, endpoint, endpoint_send);
                        break;
                    }
                    
                }
                
            } else if (type == AOO_TYPE_SOURCE){
                // forward OSC packet to matching sources(s)
                const ScopedReadLock sl (mCoreLock);        

                
                if (mAooDummySource->get_id(dummyid) && id == dummyid) {
                    // this is the special one that can accept blind invites
                    mAooDummySource->handle_message(buf, nbytes, endpoint, endpoint_send);
                }
                else {
                    for (auto & remote : mRemotePeers) {
                        if (!remote->oursource) continue;
                        if (id == AOO_ID_WILDCARD || (remote->oursource->get_id(dummyid) && id == dummyid)) {
                            remote->oursource->handle_message(buf, nbytes, endpoint, endpoint_send);
                            if (id != AOO_ID_WILDCARD) break;
                        }
                        
                        if (remote->echosource->get_id(dummyid) && id == dummyid) {
                            remote->echosource->handle_message(buf, nbytes, endpoint, endpoint_send);
                            break;
                        }
                        else if (remote->latencysource->get_id(dummyid) && id == dummyid) {
                            remote->latencysource->handle_message(buf, nbytes, endpoint, endpoint_send);
                            break;
                        }
                    }
                }

                
            } else if (type == AOO_TYPE_CLIENT || type == AOO_TYPE_PEER){
                // forward OSC packet to matching client

                //DBG("Got AOO_CLIENT or PEER data");

                if (mAooClient && !endpoint->relayId) {
                    mAooClient->handle_message(buf, nbytes, endpoint->getRawAddr());
                }
                
                /*
                 for (int i = 0; i < x->x_numclients; ++i){
                 if (pd_class(x->x_clients[i].c_obj) == aoo_client_class)
                 {
                 t_aoo_client *c = (t_aoo_client *)x->x_clients[i].c_obj;
                 aoo_client_handle_message(c, buf, nbytes,
                 ep, (aoo_replyfn)endpoint_send);
                 break;
                 }
                 }
                 */
            } else if (type == AOO_TYPE_SERVER){
                // ignore
                DBG("Got AOO_SERVER data");

                if (mAooServer) {
                    // mAooServer->handle_message(buf, nbytes, endpoint);
                }
                
            } else {
                DBG("SonoBus bug: unknown aoo type: " << type);
            }
        }

        // notify send thread
        notifySendThread();

    }
    else if (handleOtherMessage(endpoint, buf, nbytes)) {

    }
    else {
        // not a valid AoO OSC message
        DBG("SonoBus: not a valid AOO message!");
    }
        
}


// XXX
// all of this should be refactored into its own class

#define SONOBUS_MSG_DOMAIN "/sb"
#define SONOBUS_MSG_DOMAIN_LEN 3

#define SONOBUS_MSG_PEERINFO "/pinfo"
#define SONOBUS_MSG_PEERINFO_LEN 6
#define SONOBUS_FULLMSG_PEERINFO SONOBUS_MSG_DOMAIN SONOBUS_MSG_PEERINFO

#define SONOBUS_MSG_LAYOUTINFO "/clayinfo"
#define SONOBUS_MSG_LAYOUTINFO_LEN 9
#define SONOBUS_FULLMSG_LAYOUTINFO SONOBUS_MSG_DOMAIN SONOBUS_MSG_LAYOUTINFO

#define SONOBUS_MSG_CHAT "/chat"
#define SONOBUS_MSG_CHAT_LEN 5
#define SONOBUS_FULLMSG_CHAT SONOBUS_MSG_DOMAIN SONOBUS_MSG_CHAT

#define SONOBUS_MSG_PING "/ping"
#define SONOBUS_MSG_PING_LEN 5
#define SONOBUS_FULLMSG_PING SONOBUS_MSG_DOMAIN SONOBUS_MSG_PING

#define SONOBUS_MSG_PINGACK "/pngack"
#define SONOBUS_MSG_PINGACK_LEN 7
#define SONOBUS_FULLMSG_PINGACK SONOBUS_MSG_DOMAIN SONOBUS_MSG_PINGACK

#define SONOBUS_MSG_REQLATINFO "/reqlatinfo"
#define SONOBUS_MSG_REQLATINFO_LEN 12
#define SONOBUS_FULLMSG_REQLATINFO SONOBUS_MSG_DOMAIN SONOBUS_MSG_REQLATINFO

#define SONOBUS_MSG_LATINFO "/latinfo"
#define SONOBUS_MSG_LATINFO_LEN 8
#define SONOBUS_FULLMSG_LATINFO SONOBUS_MSG_DOMAIN SONOBUS_MSG_LATINFO

#define SONOBUS_MSG_SUGGESTLAT "/suggestlat"
#define SONOBUS_MSG_SUGGESTLAT_LEN 11
#define SONOBUS_FULLMSG_SUGGESTLAT SONOBUS_MSG_DOMAIN SONOBUS_MSG_SUGGESTLAT

#define SONOBUS_MSG_BLOCKEDINFO "/blockedinfo"
#define SONOBUS_MSG_BLOCKEDINFO_LEN 13
#define SONOBUS_FULLMSG_BLOCKEDINFO SONOBUS_MSG_DOMAIN SONOBUS_MSG_BLOCKEDINFO

#define SONOBUS_MSG_SUGGEST_GROUP "/suggestgroup"
#define SONOBUS_MSG_SUGGEST_GROUP_LEN 14
#define SONOBUS_FULLMSG_SUGGEST_GROUP SONOBUS_MSG_DOMAIN SONOBUS_MSG_SUGGEST_GROUP

#define SONOBUS_MSG_SESSIONMODE "/sessionmode"
#define SONOBUS_MSG_SESSIONMODE_LEN 12
#define SONOBUS_FULLMSG_SESSIONMODE SONOBUS_MSG_DOMAIN SONOBUS_MSG_SESSIONMODE

#define SONOBUS_MSG_ROOMTITLE "/roomtitle"
#define SONOBUS_MSG_ROOMTITLE_LEN 10
#define SONOBUS_FULLMSG_ROOMTITLE SONOBUS_MSG_DOMAIN SONOBUS_MSG_ROOMTITLE


enum {
    SONOBUS_MSGTYPE_UNKNOWN = 0,
    SONOBUS_MSGTYPE_PEERINFO,
    SONOBUS_MSGTYPE_LAYOUTINFO,
    SONOBUS_MSGTYPE_CHAT,
    SONOBUS_MSGTYPE_PING,
    SONOBUS_MSGTYPE_PINGACK,
    SONOBUS_MSGTYPE_REQLATINFO,
    SONOBUS_MSGTYPE_LATINFO,
    SONOBUS_MSGTYPE_SUGGESTLAT,
    SONOBUS_MSGTYPE_BLOCKEDINFO,
    SONOBUS_MSGTYPE_SUGGESTGROUP,
    SONOBUS_MSGTYPE_SESSIONMODE,
    SONOBUS_MSGTYPE_ROOMTITLE
};


static int32_t sonobusOscParsePattern(const char *msg, int32_t n, int32_t & rettype)
{
    int32_t offset = 0;
    if (n >= SONOBUS_MSG_DOMAIN_LEN
        && !memcmp(msg, SONOBUS_MSG_DOMAIN, SONOBUS_MSG_DOMAIN_LEN))
    {
        offset += SONOBUS_MSG_DOMAIN_LEN;

        if (n >= (offset + SONOBUS_MSG_PING_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_PING, SONOBUS_MSG_PING_LEN))
        {
            rettype = SONOBUS_MSGTYPE_PING;
            offset += SONOBUS_MSG_PING_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_PINGACK_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_PINGACK, SONOBUS_MSG_PINGACK_LEN))
        {
            rettype = SONOBUS_MSGTYPE_PINGACK;
            offset += SONOBUS_MSG_PINGACK_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_PEERINFO_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_PEERINFO, SONOBUS_MSG_PEERINFO_LEN))
        {
            rettype = SONOBUS_MSGTYPE_PEERINFO;
            offset += SONOBUS_MSG_PEERINFO_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_LAYOUTINFO_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_LAYOUTINFO, SONOBUS_MSG_LAYOUTINFO_LEN))
        {
            rettype = SONOBUS_MSGTYPE_LAYOUTINFO;
            offset += SONOBUS_MSG_LAYOUTINFO_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_CHAT_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_CHAT, SONOBUS_MSG_CHAT_LEN))
        {
            rettype = SONOBUS_MSGTYPE_CHAT;
            offset += SONOBUS_MSG_CHAT_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_REQLATINFO_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_REQLATINFO, SONOBUS_MSG_REQLATINFO_LEN))
        {
            rettype = SONOBUS_MSGTYPE_REQLATINFO;
            offset += SONOBUS_MSG_REQLATINFO_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_LATINFO_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_LATINFO, SONOBUS_MSG_LATINFO_LEN))
        {
            rettype = SONOBUS_MSGTYPE_LATINFO;
            offset += SONOBUS_MSG_LATINFO_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_SUGGESTLAT_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_SUGGESTLAT, SONOBUS_MSG_SUGGESTLAT_LEN))
        {
            rettype = SONOBUS_MSGTYPE_SUGGESTLAT;
            offset += SONOBUS_MSG_SUGGESTLAT_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_BLOCKEDINFO_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_BLOCKEDINFO, SONOBUS_MSG_BLOCKEDINFO_LEN))
        {
            rettype = SONOBUS_MSGTYPE_BLOCKEDINFO;
            offset += SONOBUS_MSG_BLOCKEDINFO_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_SUGGEST_GROUP_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_SUGGEST_GROUP, SONOBUS_MSG_SUGGEST_GROUP_LEN))
        {
            rettype = SONOBUS_MSGTYPE_SUGGESTGROUP;
            offset += SONOBUS_MSG_SUGGEST_GROUP_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_SESSIONMODE_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_SESSIONMODE, SONOBUS_MSG_SESSIONMODE_LEN))
        {
            rettype = SONOBUS_MSGTYPE_SESSIONMODE;
            offset += SONOBUS_MSG_SESSIONMODE_LEN;
            return offset;
        }
        else if (n >= (offset + SONOBUS_MSG_ROOMTITLE_LEN)
            && !memcmp(msg + offset, SONOBUS_MSG_ROOMTITLE, SONOBUS_MSG_ROOMTITLE_LEN))
        {
            rettype = SONOBUS_MSGTYPE_ROOMTITLE;
            offset += SONOBUS_MSG_ROOMTITLE_LEN;
            return offset;
        }
        else {
            return 0;
        }
    }
    return 0;
}


static void setSessionModeSinkResendOptions(aoo::isink* sink, const RoomSessionMode::Profile& profile)
{
    if (!sink) return;
    int32_t v = profile.resendIntervalMs;
    sink->set_option(aoo_opt_resend_interval, AOO_ARG(v));
    v = profile.resendLimit;
    sink->set_option(aoo_opt_resend_limit, AOO_ARG(v));
    v = profile.resendMaxNumFrames;
    sink->set_option(aoo_opt_resend_maxnumframes, AOO_ARG(v));
}


static void setSessionModeSinkDrain(aoo::isink* sink, int32_t drain)
{
    if (sink) sink->set_option(aoo_opt_drain_playout_reserve, AOO_ARG(drain));
}


void SonobusAudioProcessor::applySessionModeProfileToPeer(RemotePeer* peer, const RoomSessionMode::Profile& profile,
                                                          bool enteringChat, bool forceLowLatencyReset, bool reapplySourceFormat)
{
    if (!peer) return;

    const bool restoreFromChat = !enteringChat && (forceLowLatencyReset || peer->lowLatencyFormatSaved);
    peer->playoutReserveDrainEnabled = profile.enablePlayoutReserveDrain;

    setSessionModeSinkResendOptions(peer->oursink.get(), profile);
    setSessionModeSinkResendOptions(peer->echosink.get(), profile);
    setSessionModeSinkResendOptions(peer->latencysink.get(), profile);

    const int32_t drain = (profile.enablePlayoutReserveDrain
        && peer->autosizeBufferMode == AutoNetBufferModeAutoFull && !peer->latencyMatched) ? 1 : 0;
    peer->updatePlayoutDrain();
    setSessionModeSinkDrain(peer->echosink.get(), drain);
    setSessionModeSinkDrain(peer->latencysink.get(), drain);

    if (peer->oursource) {
        int32_t resendBuf = profile.resendBufferSizeMs;
        peer->oursource->set_option(aoo_opt_resend_buffersize, AOO_ARG(resendBuf));
    }

    if (enteringChat) {
        if (!peer->lowLatencyFormatSaved) {
            peer->savedLowLatencyFormatIndex = peer->formatIndex;
            peer->lowLatencyFormatSaved = true;
        }
    } else if (peer->lowLatencyFormatSaved) {
        peer->formatIndex = peer->savedLowLatencyFormatIndex;
        peer->savedLowLatencyFormatIndex = -1;
        peer->lowLatencyFormatSaved = false;
    }

    if (peer->autosizeBufferMode != AutoNetBufferModeOff) {
        const float minBufMs = getMinimumRemotePeerBufferTime();
        const float adjms = 1000.0f * currSamplesPerBlock / getSampleRate();
        if (enteringChat) {
            const float target = jmax(profile.jitterBaselineMs, minBufMs);
            if (peer->buffertimeMs < target) {
                peer->buffertimeMs = target;
                peer->totalEstLatency = peer->smoothPingTime.xbar + 2*peer->buffertimeMs + adjms;
                if (peer->hasRealLatency)
                    peer->totalEstLatency = peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                int32_t buffer = static_cast<int32_t>(peer->buffertimeMs);
                if (peer->oursink) peer->oursink->set_buffersize(buffer);
                if (peer->echosink) peer->echosink->set_buffersize(buffer);
                if (peer->latencysink) peer->latencysink->set_buffersize(buffer);
                peer->fillRatioSlow.reset();
                peer->fillRatio.reset();
                peer->latencyDirty = true;
            }
        } else if (restoreFromChat) {
            const float floorMs = RoomJitterTuning::jitterFloor(minBufMs, peer->smoothPingTime.s2xx,
                                                                peer->fillRatio.xbar, profile.jitterFloorMaxAllowanceMs);
            const float target = jmax(minBufMs, floorMs);
            peer->buffertimeMs = target;
            peer->totalEstLatency = peer->smoothPingTime.xbar + 2*peer->buffertimeMs + adjms;
            int32_t buffer = static_cast<int32_t>(peer->buffertimeMs);
            if (peer->oursink) peer->oursink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
            if (peer->echosink) peer->echosink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
            if (peer->latencysink) peer->latencysink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
            peer->fillRatioSlow.reset();
            peer->fillRatio.reset();
            peer->netBufAutoBaseline = minBufMs;
            peer->latencyDirty = true;
            peer->autoNetbufInitCompleted = false;
            peer->lastDroptime = Time::getMillisecondCounterHiRes();
            peer->lastDropRateSampleTime = peer->lastDroptime;
            peer->resetDroptime = peer->lastDroptime;
            peer->resetSafetyMuted = false;
            peer->dataPacketsResent = 0;
            peer->dataPacketsDropped = 0;
            peer->lastDropCount = 0;
            peer->fastDropRate.resetInitVal(0.0f);
            if (peer->hasRealLatency)
                peer->totalEstLatency = peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
        }
    }

    if (reapplySourceFormat)
        applyPeerSourceFormat(peer);
}


void SonobusAudioProcessor::sendSessionModeToPeer(RemotePeer* peer, RoomSessionMode::Mode mode)
{
    if (!peer || !peer->endpoint) return;
    char buf[64];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_SESSIONMODE)
            << static_cast<osc::int32>(mode)
            << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in SESSIONMODE message constructions: " << e.what());
        return;
    }
    sendPeerMessage(peer, msg.Data(), static_cast<int32_t>(msg.Size()));
}


void SonobusAudioProcessor::broadcastSessionMode(RoomSessionMode::Mode mode)
{
    const ScopedReadLock sl (mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i)
        sendSessionModeToPeer(mRemotePeers.getUnchecked(i), mode);
}


void SonobusAudioProcessor::setSessionMode(RoomSessionMode::Mode mode, bool broadcastToPeers)
{
    const int newMode = static_cast<int>(mode);
    const int oldMode = mSessionMode.exchange(newMode, std::memory_order_acq_rel);
    const bool modeChanged = oldMode != newMode;
    const bool enteringChat = mode == RoomSessionMode::Mode::Chat;
    const bool leavingChat = modeChanged && oldMode == static_cast<int>(RoomSessionMode::Mode::Chat);
    const auto profile = RoomSessionMode::profileFor(mode);

    if (modeChanged)
        mSessionModeRevision.fetch_add(1, std::memory_order_release);

    {
        const ScopedReadLock sl (mCoreLock);
        for (int i = 0; i < mRemotePeers.size(); ++i) {
            auto* peer = mRemotePeers.getUnchecked(i);
            applySessionModeProfileToPeer(peer, profile, enteringChat, leavingChat, modeChanged);
        }
        if (modeChanged && mRemotePeers.size() > 0)
            sendRemotePeerInfoUpdate(-1);
    }

    if (broadcastToPeers)
        broadcastSessionMode(mode);
}


String SonobusAudioProcessor::getRoomTitle() const
{
    const ScopedLock sl(mRoomTitleLock);
    return mRoomTitle;
}


void SonobusAudioProcessor::sendRoomTitleToPeer(RemotePeer* peer, const String& title)
{
    if (!peer || !peer->endpoint) return;
    char buf[512];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_ROOMTITLE)
            << title.toRawUTF8()
            << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in ROOMTITLE message construction: " << e.what());
        return;
    }
    sendPeerMessage(peer, msg.Data(), static_cast<int32_t>(msg.Size()));
}


void SonobusAudioProcessor::broadcastRoomTitle(const String& title)
{
    const ScopedReadLock sl (mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i)
        sendRoomTitleToPeer(mRemotePeers.getUnchecked(i), title);
}


void SonobusAudioProcessor::setRoomTitle(const String& title, bool broadcastToPeers)
{
    const auto sanitized = String::fromUTF8(RoomTitle::sanitizeUtf8(title.toStdString()).c_str());
    bool changed = false;
    {
        const ScopedLock sl(mRoomTitleLock);
        if (mRoomTitle != sanitized) {
            mRoomTitle = sanitized;
            changed = true;
        }
    }
    if (changed)
        mRoomTitleRevision.fetch_add(1, std::memory_order_release);
    if (broadcastToPeers)
        broadcastRoomTitle(sanitized);
}


bool SonobusAudioProcessor::handleOtherMessage(EndpointState * endpoint, const char *msg, int32_t n)
{
    // try to parse it as an OSC /sb  message
    int32_t type = SONOBUS_MSGTYPE_UNKNOWN;
    int32_t onset = 0;

    if (! (onset = sonobusOscParsePattern(msg, n, type))) {
        return false;
    }

    try {
        osc::ReceivedPacket packet(msg, n);
        osc::ReceivedMessage message(packet);

        if (type == SONOBUS_MSGTYPE_PING) {
            // received from the other side
            // args: t:origtime

            auto it = message.ArgumentsBegin();
            auto tt = (it++)->AsTimeTag();

            // now prepare and send ack immediately
            auto tt2 = aoo_osctime_get(); // use real system time

            char buf[AOO_MAXPACKETSIZE];
            osc::OutboundPacketStream outmsg(buf, sizeof(buf));

            try {
                outmsg << osc::BeginMessage(SONOBUS_FULLMSG_PINGACK)
                << osc::TimeTag(tt) << osc::TimeTag(tt2)
                << osc::EndMessage;
            }
            catch (const osc::Exception& e){
                DBG("exception in pingack message constructions: " << e.what());
                return false;
            }

            endpoint_send(endpoint, outmsg.Data(), (int) outmsg.Size());

            DBG("Received ping from " << endpoint->ipaddr << ":" << endpoint->port << "  stamp: " << tt);

        }
        else if (type == SONOBUS_MSGTYPE_PINGACK) {
            // received from the other side
            // args: t:origtime t:theirtime

            auto it = message.ArgumentsBegin();
            auto tt = (it++)->AsTimeTag();
            auto tt2 = (it++)->AsTimeTag();
            auto tt3 = aoo_osctime_get(); // use real system time

            handlePingEvent(endpoint, tt, tt2, tt3); // jlc

        }
        else if (type == SONOBUS_MSGTYPE_PEERINFO) {
            // peerinfo message arguments:
            // blob containing JSON
            auto it = message.ArgumentsBegin();

            const void *infojson;
            osc::osc_bundle_element_size_t size;

            (it++)->AsBlob(infojson, size);

            String jsonstr = String::createStringFromData(infojson, size);

            juce::var infodata;
            auto result = juce::JSON::parse(jsonstr, infodata);
            if (result.failed()) {
                DBG("Peerinfo Json parsing failed: " << result.getErrorMessage());
                return false;
            }

            {
                const ScopedReadLock sl (mCoreLock);

                // find remote peer
                RemotePeer * peer = findRemotePeer(endpoint, -1);
                if (!peer) {
                    DBG("Could not find peer for endpoint");
                    return false;
                }

                handleRemotePeerInfoUpdate(peer, infodata);
            }

        }
        else if (type == SONOBUS_MSGTYPE_LAYOUTINFO) {
            // layout info message arguments:
            // i:sourceid  b:<blob containing valuetree in binary form>
            auto it = message.ArgumentsBegin();
            auto sourceid = (it++)->AsInt32();

            const void *info;
            osc::osc_bundle_element_size_t size;

            (it++)->AsBlob(info, size);
            // jlc

            ValueTree tree = ValueTree::readFromData (info, size);

            if (!tree.isValid()) {
                DBG("layoutinfo parsing failed ");
                return false;
            }
            else {
                DBG("Got layoutinfo");
            }

            bool changed = false;

            {
                const ScopedReadLock sl (mCoreLock);

                // find remote peer
                RemotePeer * peer = findRemotePeer(endpoint, sourceid);
                if (!peer) {
                    DBG("Could not find peer for endpoint: " << endpoint->ipaddr << "src: " <<  sourceid);
                }
                else {
                    peer->recvdChanLayout = true;
                    applyLayoutFormatToPeer(peer, tree);
                    changed = true;
                }
            }

            if (changed) {
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "format");
            }


        }
        else if (type == SONOBUS_MSGTYPE_CHAT) {
            // layout info message arguments:
            // s:groupname s:from s:targets s:tags s:message
            auto it = message.ArgumentsBegin();

            String group (CharPointer_UTF8((it++)->AsString()));
            String from (CharPointer_UTF8((it++)->AsString()));
            String targets (CharPointer_UTF8((it++)->AsString()));
            String tags (CharPointer_UTF8((it++)->AsString()));
            String message (CharPointer_UTF8((it++)->AsString()));

            SBChatEvent chatevent(SBChatEvent::UserType, group, from, targets, tags, message);
            
            if (!isAddressBlocked(endpoint->ipaddr)) {
                
                mAllChatEvents.add(chatevent);
                clientListeners.call(&SonobusAudioProcessor::ClientListener::sbChatEventReceived, this, chatevent);
            }

        }
        else if (type == SONOBUS_MSGTYPE_REQLATINFO) {
            // received from the other side
            // args: none

            if (!isAddressBlocked(endpoint->ipaddr)) {

                
                auto latinfo = getAllLatInfo();
                
                char buf[AOO_MAXPACKETSIZE];
                osc::OutboundPacketStream outmsg(buf, sizeof(buf));
                
                String jsonstr = JSON::toString(latinfo, true, 6);
                
                if (jsonstr.getNumBytesAsUTF8() > AOO_MAXPACKETSIZE - 100) {
                    DBG("Info too big for packet!");
                    return false;
                }
                
                
                try {
                    outmsg << osc::BeginMessage(SONOBUS_FULLMSG_LATINFO)
                    << osc::Blob(jsonstr.toRawUTF8(), (int) jsonstr.getNumBytesAsUTF8())
                    << osc::EndMessage;
                }
                catch (const osc::Exception& e){
                    DBG("exception in reqlat message constructions: " << e.what());
                    return false;
                }
                
                endpoint_send(endpoint, outmsg.Data(), (int) outmsg.Size());
                
                DBG("Received REQLAT from " << endpoint->ipaddr << ":" << endpoint->port);
            }

        }
        else if (type == SONOBUS_MSGTYPE_LATINFO) {
            // peerinfo message arguments:
            // blob containing JSON
            auto it = message.ArgumentsBegin();

            const void *infojson;
            osc::osc_bundle_element_size_t size;

            (it++)->AsBlob(infojson, size);

            String jsonstr = String::createStringFromData(infojson, size);

            juce::var infodata;
            auto result = juce::JSON::parse(jsonstr, infodata);
            if (result.failed()) {
                DBG("Peerinfo Json parsing failed: " << result.getErrorMessage());
                return false;
            }

            handleLatInfo(infodata);

        }
        else if (type == SONOBUS_MSGTYPE_SUGGESTLAT) {
            // received from the other side
            // args: s:username  f:latency

            auto it = message.ArgumentsBegin();
            auto username = String(CharPointer_UTF8((it++)->AsString()));
            auto latency = (it++)->AsFloat();

            if (!isAddressBlocked(endpoint->ipaddr)) {
                clientListeners.call(&SonobusAudioProcessor::ClientListener::peerRequestedLatencyMatch, this, username, latency);
            }
        }
        else if (type == SONOBUS_MSGTYPE_SUGGESTGROUP) {
            // received from the other side
            // args: s:username  s:newgroup s:ispublic

            auto it = message.ArgumentsBegin();
            if (message.ArgumentCount() >= 1) {
                const void *infojson;
                osc::osc_bundle_element_size_t size;

                (it++)->AsBlob(infojson, size);

                String jsonstr = String::createStringFromData(infojson, size);

                juce::var infodata;
                auto result = juce::JSON::parse(jsonstr, infodata);

                if (!isAddressBlocked(endpoint->ipaddr) && infodata.isObject()) {
                    auto username = infodata.getProperty("user", "");
                    auto newgroup = infodata.getProperty("group", "");
                    auto grouppass = infodata.getProperty("group_pass", "");
                    auto ispublic = infodata.getProperty("public", false);
                    auto others = infodata.getProperty("others", {});
                    StringArray otherpeers;
                    if (others.isArray()) {
                        for (auto item : *others.getArray()) {
                            otherpeers.add(item);
                        }
                    }

                    clientListeners.call(&SonobusAudioProcessor::ClientListener::peerSuggestedNewGroup, this, username, newgroup, grouppass, ispublic, otherpeers);
                }
            }
        }
        else if (type == SONOBUS_MSGTYPE_BLOCKEDINFO) {
            // received from the other side when they have blocked/unblocked us
            // args: s:username  b:blocked

            auto it = message.ArgumentsBegin();
            auto username = String(CharPointer_UTF8((it++)->AsString()));
            auto blocked = (it++)->AsBool();

            {
                const ScopedReadLock sl (mCoreLock);

                // find remote peer
                RemotePeer * peer = findRemotePeer(endpoint, -1);
                if (!peer) {
                    DBG("Could not find peer recv blockinfo for endpoint: " << endpoint->ipaddr);
                }
                else {
                    peer->blockedUs = blocked;
                    DBG("Remote peer " << username << " set blocked = " << (int) blocked);
                    
                    if (blocked) {
                        peer->sendActive = false;
                        peer->oursource->stop();
                    }
                }
            }
            
            clientListeners.call(&SonobusAudioProcessor::ClientListener::peerBlockedInfoChanged, this, username, blocked);
        }
        else if (type == SONOBUS_MSGTYPE_SESSIONMODE) {
            // args: i:mode (0 = LowLatency, 1 = Chat)
            auto it = message.ArgumentsBegin();
            int32_t modeVal = (it++)->AsInt32();

            if (!isAddressBlocked(endpoint->ipaddr)) {
                // Never rebroadcast received mode changes; prevents broadcast storms / loops.
                setSessionMode(RoomSessionMode::modeFromInt(modeVal), false);
            }
        }
        else if (type == SONOBUS_MSGTYPE_ROOMTITLE) {
            // args: s:title (empty string resets to default room code title)
            auto it = message.ArgumentsBegin();
            const char* rawTitle = (it++)->AsString();

            if (!isAddressBlocked(endpoint->ipaddr) && rawTitle != nullptr) {
                setRoomTitle(String::fromUTF8(rawTitle), false);
            }
        }
        return true;
    } catch (const osc::Exception& e){
        DBG("exception in handleOtherMessage: " << e.what());
    }
    return false;
}


bool SonobusAudioProcessor::sendChatEvent(const SBChatEvent & event)
{
    // /sb/chat s:groupname s:from s:targets s:tags s:message

    // if peerindex < 0 - send to all peers
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_CHAT)
        << event.group.toRawUTF8()
        << event.from.toRawUTF8()
        << event.targets.toRawUTF8()
        << event.tags.toRawUTF8()
        << event.message.toRawUTF8()
        << osc::EndMessage;

    }
    catch (const osc::Exception& e){
        DBG("exception in chat message constructions: " << e.what());
        return false;
    }

    StringArray targetnames = StringArray::fromTokens(event.targets, "|", "");


    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);

        if (!targetnames.isEmpty() && !targetnames.contains(peer->userName))
            continue;

        DBG("Sending chat message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());

    }

    return true;
}


void SonobusAudioProcessor::handleLatInfo(const juce::var & infolist)
{
    const ScopedLock sl (mLatInfoLock);

    // received a latinfo list from elsewhere, add it to our list
    // todo remove any duplicates

    if (!infolist.isArray()) return;

    for (int i=0; i < infolist.size(); ++i) {
        auto infodata = infolist[i];

        LatInfo latinfo;
        latinfo.sourceName = infodata.getProperty("srcname", "");
        latinfo.destName = infodata.getProperty("destname", "");
        latinfo.latencyMs = infodata.getProperty("latms", 0.0f);

        if (latinfo.sourceName.isNotEmpty() && latinfo.destName.isNotEmpty()) {
            mLatInfoList.add(latinfo);
        }

        DBG("latinfo: srcname: " << latinfo.sourceName << "  dest: " << latinfo.destName << "  latms: " << latinfo.latencyMs);
    }
}


juce::var SonobusAudioProcessor::getAllLatInfo()
{
    juce::var infolist;

    const ScopedReadLock sl (mCoreLock);

    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);
        if (!peer) continue;
        DynamicObject::Ptr item = new DynamicObject(); // this will delete itself
        LatencyInfo latinfo;
        getRemotePeerLatencyInfo(i, latinfo);

        item->setProperty("srcname", peer->userName);
        item->setProperty("destname", getCurrentUsername());
        item->setProperty("latms", latinfo.incomingMs);

        infolist.append(item.get());
    }

    return infolist;
}


void SonobusAudioProcessor::sendBlockedInfoMessage(EndpointState *endpoint, bool blocked)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream outmsg(buf, sizeof(buf));

    try {

        outmsg << osc::BeginMessage(SONOBUS_FULLMSG_BLOCKEDINFO)
        << getCurrentUsername().toRawUTF8()
        << blocked
        << osc::EndMessage;

    }
    catch (const osc::Exception& e){
        DBG("exception in blockedinfo message constructions: " << e.what());
        return;
    }
    
    endpoint_send(endpoint, outmsg.Data(), (int) outmsg.Size());
}


void SonobusAudioProcessor::sendReqLatInfoToAll()
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_REQLATINFO)
        << osc::EndMessage;

    }
    catch (const osc::Exception& e){
        DBG("exception in reqlat message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);

        DBG("Sending reqlat message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());
    }
}


void SonobusAudioProcessor::sendLatencyMatchToAll(float latency)
{
    // suggest to all that they should adjust all receiving latencies to be this value

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_SUGGESTLAT)
        << getCurrentUsername().toRawUTF8()
        << latency
        << osc::EndMessage;

    }
    catch (const osc::Exception& e){
        DBG("exception in suggestlat message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);

        DBG("Sending suggestlat: " << latency << " message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());
    }

}


void SonobusAudioProcessor::beginLatencyMatchProcedure()
{
    {
        const ScopedLock sl (mLatInfoLock);
        mLatInfoList.clearQuick();

        // add our own info
        handleLatInfo(getAllLatInfo());
    }

    sendReqLatInfoToAll();
}


bool SonobusAudioProcessor::isLatencyMatchProcedureReady()
{
    // we expect an entry for every directional path in the mesh
    const ScopedLock sl (mLatInfoLock);
    int totpeers = mRemotePeers.size() + 1;
    int predictedSize =  (totpeers*(totpeers - 1));

    return mLatInfoList.size() >= predictedSize;
}


void SonobusAudioProcessor::getLatencyInfoList(Array<LatInfo> & retlist)
{
    const ScopedLock sl (mLatInfoLock);
    retlist.addArray(mLatInfoList);
}


void SonobusAudioProcessor::commitLatencyMatch(float latency)
{
    // Adjust the jitter buffer for each peer with extra values to pad up to the requested latency

    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);

        const auto basebuftimeMs = jmax(getMinimumRemotePeerBufferTime(),
                                      peer->netBufAutoBaseline > 0.0f ? peer->netBufAutoBaseline : peer->buffertimeMs);
        const auto baseline = estimateIncomingLatencyMs(*peer, basebuftimeMs);

        if (baseline < latency) {
            // we can add some padding
            auto padms =  (latency - baseline);
            auto newbuftime = basebuftimeMs + padms;
            DBG("Adding " << padms << " ms of padding for peer: " << i);
            setRemotePeerBufferTime(i, newbuftime);
            // now set the auto baseline
        }
        peer->latencyMatched = true;
        peer->updatePlayoutDrain();

    }
}


void SonobusAudioProcessor::suggestNewGroupToPeers(const String & group, const String & groupPass, const StringArray & peernames, bool ispublic)
{
    // suggest to other peers to join a new group

    // send our info to this remote peer
    DynamicObject::Ptr info = new DynamicObject(); // this will delete itself

    info->setProperty("user", getCurrentUsername());
    info->setProperty("group", group);
    info->setProperty("group_pass", groupPass);
    info->setProperty("public", ispublic);

    info->setProperty("others", peernames);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));


    String jsonstr = JSON::toString(info.get(), true, 6);

    if (jsonstr.getNumBytesAsUTF8() > AOO_MAXPACKETSIZE - 100) {
        DBG("Info too big for packet!");
        return;
    }

    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_SUGGEST_GROUP)
        << osc::Blob(jsonstr.toRawUTF8(), (int) jsonstr.getNumBytesAsUTF8())
        << osc::EndMessage;
    }
    catch (const osc::Exception& e){
        DBG("exception in suggest group message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);
        if (peernames.contains(peer->userName)) {
            DBG("Sending invite to new group: " << group << " message to " << i);
            this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());
        }
    }

}


void SonobusAudioProcessor::handleRemotePeerInfoUpdate(RemotePeer * peer, const juce::var & infodata)
{
    peer->supportsSharedReverb = (bool)infodata.getProperty("sharedReverb", false);
    // core read lock already held

    // infodata should contain useful info

    DBG("peerinfo: Handle remote peerinfo update ");

    bool nicknameChanged = false;
    if (peer->userName.isEmpty() && infodata.hasProperty("nickname")) {
        const auto nickname = infodata.getProperty("nickname", "").toString().substring(0, AooServerConnectionInfo::maxNicknameLength);
        const ScopedLock lock (peer->advertisedNicknameLock);
        nicknameChanged = peer->advertisedNickname != nickname;
        peer->advertisedNickname = nickname;
    }
    if (infodata.hasProperty("jitbuf")) {
        float jitbufms = infodata.getProperty("jitbuf", 0.0f);
        DBG("peerinfo: Got remote jitter buffer: " << jitbufms);
        peer->remoteJitterBufMs = jitbufms;
    }
    if (infodata.hasProperty("inlat")) {
        float latms = infodata.getProperty("inlat", 0.0f);
        DBG("peerinfo: Got remote input latency: " << latms);
        peer->remoteInLatMs = latms;
    }
    if (infodata.hasProperty("outlat")) {
        float latms = infodata.getProperty("outlat", 0.0f);
        DBG("peerinfo: Got remote input latency: " << latms);
        peer->remoteOutLatMs = latms;
    }
    if (infodata.hasProperty("nettype")) {
        int nettype = infodata.getProperty("nettype", (int) RemoteNetTypeUnknown);
        DBG("peerinfo: Got remote net type: " << nettype);
        peer->remoteNetType = nettype;
    }
    if (infodata.hasProperty("rec")) {
        bool isrec = infodata.getProperty("rec", false);
        DBG("peerinfo: Got remote recording: " << (int)isrec);
        peer->remoteIsRecording = isrec;
    }

    peer->hasRemoteInfo = true;
    if (nicknameChanged)
        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "nickname");

}


void SonobusAudioProcessor::sendRemotePeerInfoUpdate(int index, RemotePeer * topeer)
{
    // send our info to this remote peer
    DynamicObject::Ptr info = new DynamicObject(); // this will delete itself

    const auto blockMs = 1e3 * currSamplesPerBlock / getSampleRate();
    info->setProperty("inlat", blockMs + deviceInputLatencyMs.get());
    info->setProperty("outlat", blockMs + deviceOutputLatencyMs.get());
    info->setProperty("nickname", getCurrentUsername().substring(0, AooServerConnectionInfo::maxNicknameLength));
    info->setProperty("rec", isRecordingToFile());
    info->setProperty("sharedReverb", true);

    // nettype TODO

    char buf[AOO_MAXPACKETSIZE];

    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);
        if (topeer && topeer != peer) continue;
        if (index >= 0 && index != i) continue;

        osc::OutboundPacketStream msg(buf, sizeof(buf));

        auto buftimeMs = jmax((double)peer->buffertimeMs, 1e3 * currSamplesPerBlock / getSampleRate());
        info->setProperty("jitbuf", buftimeMs);

        String jsonstr = JSON::toString(info.get(), true, 6);

        if (jsonstr.getNumBytesAsUTF8() > AOO_MAXPACKETSIZE - 100) {
            DBG("Info too big for packet!");
            return;
        }

        try {
            msg << osc::BeginMessage(SONOBUS_FULLMSG_PEERINFO)
            << osc::Blob(jsonstr.toRawUTF8(), (int) jsonstr.getNumBytesAsUTF8())
            << osc::EndMessage;
        }
        catch (const osc::Exception& e){
            DBG("exception in PEERINFO message constructions: " << e.what());
            continue;
        }

        DBG("Sending peerinfo message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());

        // SonoRoom: keep late joiners in sync with the current Chat session mode and custom room title.
        if (getSessionMode() == RoomSessionMode::Mode::Chat)
            sendSessionModeToPeer(peer, RoomSessionMode::Mode::Chat);
        const auto currentRoomTitle = getRoomTitle();
        if (currentRoomTitle.isNotEmpty())
            sendRoomTitleToPeer(peer, currentRoomTitle);

        if (index == i || topeer == peer) break;
    }

}


int32_t SonobusAudioProcessor::sendPeerMessage(RemotePeer * peer, const char *msg, int32_t n)
{
    return endpoint_send(peer->endpoint, msg, n);
}


void SonobusAudioProcessor::notifySendThread()
{
    mNeedSendSentinel += 1;
    mSendWaitable.signal();
}


void SonobusAudioProcessor::doSendData()
{
    // just try to send for everybody
    const ScopedReadLock sl (mCoreLock);        

    // send stuff until there is nothing left to send
    
    int32_t didsomething = 1;

    auto nowtimems = Time::getMillisecondCounterHiRes();
    const bool hostingNow = sharedReverbHosting.load(std::memory_order_acquire);
    const bool sendSharedReverb = hostingNow && !isSharedReverbSendMuted() && !isSharedReverbBypassed();
    if (sendSharedReverb != sharedReverbSourceRunning) {
        if (sendSharedReverb)
            sharedReverbSource->start();
        else
            sharedReverbSource->stop();
        sharedReverbSourceRunning = sendSharedReverb;
    }
    updateSharedReverbDestinations();

    while (didsomething) {
        //mAooSource->send();
        didsomething = 0;
        
        didsomething |= mAooDummySource->send();
        if (sendSharedReverb && !isSharedReverbSendMuted() && !isSharedReverbBypassed())
            didsomething |= sharedReverbSource->send();
        
        if (mAooClient) {
            mAooClient->send();
        }
        
        for (auto & remote : mRemotePeers) {
            if (!hostingNow && remote->groupName == sharedReverbRoom
                && sharedReverbHost.isNotEmpty() && remote->userName == sharedReverbHost)
                didsomething |= remote->sharedWetSink->send();
            if (remote->oursource) {
                didsomething |= remote->oursource->send();
                
                if (didsomething) {
                    remote->dataPacketsSent += 1;
                }
            }
            if (remote->oursink) {
                didsomething |= remote->oursink->send();
            }

            if (remote->latencysource) {
                didsomething |= remote->latencysource->send();
                didsomething |= remote->latencysink->send();
                didsomething |= remote->echosource->send();
                didsomething |= remote->echosink->send();
            }

            if ( nowtimems > (remote->lastSendPingTimeMs + PEER_PING_INTERVAL_MS) ) {
                sendPingEvent(remote);
                remote->lastSendPingTimeMs = nowtimems;
                if (!remote->haveSentFirstPeerInfo) {
                    sendRemotePeerInfoUpdate(-1, remote);
                    remote->haveSentFirstPeerInfo = true;
                }
            }
            const auto lastAck = remote->lastPingAckMs.load();
            const bool staleAck = lastAck > 0 && nowtimems - lastAck > 10000.0;
            const bool droppedInitialInvite = !remote->connected && remote->remoteSourceId == AOO_ID_NONE
                && remote->groupName.isNotEmpty() && !remote->awaitingRoomRoster
                && remote->resetDroptime > 0.0 && nowtimems - remote->resetDroptime > 3000.0;
            if (remote->groupName.isNotEmpty() && !remote->awaitingRoomRoster
                && (staleAck || droppedInitialInvite)) {
                if (nowtimems >= remote->nextPeerRetryMs) {
                    if (remote->recvAllow)
                        remote->oursink->invite_source(remote->endpoint, 0, endpoint_send);
                    remote->nextPeerRetryMs = nowtimems + remote->peerRetryDelayMs;
                    remote->peerRetryDelayMs = jmin(30000.0, remote->peerRetryDelayMs * 2);
                }
            } else {
                remote->nextPeerRetryMs = 0.0;
                remote->peerRetryDelayMs = 1000.0;
            }
        }
    }

    if (mNeedsSampleSetup.compareAndSetBool(false, true)) {
        DBG("Doing sample setup for all");
        setupSourceFormatsForAll();

        sendRemotePeerInfoUpdate(-1); // send to all

    }


}


struct ProcessorIdPair
{
    ProcessorIdPair(SonobusAudioProcessor *proc, int32_t id_) : processor(proc), id(id_) {}
    SonobusAudioProcessor * processor;
    int32_t id;
};


static int32_t gHandleSourceEvents(void * user, const aoo_event ** events, int32_t n)
{
    ProcessorIdPair * pp = static_cast<ProcessorIdPair*> (user);
    return pp->processor->handleSourceEvents(events, n, pp->id);    
}


static int32_t gHandleSinkEvents(void * user, const aoo_event ** events, int32_t n)
{
    ProcessorIdPair * pp = static_cast<ProcessorIdPair*> (user);
    return pp->processor->handleSinkEvents(events, n, pp->id);
}


static int32_t gHandleServerEvents(void * user, const aoo_event ** events, int32_t n)
{
    ProcessorIdPair * pp = static_cast<ProcessorIdPair*> (user);
    return pp->processor->handleServerEvents(events, n);
}


static int32_t gHandleClientEvents(void * user, const aoo_event ** events, int32_t n)
{
    ProcessorIdPair * pp = static_cast<ProcessorIdPair*> (user);
    return pp->processor->handleClientEvents(events, n);
}


void SonobusAudioProcessor::handleEvents()
{
    int32_t dummy = 0;
    {
        const ScopedReadLock sl (mCoreLock);
        if (mAooServer) {
            ProcessorIdPair pp(this, dummy);
            mAooServer->handle_events(gHandleServerEvents, &pp);
        }
    }

    if (mAooClient && mAooClient->events_available()) {
        ProcessorIdPair pp(this, dummy);
        mAooClient->handle_events(gHandleClientEvents, &pp);
    }

    if (mAooDummySource->events_available() > 0) {
        const ScopedWriteLock sl (mCoreLock);
        mAooDummySource->get_id(dummy);
        ProcessorIdPair pp(this, dummy);
        mAooDummySource->handle_events(gHandleSourceEvents, &pp);
    }

    const ScopedReadLock sl (mCoreLock);
    for (auto & remote : mRemotePeers) {
        if (remote->oursource) {
            remote->oursource->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->oursource->handle_events(gHandleSourceEvents, &pp);
        }
        if (remote->oursink) {
            remote->oursink->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->oursink->handle_events(gHandleSinkEvents, &pp);
        }

        
        if (remote->latencysink) {
            remote->latencysink->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->latencysink->handle_events(gHandleSinkEvents, &pp);
        }
        if (remote->echosink) {
            remote->echosink->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->echosink->handle_events(gHandleSinkEvents, &pp);
        }
         
        if (remote->latencysource) {
            remote->latencysource->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->latencysource->handle_events(gHandleSourceEvents, &pp);
        }
        if (remote->echosource) {
            remote->echosource->get_id(dummy);
            ProcessorIdPair pp(this, dummy);
            remote->echosource->handle_events(gHandleSourceEvents, &pp);
        }

    }

    // recover stuck receive inserts (lost format events, stale playback state)
    resyncReceiveInserts();

}


void SonobusAudioProcessor::sendPingEvent(RemotePeer * peer)
{

    auto tt = aoo_osctime_get();

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream outmsg(buf, sizeof(buf));

    try {
        outmsg << osc::BeginMessage(SONOBUS_FULLMSG_PING)
        << osc::TimeTag(tt)
        << osc::EndMessage;
    }
    catch (const osc::Exception& e){
        DBG("exception in ping message construction: " << e.what());
        return;
    }

    sendPeerMessage(peer, outmsg.Data(), (int32_t) outmsg.Size());

    DBG("Sent ping to peer: " << peer->endpoint->ipaddr);
}


void SonobusAudioProcessor::handlePingEvent(EndpointState * endpoint, uint64_t tt1, uint64_t tt2, uint64_t tt3)
{
    double diff1 = aoo_osctime_duration(tt1, tt2) * 1000.0;
    double diff2 = aoo_osctime_duration(tt2, tt3) * 1000.0;
    double rtt = aoo_osctime_duration(tt1, tt3) * 1000.0;

    const ScopedReadLock sl (mCoreLock);

    auto * peer = findRemotePeer(endpoint, -1);
    if (!peer) return;

    peer->lastPingAckMs = Time::getMillisecondCounterHiRes();
    // smooth it
    peer->pingTime = rtt; // * 0.5;
    if (rtt < 600.0 ) {
        peer->smoothPingTime.Z *= 0.5f;
        peer->smoothPingTime.push(peer->pingTime);
    }

    DBG("ping recvd from " << peer->endpoint->ipaddr << ":" << peer->endpoint->port << " -- " << diff1 << " " << diff2 << " " <<  rtt << " smooth: " << peer->smoothPingTime.xbar << " stdev: " <<peer->smoothPingTime.s2xx);


    if (!peer->hasRealLatency) {
        peer->totalEstLatency =  peer->smoothPingTime.xbar + 2*peer->buffertimeMs + (1e3*currSamplesPerBlock/getSampleRate());
    }

    peer->gotNewStylePing = true;
}


void SonobusAudioProcessor::setRemoteSendSink(RemotePeer& peer, EndpointState* endpoint, int32_t id, int32_t flags)
{
    if (peer.remoteSinkId != AOO_ID_NONE && peer.remoteSinkId != id)
        peer.oursource->remove_sink(endpoint, peer.remoteSinkId);
    peer.remoteSinkId = id;
    peer.oursource->add_sink(endpoint, id, endpoint_send);
    peer.oursource->set_sinkoption(endpoint, id, aoo_opt_protocol_flags, &flags, sizeof(flags));
    peer.sharedReverbSinkReady = id >= 0 && id < sharedWetSinkOffset;
}


void SonobusAudioProcessor::detachRemoteReceiveSource(RemotePeer& peer, EndpointState* endpoint, int32_t id)
{
    if (peer.oursink && id != AOO_ID_NONE) {
        peer.oursink->uninvite_source(endpoint, id, endpoint_send);
        peer.oursink->detach_source(endpoint, id);
    }
}


int32_t SonobusAudioProcessor::handleSourceEvents(const aoo_event ** events, int32_t n, int32_t sourceId)
{
    for (int i = 0; i < n; ++i){
        switch (events[i]->type){
        case AOO_PING_EVENT:
        {
            aoo_ping_event *e = (aoo_ping_event *)events[i];
            double diff1 = aoo_osctime_duration(e->tt1, e->tt2) * 1000.0;
            double diff2 = aoo_osctime_duration(e->tt2, e->tt3) * 1000.0;
            double rtt = aoo_osctime_duration(e->tt1, e->tt3) * 1000.0;

            EndpointState * es = (EndpointState *)e->endpoint;
            
            RemotePeer * peer = findRemotePeer(es, sourceId);
            if (peer && !peer->gotNewStylePing) {
                const ScopedReadLock sl (mCoreLock);        

                // smooth it
                peer->pingTime = rtt; // * 0.5;
                if (rtt < 600.0 ) {
                    peer->smoothPingTime.Z *= 0.5f;
                    peer->smoothPingTime.push(peer->pingTime);
                }

                DBG("ping to source " << sourceId << " recvd from " <<  es->ipaddr << ":" << es->port << " -- " << diff1 << " " << diff2 << " " <<  rtt << " smooth: " << peer->smoothPingTime.xbar << " stdev: " <<peer->smoothPingTime.s2xx);
                
                
                if (!peer->hasRealLatency) {
                    peer->totalEstLatency =  peer->smoothPingTime.xbar + 2*peer->buffertimeMs + (1e3*currSamplesPerBlock/getSampleRate());
                }
            }
            break;
        }
        case AOO_INVITE_EVENT:
        {
            aoo_sink_event *e = (aoo_sink_event *)events[i];

            // accepts invites
            if (true){
                EndpointState * es = (EndpointState *)e->endpoint;
                // handle dummy source specially
                
                int32_t dummyid;
                
                if (mAooDummySource->get_id(dummyid) && dummyid == sourceId) {
                    // dummy source is special, and creates a remote peer

                    RemotePeer * peer = findRemotePeerByRemoteSinkId(es, e->id);
                    if (peer) {
                        // we already have a peer for this, interesting
                        DBG("Already had remote peer for " <<   es->ipaddr << ":" << es->port << "  ourId: " << peer->ourId);
                    } else if (!mIsConnectedToServer && !isRetryingServerConnection()) {
                        peer = doAddRemotePeerIfNecessary(es);
                    }
                    else {
                        // connected to server, don't just respond to anyone
                        peer = findRemotePeer(es, -1);
                        if (!peer) {
                            DBG("Not reacting to invite from a peer not known in the group");
                            break;
                        }

                        DBG("Got invite from peer in the group");
                    }

                    const ScopedReadLock sl (mCoreLock);        

                    setRemoteSendSink(*peer, es, e->id, e->flags);

                    if (peer->sendAllow) {
                        peer->oursource->start();
                        peer->sendActive = true;
                    } else {
                        peer->oursource->stop();
                        peer->sendActive = false;
                    }
                    
                    DBG("Was invited by remote peer " <<  es->ipaddr << ":" << es->port << " sourceId: " << peer->remoteSinkId << "  ourId: " <<  peer->ourId);

                    // now try to invite them back at their port , with the same ID, they 
                    // should have a source waiting for us with the same id

                    DBG("Inviting them back to our sink");
                    if (peer->remoteSourceId != AOO_ID_NONE && peer->remoteSourceId != e->id)
                        detachRemoteReceiveSource(*peer, es, peer->remoteSourceId);
                    peer->remoteSourceId = peer->remoteSinkId;
                    peer->oursink->invite_source(es, peer->remoteSourceId, endpoint_send);

                    // now remove dummy handshake one
                    mAooDummySource->remove_sink(es, dummyid);
                    
                }
                else {
                    // invited 
                    DBG("Invite received to our source: " << sourceId << " from " << es->ipaddr << ":" << es->port << "  " << e->id);

                    RemotePeer * peer = findRemotePeer(es, sourceId);
                    if (peer) {
                        
                        setRemoteSendSink(*peer, es, e->id, e->flags);
                        
                        if (peer->sendAllow) {
                            peer->oursource->start();
                            
                            peer->sendActive = true;
                            DBG("Starting to send, we allow it");
                        } else {
                            peer->sendActive = false;
                            peer->oursource->stop();
                        }
                        
                        peer->connected = true;

                        updateRemotePeerUserFormat(-1, peer);
                        sendRemotePeerInfoUpdate(-1, peer);

                        DBG("Finishing peer connection for " << es->ipaddr << ":" << es->port  << "  " << peer->remoteSinkId);
                        
                    }
                    else {
                        // find by echo id
                        if (auto * echopeer = findRemotePeerByEchoId(es, sourceId)) {
                            echopeer->echosource->add_sink(es, e->id, endpoint_send);                            
                            echopeer->echosource->start();
                            DBG("Invite to echo source adding sink " << e->id);
                        }
                        else if (auto * latpeer = findRemotePeerByLatencyId(es, sourceId)) {
                            echopeer->latencysource->add_sink(es, e->id, endpoint_send);                                                        
                            echopeer->latencysource->start();
                            DBG("Invite to our latency source adding sink " << e->id);
                        }
                        else {
                            // not one of our sources 
                            DBG("No source " << sourceId << " invited, how is this possible?");
                        }

                    }
                }
                
            } else {
                DBG("Invite received");
            }

            break;
        }
        case AOO_UNINVITE_EVENT:
        {
            aoo_sink_event *e = (aoo_sink_event *)events[i];

            // accepts uninvites
            if (true){
                EndpointState * es = (EndpointState *)e->endpoint;
                RemotePeer * peer = findRemotePeer(es, sourceId);
                
                if (peer && peer->remoteSinkId == e->id) {
                    {
                        const ScopedReadLock sl (mCoreLock);
                        peer->oursource->remove_sink(es, e->id);
                        peer->sharedReverbSinkReady = false;
                        peer->sendActive = false;
                        peer->dataPacketsSent = 0;

                        if (!peer->recvActive) {
                            peer->connected = false;
                        }
                    }
                    
                    DBG("Uninvited, removed remote peer " << es->ipaddr << ":" << es->port);
                    
                }
                else if (auto * echopeer = findRemotePeerByEchoId(es, sourceId)) {
                    echopeer->echosource->remove_sink(es, e->id);                            
                    echopeer->echosource->stop();
                    DBG("UnInvite to echo source adding sink " << e->id);
                }
                else if (auto * latpeer = findRemotePeerByLatencyId(es, sourceId)) {
                    echopeer->latencysource->remove_sink(es, e->id);
                    echopeer->latencysource->stop();
                    DBG("UnInvite to latency source adding sink " << e->id);
                }

                else {
                    DBG("Uninvite received to unknown");
                }

            } else {
                DBG("Uninvite received");
            }

            break;
        }
        case AOO_CHANGECODEC_EVENT:
        {
            aoo_source_event *e = (aoo_source_event *)events[i];
            DBG("Change codec received from sink " << e->id);
            
            EndpointState * es = (EndpointState *)e->endpoint;
            RemotePeer * peer = findRemotePeerByRemoteSinkId(es, e->id);
            
            if (peer && !automaticSafeCodec.get()) {
                // now we need to set our latency and echo source to match our main source's format
                aoo_format_storage fmt;
                if (peer->oursource->get_format(fmt) > 0) {
                    peer->latencysource->set_format(fmt.header);
                    peer->echosource->set_format(fmt.header);

                    AudioCodecFormatCodec codec = String(fmt.header.codec) == AOO_CODEC_OPUS ? CodecOpus : CodecPCM;
                    if (codec == CodecOpus) {
                        aoo_format_opus *ofmt = (aoo_format_opus *)&fmt;
                        int retindex = findFormatIndex(codec, ofmt->bitrate / ofmt->header.nchannels, 0);
                        if (retindex >= 0) {
                            peer->formatIndex = retindex; // new sending format index
                        }
                    }
                    else if (codec == CodecPCM) {
                        aoo_format_pcm *pfmt = (aoo_format_pcm *)&fmt;
                        int bdepth = pfmt->bitdepth == AOO_PCM_FLOAT32 ? 4 : pfmt->bitdepth == AOO_PCM_INT24 ? 3 : pfmt->bitdepth == AOO_PCM_FLOAT64 ? 8 : 2;
                        int retindex = findFormatIndex(codec, 0, bdepth);
                        if (retindex >= 0) {
                            peer->formatIndex = retindex; // new sending format index
                        }                        
                    }
                }
                

            }
        }
        default:
            break;
        }
    }
    return 1;

}


// Applies a peer's incoming audio format to its sink state. Called from the
// AOO format event handler and from the periodic receive-insert resync
// watchdog. Expects mCoreLock to be at least read-held by the caller.
void SonobusAudioProcessor::applySourceSinkFormat(RemotePeer * peer, void * sourceEndpoint, int32_t sourceId,
                                                  aoo_format_storage & f)
{
    const ScopedWriteLock sinkLock(peer->sinkLock);
    peer->recvMeterSource.resize(jmin(MAX_PANNERS, f.header.nchannels), meterRmsWindow);

    // check for layout
    bool gotuserformat = false;
    char userfmtdata[1024];
    int32_t retsize = peer->oursink->get_sourceoption(sourceEndpoint, sourceId, aoo_opt_userformat, userfmtdata, sizeof(userfmtdata));
    if (retsize > 0) {
        ValueTree tree = ValueTree::readFromData (userfmtdata, retsize);

        if (tree.isValid()) {
            applyLayoutFormatToPeer(peer, tree);
            gotuserformat = true;
        }
        else {
            DBG("Error parsing userformat");
        }
    }
    else {
        DBG("No userformat: " << retsize);
    }

    const int newRecvChannels = std::min(MAX_PANNERS, f.header.nchannels);
    if (peer->recvChannels != newRecvChannels) {

        {
            peer->recvChannels = newRecvChannels;
            peer->workBufferReady.store(false, std::memory_order_relaxed);
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);

            // set up this sink with new channel count

            int sinkchan = std::max(getMainBusNumOutputChannels(), peer->recvChannels);

            const int blockSize = currSamplesPerBlock;
            peer->prepareWorkBuffer(sinkchan, blockSize);
            peer->oursink->setup(getSampleRate(), blockSize, sinkchan);
        }

        // for now if > 2, all on own changroup (by default)

        if (!gotuserformat && !peer->recvdChanLayout) {
            if (peer->recvChannels > 2) {
                if (!peer->modifiedChanGroups) {
                    for (int cgi=0; cgi < peer->recvChannels; ++cgi) {
                        peer->chanGroups[cgi].params.chanStartIndex = cgi;
                        peer->chanGroups[cgi].params.numChannels = 1;
                    }
                    peer->numChanGroups = peer->recvChannels;
                }
            }
            else {
                peer->chanGroups[0].params.numChannels = peer->recvChannels;
                peer->numChanGroups = 1;

                if (peer->recvChannels == 1) {
                    peer->viewExpanded = false;
                }
            }
        }

        if (peer->recvChannels == 1) {
            peer->viewExpanded = false;
        }
    }
    else {
        // channel count unchanged, but the insert may have missed the earlier
        // event (or been rebuilt) - keep it in sync regardless.
        if (peer->receiveInsert->getReceiveChannels() != peer->recvChannels)
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);
    }


    AudioCodecFormatCodec codec = String(f.header.codec) == AOO_CODEC_OPUS ? CodecOpus : CodecPCM;
    if (codec == CodecOpus) {
        aoo_format_opus *fmt = (aoo_format_opus *)&f;
        peer->recvFormat = AudioCodecFormatInfo(fmt->bitrate/fmt->header.nchannels, fmt->complexity, fmt->signal_type);
        //peer->recvFormatIndex = findFormatIndex(codec, fmt->bitrate / fmt->header.nchannels, 0);
    } else {
        aoo_format_pcm *fmt = (aoo_format_pcm *)&f;
        int bitdepth = fmt->bitdepth == AOO_PCM_INT16 ? 2 : fmt->bitdepth == AOO_PCM_INT24  ? 3  : fmt->bitdepth == AOO_PCM_FLOAT32 ? 4 : fmt->bitdepth == AOO_PCM_FLOAT64  ? 8 : 2;
        peer->recvFormat = AudioCodecFormatInfo(bitdepth);
        //peer->recvFormatIndex = findFormatIndex(codec, 0, fmt->bitdepth);
    }

    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "format");
}


// Periodic receive-insert resync watchdog, run on the event thread (never the
// audio thread). Recovers the cases where the insert chain stays unusable:
//  - playback state missing/stale (device restart, peer connected before the
//    device was configured, release() racing a reconnect)
//  - format event lost for a peer that never streams (muted) or whose initial
//    format answer UDP packet was dropped: the sink re-requests format only
//    once, so without this it would wait forever. Pulls the format directly,
//    and if the sink never got one, resets the invite handshake (throttled)
//    so a fresh format request goes out.
void SonobusAudioProcessor::resyncReceiveInserts()
{
    const double rate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    const double nowMs = Time::getMillisecondCounterHiRes();
    for (auto* peer : mRemotePeers) {
        if (!peer->oursink || !peer->receiveInsert)
            continue;

        // 1. playback state repair. Only when rate/blockSize actually
        // diverge - otherwise a stopped device would make this fight with
        // releaseResources() and re-prepare plugins forever.
        if (rate > 0 && blockSize > 0) {
            const auto playback = peer->receiveInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                peer->receiveInsert->prepare(rate, blockSize);
        }

        if (peer->remoteSourceId == AOO_ID_NONE)
            continue;

        // 2. channel count desync (shouldn't normally happen, cheap to check)
        if (peer->recvChannels > 0 && peer->receiveInsert->getReceiveChannels() != peer->recvChannels)
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);

        // 3. format never arrived: try pulling it, else re-handshake throttled
        if (peer->recvChannels == 0 && peer->recvAllow) {
            aoo_format_storage f;
            if (peer->oursink->get_source_format(peer->endpoint, peer->remoteSourceId, f) > 0) {
                DBG("Resync: pulling missed source format from " << peer->endpoint->ipaddr << ":" << peer->endpoint->port
                    << " channels: " << f.header.nchannels);
                applySourceSinkFormat(peer, peer->endpoint, peer->remoteSourceId, f);
            }
            else if (nowMs - peer->lastFormatRetryMs > 3000.0) {
                peer->lastFormatRetryMs = nowMs;
                DBG("Resync: re-inviting source for missing format from " << peer->endpoint->ipaddr << ":" << peer->endpoint->port);
                peer->oursink->uninvite_source(peer->endpoint, peer->remoteSourceId, endpoint_send);
                peer->oursink->invite_source(peer->endpoint, peer->remoteSourceId, endpoint_send);
            }
        }
    }

    // Master insert chains share the same device-format repair as peer chains.
    if (masterInsert && masterInsert->getReceiveChannels() != 2)
        masterInsert->setReceiveChannels(2);
    if (masterPostInsert && masterPostInsert->getReceiveChannels() != 2)
        masterPostInsert->setReceiveChannels(2);
    if (rate > 0 && blockSize > 0) {
        if (masterInsert && masterInsert->isDeviceActive()) {
            const auto playback = masterInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                masterInsert->prepare(rate, blockSize);
        }
        if (masterPostInsert && masterPostInsert->isDeviceActive()) {
            const auto playback = masterPostInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                masterPostInsert->prepare(rate, blockSize);
        }
    }
}


int32_t SonobusAudioProcessor::handleSinkEvents(const aoo_event ** events, int32_t n, int32_t sinkId)
{
    for (int i = 0; i < n; ++i){
        switch (events[i]->type){
        case AOO_SOURCE_ADD_EVENT:
        {
            aoo_source_event *e = (aoo_source_event *)events[i];
            EndpointState * es = (EndpointState *)e->endpoint;

            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                // someone has added us, thus accepting our invitation
                int32_t dummyid;
                                            
                if (mAooDummySource->get_id(dummyid) && dummyid == e->id ) {
                    // ignoring dummy add
                    DBG("Got dummy handshake add from " << es->ipaddr << ":" << es->port);
                }
                else {
                    DBG("Added source " << es->ipaddr << ":" << es->port << "  " <<  e->id  << " to our " << sinkId);
                    if (peer->remoteSourceId != AOO_ID_NONE && peer->remoteSourceId != e->id)
                        detachRemoteReceiveSource(*peer, es, peer->remoteSourceId);
                    peer->remoteSourceId = e->id;
                    
                    detachRemoteReceiveSource(*peer, es, 0); // get rid of existing bogus one

                    if (peer->recvAllow) {
                        peer->oursink->invite_source(es, peer->remoteSourceId, endpoint_send);
                        //peer->recvActive = true;
                    } else {
                        DBG("we aren't accepting recv right now, politely decline it");
                        peer->oursink->uninvite_source(es, peer->remoteSourceId, endpoint_send);
                        peer->recvActive = false;                        
                    }
                    
                    peer->connected = true;
                    
                }
                
                // do invite here?
            }
            else {
                DBG("Added source to unknown " << e->id);
            }
            // add remote source
            //doAddRemoteSourceIfNecessary(es, e->id);


            break;
        }
        case AOO_SOURCE_FORMAT_EVENT:
        {
            aoo_source_event *e = (aoo_source_event *)events[i];
            EndpointState * es = (EndpointState *)e->endpoint;
            
            const ScopedReadLock sl (mCoreLock);        

            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                aoo_format_storage f;
                if (peer->oursink->get_source_format(e->endpoint, e->id, f) > 0) {
                    DBG("Got source format event from " << es->ipaddr << ":" << es->port << "  " <<  e->id  << "  channels: " << f.header.nchannels);
                    applySourceSinkFormat(peer, e->endpoint, e->id, f);
                }
            }
            else {
                DBG("format event to unknown " << e->id);

            }
            
            break;
        }
        case AOO_SOURCE_STATE_EVENT:
        {
            aoo_source_state_event *e = (aoo_source_state_event *)events[i];
            EndpointState * es = (EndpointState *)e->endpoint;

            DBG("Got source state event from " << es->ipaddr << ":" << es->port << " -- " << e->state);

            const ScopedReadLock sl (mCoreLock);        

            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->recvActive = peer->recvAllow && e->state > 0;
                if (!peer->recvActive && !peer->sendActive) {
                    peer->connected = false;
                } else {
                    peer->connected = true;                    
                }
            }
            
            //clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "state");
            
            break;
        }
        case AOO_BLOCK_LOST_EVENT:
        {
            aoo_block_lost_event *e = (aoo_block_lost_event *)events[i];

            EndpointState * es = (EndpointState *)e->endpoint;

            DBG("Got source block lost event from " << es->ipaddr << ":" << es->port << "   " << e->id << " -- " << e->count);

            const ScopedReadLock sl (mCoreLock);                    
            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->dataPacketsDropped += e->count;
                
                if (peer->autosizeBufferMode != AutoNetBufferModeOff) {
                    // see if our drop rate exceeds threshold, and increase buffersize if so
                    double nowtime = Time::getMillisecondCounterHiRes();
                    const float dropratethresh = peer->autosizeBufferMode == AutoNetBufferModeInitAuto ? 1.0f : mAutoresizeDropRateThresh;
                    const float adjustlimit = 0.5f; // don't adjust more often than once every 0.5 seconds

                    peer->lastDroptime = nowtime;
                    if (peer->lastDropRateSampleTime > 0) {
                        double deltatime = (nowtime - peer->lastDropRateSampleTime) * 1e-3;
                        if (deltatime > adjustlimit) {
                            const float droprate = (peer->dataPacketsDropped - peer->lastDropCount) / deltatime;
                            const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
                            const float adjms = 1000.0f * currSamplesPerBlock / getSampleRate();
                            const float floor = peer->autosizeBufferMode == AutoNetBufferModeAutoFull
                                ? RoomJitterTuning::jitterFloor(getMinimumRemotePeerBufferTime(), peer->smoothPingTime.s2xx, peer->fillRatio.xbar, sessionProfile.jitterFloorMaxAllowanceMs)
                                : getMinimumRemotePeerBufferTime();
                            const auto desired = peer->autosizeBufferMode == AutoNetBufferModeAutoFull
                                ? RoomJitterTuning::afterLoss(peer->buffertimeMs, adjms, floor, deltatime, droprate, dropratethresh, sessionProfile.jitterMaxAutoMs)
                                : (1.0f / deltatime > dropratethresh ? peer->buffertimeMs + adjms : peer->buffertimeMs);
                            if (desired > peer->buffertimeMs) {
                                peer->buffertimeMs = desired;
                                peer->totalEstLatency = peer->smoothPingTime.xbar + 2*peer->buffertimeMs + (1e3*currSamplesPerBlock/getSampleRate());
                                peer->oursink->set_buffersize(peer->buffertimeMs);
                                peer->echosink->set_buffersize(peer->buffertimeMs);
                                peer->latencysink->set_buffersize(peer->buffertimeMs);
                                peer->latencyDirty = true;
                                peer->fillRatioSlow.reset();
                                peer->fillRatio.reset();

                                DBG("AUTO-Increasing buffer time by " << adjms << " ms to " << (int)peer->buffertimeMs << " droprate: " << droprate);

                                if (peer->hasRealLatency) {
                                    peer->totalEstLatency = peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                                }

                                if (peer->autosizeBufferMode == AutoNetBufferModeAutoFull) {

                                    const float timesincedecrthresh = 2.0;
                                    if (peer->lastNetBufDecrTime > 0 && (nowtime - peer->lastNetBufDecrTime)*1e-3 < timesincedecrthresh ) {
                                        peer->netBufProbeCooldown = jmin(120.0, 2.0 * peer->netBufProbeCooldown);
                                    }
                                }

                                sendRemotePeerInfoUpdate(-1, peer); // send to this peer

                            }

                            peer->fastDropRate.push(droprate);

                            peer->lastDropRateSampleTime = nowtime;
                            peer->lastDropCount = peer->dataPacketsDropped;
                        }
                    }
                    else {
                        peer->lastDropRateSampleTime = nowtime;
                        peer->lastDropCount = peer->dataPacketsDropped;
                    }
                    

                    
                    //peer->lastNetBufDecrTime = 0; // reset auto-decr
                }
            }
            
            break;
        }
        case AOO_BLOCK_REORDERED_EVENT:
        {
            aoo_block_reordered_event *e = (aoo_block_reordered_event *)events[i];

            EndpointState * es = (EndpointState *)e->endpoint;

            DBG("Got source block reordered event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- " << e->count);

            break;
        }
        case AOO_BLOCK_RESENT_EVENT:
        {
            aoo_block_resent_event *e = (aoo_block_resent_event *)events[i];
            EndpointState * es = (EndpointState *)e->endpoint;

            DBG("Got source block resent event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- " << e->count);
            const ScopedReadLock sl (mCoreLock);                    
            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->dataPacketsResent += e->count;
            }

            break;
        }
        case AOO_BLOCK_GAP_EVENT:
        {
            aoo_block_gap_event *e = (aoo_block_gap_event *)events[i];

            EndpointState * es = (EndpointState *)e->endpoint;

            DBG("Got source block gap event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- " << e->count);

            break;
        }
        case AOO_PING_EVENT:
        {
            aoo_ping_event *e = (aoo_ping_event *)events[i];
            EndpointState * es = (EndpointState *)e->endpoint;


            double diff = aoo_osctime_duration(e->tt1, e->tt2) * 1000.0;
            DBG("Got source block ping event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- " << diff);


            RemotePeer * peer = findRemotePeer(es, sinkId);
            if (peer) {
                const ScopedReadLock sl (mCoreLock);

                double nowtime = Time::getMillisecondCounterHiRes();

                double deltadroptime = peer->lastDroptime > 0 ? (nowtime - peer->lastDroptime) * 1e-3 : (nowtime - peer->resetDroptime) * 1e-3;

                if (peer->autosizeBufferMode != AutoNetBufferModeOff) {
                    if (!peer->autoNetbufInitCompleted) {
                        const float nodropsthresh = 7.0;

                        if (deltadroptime > nodropsthresh) {
                            peer->autoNetbufInitCompleted = true;
                            peer->resetSafetyMuted = false;
                            DBG("Netbuf Initial auto time is done after no drops in " << nodropsthresh);

                            // clear drop count
                            peer->dataPacketsResent = 0;
                            peer->dataPacketsDropped = 0;
                            peer->lastDropCount = 0;
                            peer->resetDroptime = nowtime;
                            peer->fastDropRate.resetInitVal(0.0f);
                            //peer->lastDroptime = 0;
                        }

                    }

                }
                else {
                    // manual mode
                    peer->resetSafetyMuted = false;
                }


                const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
                const bool chatMode = sessionProfile.mode == RoomSessionMode::Mode::Chat;

                if (peer->autosizeBufferMode == AutoNetBufferModeAutoFull && !peer->latencyMatched) {
                    const float adjms = 1000.0f * currSamplesPerBlock / getSampleRate();
                    const auto floor = RoomJitterTuning::jitterFloor(
                        jmax(peer->netBufAutoBaseline, getMinimumRemotePeerBufferTime()), peer->smoothPingTime.s2xx, peer->fillRatio.xbar,
                        sessionProfile.jitterFloorMaxAllowanceMs);
                    const auto desired = RoomJitterTuning::probe(peer->buffertimeMs, adjms, floor, deltadroptime,
                        (nowtime - peer->lastNetBufDecrTime) * 1e-3, peer->netBufProbeCooldown, sessionProfile.enableAutoProbeDown);
                    if (desired != peer->buffertimeMs) {
                        if (desired < peer->buffertimeMs)
                            peer->lastNetBufDecrTime = nowtime;
                        peer->buffertimeMs = desired;
                        peer->totalEstLatency = peer->smoothPingTime.xbar + 2*peer->buffertimeMs + adjms;
                        peer->oursink->set_buffersize(peer->buffertimeMs);
                        peer->echosink->set_buffersize(peer->buffertimeMs);
                        peer->latencysink->set_buffersize(peer->buffertimeMs);
                        peer->latencyDirty = true;
                        peer->fillRatioSlow.reset();
                        peer->fillRatio.reset();
                        if (peer->hasRealLatency)
                            peer->totalEstLatency = peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                        sendRemotePeerInfoUpdate(-1, peer);
                    } else if (peer->lastNetBufDecrTime <= 0) {
                        peer->lastNetBufDecrTime = nowtime;
                    }

                }

                // SonoRoom: per-peer adaptive codec policy (auto PCM 16-bit on clean fast links, safe Opus 128/96 fallback)
                if (automaticSafeCodec.get()) {
                    const int rawFmt = getSafeCodecFormat(peer->formatIndex < 0 ? mDefaultAudioFormatIndex : peer->formatIndex);
                    const int currentFmt = chatMode
                        ? ((rawFmt == RoomCodecPolicy::kOpus96Index || rawFmt == RoomCodecPolicy::kOpus128Index) ? rawFmt : RoomCodecPolicy::kOpus128Index)
                        : rawFmt;
                    const double sinceFmtChange = peer->lastCodecChangeTime > 0.0
                        ? (nowtime - peer->lastCodecChangeTime) * 1e-3
                        : (nowtime - peer->resetDroptime) * 1e-3;
                    RoomCodecPolicy::Metrics metrics;
                    metrics.currentFormatIndex = currentFmt;
                    metrics.activePeerCount = mRemotePeers.size();
                    metrics.secondsSinceLastDrop = deltadroptime;
                    metrics.secondsSinceFormatChange = sinceFmtChange;
                    metrics.dropRatePerSec = peer->fastDropRate.xbar;
                    metrics.rttMs = peer->smoothPingTime.xbar;
                    metrics.rttStdDevMs = std::sqrt(std::max(0.0f, peer->smoothPingTime.s2xx));
                    metrics.automaticEnabled = true;
                    metrics.allowPcmUpgrade = sessionProfile.allowPcmUpgrade;
                    const int nextFmt = RoomCodecPolicy::recommendedFormat(metrics);
                    const bool acceptableInChat = !chatMode
                        || nextFmt == RoomCodecPolicy::kOpus96Index || nextFmt == RoomCodecPolicy::kOpus128Index;
                    if (nextFmt != currentFmt && acceptableInChat && isPositiveAndBelow(nextFmt, mAudioFormats.size())) {
                        peer->formatIndex = nextFmt;
                        peer->lastCodecChangeTime = nowtime;
                        applyPeerSourceFormat(peer);
                        sendRemotePeerInfoUpdate(-1, peer);
                    }
                }
            }


            break;
        }
        default:
            break;
        }
    }
    return 1;
}


int32_t SonobusAudioProcessor::handleServerEvents(const aoo_event ** events, int32_t n)
{
    for (int i = 0; i < n; ++i){
        switch (events[i]->type){
            case AOONET_SERVER_USER_JOIN_EVENT:
            {
                aoonet_server_user_event *e = (aoonet_server_user_event *)events[i];
                
                DBG("Server - User joined: " << e->name);
                
                break;
            }
            case AOONET_SERVER_USER_LEAVE_EVENT:
            {
                aoonet_server_user_event *e = (aoonet_server_user_event *)events[i];
                
                DBG("Server - User left: " << e->name);
                
                
                break;
            }
            case AOONET_SERVER_GROUP_JOIN_EVENT:
            {
                aoonet_server_group_event *e = (aoonet_server_group_event *)events[i];
                
                DBG("Server - Group Joined: " << e->group << "  by user: " << e->user);
                
                break;
            }
            case AOONET_SERVER_GROUP_LEAVE_EVENT:
            {
                aoonet_server_group_event *e = (aoonet_server_group_event *)events[i];
                
                DBG("Server - Group Left: " << e->group << "  by user: " << e->user);
                
                break;
            }
            case AOONET_SERVER_ERROR_EVENT:
            {
                aoonet_server_event *e = (aoonet_server_event *)events[i];
                
                DBG("Server error: " << String::fromUTF8(e->errormsg));
                
                break;
            }
            default:
                DBG("Got unknown server event: " << events[i]->type);
                break;
        }
    }
    return 1;
}


int32_t SonobusAudioProcessor::handleClientEvents(const aoo_event ** events, int32_t n)
{
    for (int i = 0; i < n; ++i){
        switch (events[i]->type){
        case AOONET_CLIENT_CONNECT_EVENT:
        {
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            if (mCancellingReconnect)
                break;

            if (e->result > 0){
                DBG("Connected to server!");
                mIsConnectedToServer = true;
                mSessionConnectionStamp = Time::getMillisecondCounterHiRes();
            } else {
                DBG("Couldn't connect to server - " << String::fromUTF8(e->errormsg));
                mIsConnectedToServer = false;
                mSessionConnectionStamp = 0.0;
            }

            const bool reconnecting = mPendingReconnect.load();
            if (reconnecting) {
                
                if (mIsConnectedToServer && mPendingReconnectInfo.groupName.isNotEmpty()) {
                    setWatchPublicGroups(false);
                    DBG("Joining group after pending reconnect: " << mPendingReconnectInfo.groupName);
                    if (!sendServerGroupJoin(mPendingReconnectInfo.groupName, mPendingReconnectInfo.groupPassword, mPendingReconnectInfo.groupIsPublic))
                        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupJoined, this, false,
                                             mPendingReconnectInfo.groupName, TRANS("Could not send the saved room join."));
                }
                
                mPendingReconnect = false;
            }

            if (mIsConnectedToServer && mReconnectTimer.isTimerRunning()) {
                DBG("Stopping reconnect timer");
                mReconnectTimer.stopTimer();
                mRecoveringFromServerLoss = false;
            }
            
            if (e->result > 0 || !reconnecting || !isRetryingServerConnection())
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, e->result > 0, String::fromUTF8(e->errormsg), reconnecting);
            
            break;
        }
        case AOONET_CLIENT_DISCONNECT_EVENT:
        {
            setSharedReverbStatus({}, {});
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            if (e->result == 0){
                DBG("Disconnected from server - " << String::fromUTF8(e->errormsg));
                
                if (getCurrentJoinedGroup().isNotEmpty() && mReconnectAfterServerLoss.get() && !mReconnectTimer.isTimerRunning()) {
                    DBG("Starting reconnect timer");
                    mRecoveringFromServerLoss = true;
                    mReconnectTimer.nextDelayMs = 1000;
                    mReconnectTimer.startTimer(1000);
                }
            }

            mPendingReconnect = false;

            if (e->result == 0) {
                {
                    const ScopedWriteLock peersLock (mCoreLock);
                    for (auto* peer : mRemotePeers)
                        peer->awaitingRoomRoster = peer->groupName.isNotEmpty();
                }
                const ScopedLock sl (mClientLock);
                mCurrentJoinedGroup.clear();
            }
            
            mIsConnectedToServer = false;
            mSessionConnectionStamp = 0.0;
            {
                const ScopedLock sl (mPublicGroupsLock);
                mPublicGroupInfos.clear();
                mWatchPublicGroups = false;
                mPublicGroupSnapshotReady = false;
            }
            
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientDisconnected, this, e->result > 0, String::fromUTF8(e->errormsg));
            if (e->result > 0)
                mCancellingReconnect = false;

            break;
        }
        case AOONET_CLIENT_GROUP_JOIN_EVENT:
        {
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            if (e->result > 0){
                DBG("Joined group - " << e->name);
                // The server sends existing members' PREJOIN notifications before the join reply.
                {
                    const ScopedWriteLock peersLock (mCoreLock);
                    for (int index = mRemotePeers.size() - 1; index >= 0; --index) {
                        if (mRemotePeers.getUnchecked(index)->awaitingRoomRoster)
                            removeRemotePeer(index, false);
                    }
                }
                std::string joinedGroupName;
                {
                    const ScopedLock sl (mClientLock);
                    mCurrentJoinedGroup = CharPointer_UTF8 (e->name);
                    if (mActiveConnectionInfo.groupName == mCurrentJoinedGroup)
                        mJoinedConnectionInfo = mActiveConnectionInfo;

                    const bool restoreSharedReverbHosting = mRebuildSharedReverbRoom.isNotEmpty()
                        && mRebuildSharedReverbRoom == mCurrentJoinedGroup;
                    if (restoreSharedReverbHosting)
                        mRebuildSharedReverbRoom.clear();
                    mAooClient->group_reverb(e->name, restoreSharedReverbHosting ? 1 : 0);

                    mSessionConnectionStamp = Time::getMillisecondCounterHiRes();
                    joinedGroupName = mCurrentJoinedGroup.toStdString();
                }
                mInPlaceRoomRebuildActive.store(false, std::memory_order_release);

                RoomReconnectState::RoomRebuildPreserver<std::shared_ptr<roompeerreceive::Insert>>::SnapshotMap discardedPreserved;
                {
                    const ScopedWriteLock stateLock (mCoreLock);
                    discardedPreserved = mPreservedPeerRebuildStates.clearIfDifferentRoomAndExtract(joinedGroupName);
                }
            } else {
                DBG("Couldn't join group " << e->name << " - " << String::fromUTF8(e->errormsg));
            }
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupJoined, this, e->result > 0, CharPointer_UTF8 (e->name), String::fromUTF8(e->errormsg));
            break;
        }
        case AOONET_CLIENT_GROUP_LEAVE_EVENT:
        {
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            if (e->result > 0){
                setSharedReverbStatus({}, {});

                DBG("Group leave - " << e->name);

                {
                    const ScopedLock sl (mClientLock);
                    mCurrentJoinedGroup.clear();
                }

                // assume they are all part of the group, XXX
                removeAllRemotePeers();

                // SonoRoom: leaving a group returns to LowLatency without broadcasting,
                // unless this is an in-place room rebuild (which preserves SessionMode).
                if (!isInPlaceRoomRebuildActive()) {
                    setSessionMode(RoomSessionMode::Mode::LowLatency, false);
                    setRoomTitle({}, false);
                }

                //aoo_node_remove_group(x->x_node, gensym(e->name));
                

            } else {
                DBG("Couldn't leave group " << e->name << " - " << String::fromUTF8(e->errormsg));
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupLeft, this, e->result > 0, CharPointer_UTF8 (e->name), String::fromUTF8(e->errormsg));

            break;
        }
        case AOONET_CLIENT_GROUP_REVERB_EVENT:
        {
            const auto* e = (const aoonet_client_peer_event *)events[i];
            const auto room = String::fromUTF8(e->group);
            if (room == getCurrentJoinedGroup())
                setSharedReverbStatus(room, String::fromUTF8(e->user));
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_WATCH_EVENT:
        {
            auto* e = (aoonet_client_group_event *)events[i];
            {
                const ScopedLock sl (mPublicGroupsLock);
                mPublicGroupSnapshotReady = mWatchPublicGroups && e->result > 0;
            }
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupWatchReply, this);
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_ADD_EVENT:
        {
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            DBG("Public group add/changed - " << e->name << " count: " << e->result);
            {
                const ScopedLock sl (mPublicGroupsLock);
                if (!mWatchPublicGroups) break;
                String group = CharPointer_UTF8 (e->name);
                AooPublicGroupInfo & ginfo = mPublicGroupInfos[group];
                ginfo.groupName = group;
                ginfo.activeCount = e->result;
                ginfo.timestamp = Time::getCurrentTime().toMilliseconds();
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupModified, this, CharPointer_UTF8 (e->name), e->result,  String::fromUTF8(e->errormsg));
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_DEL_EVENT:
        {
            aoonet_client_group_event *e = (aoonet_client_group_event *)events[i];
            DBG("Public group deleted - " << e->name);
            {
                const ScopedLock sl (mPublicGroupsLock);
                String group = CharPointer_UTF8 (e->name);
                mPublicGroupInfos.erase(group);
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupDeleted, this, CharPointer_UTF8 (e->name), String::fromUTF8(e->errormsg));
            break;
        }

        case AOONET_CLIENT_PEER_PREJOIN_EVENT:
        {
            aoonet_client_peer_event *e = (aoonet_client_peer_event *)events[i];
            
            if (e->result > 0){
                DBG("Peer attempting to join group " <<  e->group << " - user " << e->user);
                {
                    const ScopedWriteLock peersLock (mCoreLock);
                    for (auto* peer : mRemotePeers) {
                        if (peer->groupName == CharPointer_UTF8(e->group) && peer->userName == CharPointer_UTF8(e->user))
                            peer->awaitingRoomRoster = false;
                    }
                }
                
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerPendingJoin, this, CharPointer_UTF8 (e->group), CharPointer_UTF8 (e->user));
                
            } else {
                DBG("bug bad result on join event");
            }
                        
            break;
        }
        case AOONET_CLIENT_PEER_JOIN_EVENT:
        {
            aoonet_client_peer_event *e = (aoonet_client_peer_event *)events[i];

            if (e->result > 0){
                DBG("Peer joined group " <<  e->group << " - user " << e->user);

                EndpointState * endpoint = findOrAddRawEndpoint(e->address, e->relay_id);
                if (endpoint) {
                 
                    // check if blocked
                    if (isAddressBlocked(endpoint->ipaddr)) {
                        
                        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoinBlocked, this, CharPointer_UTF8 (e->group), CharPointer_UTF8 (e->user), endpoint->ipaddr, endpoint->port);

                        // after a short delay
                        Timer::callAfterDelay(400, [this, endpoint] {
                            sendBlockedInfoMessage(endpoint, true);
                        });
                    }
                    else {
                        if (mAutoconnectGroupPeers) {
                            connectRemotePeerRaw(e->address, CharPointer_UTF8 (e->user), CharPointer_UTF8 (e->group),
                                                 !mMainRecvMute.get(), e->relay_id);
                        }
                        
                        //aoo_node_add_peer(x->x_node, gensym(e->group), gensym(e->user),
                        //                  (const struct sockaddr *)e->address, e->length);
                        
                        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoined, this, CharPointer_UTF8 (e->group), CharPointer_UTF8 (e->user));
                    }
                }
                
            } else {
                DBG("bug bad result on join event");
            }
            

            break;
        }
        case AOONET_CLIENT_PEER_JOINFAIL_EVENT:
        {
            aoonet_client_peer_event *e = (aoonet_client_peer_event *)events[i];
            
            if (e->result > 0){
                DBG("Peer failed to join group " <<  e->group << " - user " << e->user);
                const String failGroup = CharPointer_UTF8 (e->group);
                const String failUser = CharPointer_UTF8 (e->user);
                {
                    const ScopedWriteLock peersLock (mCoreLock);
                    for (auto* peer : mRemotePeers) {
                        if (peer && peer->groupName == failGroup && peer->userName == failUser) {
                            peer->transportModeFailed = true;
                            peer->connected = false;
                            peer->recvActive = false;
                            peer->sendActive = false;
                        }
                    }
                }
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoinFailed, this, failGroup, failUser);
                
            } else {
                DBG("bug bad result on join event");
            }
                        
            break;
        }
        case AOONET_CLIENT_PEER_LEAVE_EVENT:
        {
            aoonet_client_peer_event *e = (aoonet_client_peer_event *)events[i];

            if (e->result > 0){

                DBG("Peer leave group " <<  e->group << " - user " << e->user);

                {
                    const ScopedWriteLock peersLock (mCoreLock);
                    for (int index = mRemotePeers.size() - 1; index >= 0; --index) {
                        const auto* peer = mRemotePeers.getUnchecked(index);
                        if (peer->groupName == CharPointer_UTF8(e->group) && peer->userName == CharPointer_UTF8(e->user))
                            removeRemotePeer(index, false);
                    }
                }
                
                //aoo_node_remove_peer(x->x_node, gensym(e->group), gensym(e->user));
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerLeft, this, CharPointer_UTF8 (e->group), CharPointer_UTF8 (e->user));

            } else {
                DBG("bug bad result on leave event");
            }
            break;
        }
        case AOONET_CLIENT_ERROR_EVENT:
        {
            aoonet_client_event *e = (aoonet_client_event *)events[i];
            DBG("client error: " << String::fromUTF8(e->errormsg));
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientError, this, String::fromUTF8(e->errormsg));
            break;
        }
        default:
            DBG("Got unknown client event: " << events[i]->type);
            break;
        }
    }
    return 1;
}


int SonobusAudioProcessor::connectRemotePeerRaw(void * sockaddr, const String & username, const String & groupname,
                                                bool reciprocate, int64_t relayId)
{
    EndpointState * endpoint = findOrAddRawEndpoint(sockaddr, relayId);
    
    if (!endpoint) {
        DBG("Error getting endpoint from raw address");
        return 0;
    }
    
    const ScopedWriteLock peersLock (mCoreLock);
    RemotePeer* remote = nullptr;
    for (int index = 0; index < mRemotePeers.size(); ++index) {
        auto* peer = mRemotePeers.getUnchecked(index);
        if (peer->groupName == groupname && peer->userName == username) {
            remote = peer;
            if (remote->endpoint != endpoint) {
                disconnectRemotePeer(index);
                remote->endpoint = endpoint;
                remote->remoteSinkId = AOO_ID_NONE;
                remote->remoteSourceId = AOO_ID_NONE;
                remote->haveSentFirstPeerInfo = false;
                remote->transportModeFailed = false;
                if (!relayId && remote->relayCappedPacketsize) {
                    remote->packetsize = remote->preRelayPacketsize;
                    remote->relayCappedPacketsize = false;
                    if (remote->oursource) remote->oursource->set_packetsize(remote->packetsize);
                    if (remote->echosource) remote->echosource->set_packetsize(remote->packetsize);
                    if (remote->latencysource) remote->latencysource->set_packetsize(remote->packetsize);
                }
            }
            break;
        }
    }
    if (remote == nullptr)
        remote = doAddRemotePeerIfNecessary(endpoint, AOO_ID_NONE, username, groupname);
    if (relayId && remote->packetsize > aoo::net::relay::max_payload) {
        if (!remote->relayCappedPacketsize) {
            remote->preRelayPacketsize = remote->packetsize;
            remote->relayCappedPacketsize = true;
        }
        remote->packetsize = aoo::net::relay::max_payload;
        remote->oursource->set_packetsize(remote->packetsize);
        remote->echosource->set_packetsize(remote->packetsize);
        remote->latencysource->set_packetsize(remote->packetsize);
    }
    
    // special - use 0 
    bool ret = remote->oursink->invite_source(endpoint, 0, endpoint_send) == 1;
    
    if (ret) {
        DBG("Successfully invited remote peer at " << endpoint->ipaddr << ":" << endpoint->port << " - ourId " << remote->ourId);
        remote->connected = true;
        remote->invitedPeer = reciprocate;
        remote->transportModeFailed = false;
        //remote->recvActive = reciprocate;
        if (remote->sendAllow && !mMainSendMute.get()) {
            remote->sendActive = true;
            remote->oursource->start();
            updateRemotePeerUserFormat(-1, remote);
            sendRemotePeerInfoUpdate(-1, remote);
        }
        else {
            remote->sendActive = false;
            remote->oursource->stop();
        }
        const auto mode = getSessionMode();
        applySessionModeProfileToPeer(remote, RoomSessionMode::profileFor(mode),
                                      mode == RoomSessionMode::Mode::Chat, false, true);
        sendBlockedInfoMessage(remote->endpoint, false);
        
    } else {
        DBG("Error inviting remote peer at " << endpoint->ipaddr << ":" << endpoint->port << " - ourId " << remote->ourId);
    }

    return ret;    
}


int SonobusAudioProcessor::connectRemotePeer(const String & host, int port, const String & username, const String & groupname, bool reciprocate)
{
    EndpointState * endpoint = findOrAddEndpoint(host, port);

    RemotePeer * remote = doAddRemotePeerIfNecessary(endpoint, AOO_ID_NONE, username, groupname); // get new one

    remote->recvAllow = !mMainRecvMute.get();

    // special - use 0 
    bool ret = remote->oursink->invite_source(endpoint, 0, endpoint_send) == 1;
    
    if (ret) {
        DBG("Successfully invited remote peer at " <<  host << ":" << port << " - ourId " << remote->ourId);
        remote->connected = true;
        remote->invitedPeer = reciprocate;
        //remote->recvActive = reciprocate;
        if (remote->sendAllow && !mMainSendMute.get()) {
            remote->sendActive = true;
            remote->oursource->start();
            updateRemotePeerUserFormat(-1, remote);
        }

        sendRemotePeerInfoUpdate(-1, remote);
        sendBlockedInfoMessage(remote->endpoint, false);
        if (groupname.isEmpty())
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "direct");
        
    } else {
        DBG("Error inviting remote peer at " << host << ":" << port << " - ourId " << remote->ourId);
    }

    return ret;
}


bool SonobusAudioProcessor::disconnectRemotePeer(const String & host, int port, int32_t ourId)
{
    EndpointState * endpoint = findOrAddEndpoint(host, port);
    bool ret = false;

    {
        const ScopedReadLock sl (mCoreLock);        
        
        RemotePeer * remote = findRemotePeer(endpoint, ourId);
        
        if (remote) {
            if (remote->oursink) {
                DBG("uninviting all remote source " << remote->remoteSourceId);
                ret = remote->oursink->uninvite_all();
                remote->oursink->detach_all();
                //ret = remote->oursink->uninvite_source(endpoint, remote->remoteSourceId, endpoint_send) == 1;
            }
         
            // if we auto-invited the other end's remote source, remove that as a dest sink
            if (remote->oursource) {
                DBG("removing all remote sink " << remote->remoteSinkId);
                remote->oursource->remove_all();
                //ret |= remote->oursource->remove_sink(endpoint, remote->remoteSinkId) == 1;
            }
            
            remote->connected = false;
            remote->sharedReverbSinkReady = false;
            remote->recvActive = false;
            remote->sendActive = false;
        }
    }

    //doRemoveRemotePeerIfNecessary(endpoint, ourId);        

    
    if (ret) {
        DBG("Successfully disconnected remote peer " << ourId << " at " << host << ":" << port);
    } else {
        DBG("Error disconnecting remote peer " << ourId << " at " << host << ":" << port);
    }

    return ret;
}


bool SonobusAudioProcessor::disconnectRemotePeer(int index)
{
    RemotePeer * remote = 0;
    bool ret = false;
    {
        const ScopedReadLock sl (mCoreLock);
        
        if (index < mRemotePeers.size()) {
            remote = mRemotePeers.getUnchecked(index);
            if (remote->oursink) {
                DBG("uninviting all remote source " << remote->remoteSourceId);
                ret = remote->oursink->uninvite_all();
                remote->oursink->detach_all();
            }

            // if we auto-invited the other end's remote source, remove that as a dest sink
            if (remote->oursource && remote->remoteSinkId >= 0) {
                DBG("removing all remote sink " << remote->remoteSinkId);
                remote->oursource->remove_all();
                //ret |= remote->oursource->remove_sink(remote->endpoint, remote->remoteSinkId) == 1;
            }
            
            remote->connected = false;
            remote->sharedReverbSinkReady = false;
            remote->recvActive = false;
            remote->sendActive = false;
            
            //mRemotePeers.remove(index);
        }
    }
    
    return ret;
}


bool SonobusAudioProcessor::getPatchMatrixValue(int srcindex, int destindex) const
{
    if (srcindex < MAX_PEERS && destindex < MAX_PEERS) {
        return mRemoteSendMatrix[srcindex][destindex];
    }
    return false;
}


void SonobusAudioProcessor::setPatchMatrixValue(int srcindex, int destindex, bool value)
{

    if (srcindex < MAX_PEERS && destindex < MAX_PEERS) {
        mRemoteSendMatrix[srcindex][destindex] = value;

        const ScopedReadLock sl (mCoreLock);        
        if (destindex < mRemotePeers.size() && destindex >= 0) {
            auto * peer = mRemotePeers.getUnchecked(destindex);

            updateRemotePeerSendChannels(destindex, peer);
            
        }
    }
}


void SonobusAudioProcessor::adjustRemoteSendMatrix(int index, bool removed)
{
    if (removed) {
        // adjust mRemoteSendMatrix
        // shift rows
        for (int i=index+1; i < mRemotePeers.size(); ++i) {
            // shift values up 1 from index+1 on
            for (int j=0; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i-1][j] = mRemoteSendMatrix[i][j];         
            }                
        }
        // shift cols (one less row
        for (int i=0; i < mRemotePeers.size() - 1; ++i) {
            // shift values back 1 from index+1 on
            for (int j=index+1; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i][j-1] = mRemoteSendMatrix[i][j];                    
            }                
        }
    }
    else {
        // adjust mRemoteSendMatrix to insert a new row
        // shift rows
        for (int i=mRemotePeers.size(); i > index; --i) {
            // shift values down 1 from index on
            for (int j=0; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i][j] = mRemoteSendMatrix[i-1][j];         
            }                
        }
        // shift cols (one more row)
        for (int i=0; i < mRemotePeers.size() + 1; ++i) {
            // shift values forward 1 from index+1 on
            for (int j=mRemotePeers.size(); j > index; --j) {
                mRemoteSendMatrix[i][j] = mRemoteSendMatrix[i][j-1];                    
            }            
        }                
        // now put in default crossroutings
        for (int i=0; i < mRemotePeers.size() + 1; ++i) {
            mRemoteSendMatrix[i][index] = false;
            mRemoteSendMatrix[index][i] = false;
        }                

    }
}


bool SonobusAudioProcessor::removeAllRemotePeers()
{
    OwnedArray<RemotePeer> removed;
    const ScopedWriteLock sl (mCoreLock);

    for (int index = 0; index < mRemotePeers.size(); ++index) {  
        auto remote = mRemotePeers.getUnchecked(index);
        
        commitCacheForPeer(remote);

        if (remote->connected) {
            disconnectRemotePeer(index);
        }

        removed.add(remote);
    }


    mRemotePeers.clearQuick(false);
    mSendDisabledRoomPeers.clear();
    mAnythingSoloed = mMainMonitorSolo.get();
    
    // reset matrix
    for (int i=0; i < MAX_PEERS; ++i) {
        for (int j=0; j < MAX_PEERS; ++j) {
            mRemoteSendMatrix[i][j] = false;
        }
    }

    // they will be cleaned up when removed list goes out of scope

    return true;
}


bool SonobusAudioProcessor::removeRemotePeer(int index, bool sendblock)
{
    std::unique_ptr<RemotePeer> removed;
    bool ret = false;
    {
        const ScopedWriteLock sl (mCoreLock);

        if (index < mRemotePeers.size()) {            
            auto* remote = mRemotePeers.getUnchecked(index);

            commitCacheForPeer(remote);
            
            if (remote->connected) {
                disconnectRemotePeer(index);
            }
                        
            if (sendblock) {
                sendBlockedInfoMessage(remote->endpoint, true);
            }
            
            adjustRemoteSendMatrix(index, true);
            
            removed.reset(mRemotePeers.removeAndReturn(index));
            mAnythingSoloed = hasActiveSolo();

        }
    }
    
    return ret;
}


bool SonobusAudioProcessor::reconnectRemotePeer(int index)
{
    aoo::isink::pointer oldSink;
    aoo::isource::pointer oldSource;
    aoo::isink::pointer oldLatSink;
    aoo::isource::pointer oldLatSource;
    aoo::isink::pointer oldEchoSink;
    aoo::isource::pointer oldEchoSource;
    aoo::isink::pointer oldSharedWetSink;

    {
        const ScopedWriteLock sl(mCoreLock);

        if (!isPositiveAndBelow(index, mRemotePeers.size()))
            return false;

        RemotePeer* peer = mRemotePeers.getUnchecked(index);
        if (!peer || !peer->endpoint)
            return false;

        const int32_t newId = RoomReconnectState::allocateFreshPeerId(mNextPeerId, peer->ourId,
            [this](int32_t candidate) {
                for (auto* s : mRemotePeers) {
                    if (s && s->ourId == candidate)
                        return true;
                }
                return false;
            });
        if (newId == RoomReconnectState::kInvalidPeerId)
            return false;

        // graceful teardown of the old streams before replacing them
        if (peer->oursink) {
            peer->oursink->uninvite_all();
            peer->oursink->send();
            peer->oursink->detach_all();
        }
        if (peer->oursource) {
            peer->oursource->stop();
            peer->oursource->send();
            peer->oursource->remove_all();
        }
        if (peer->echosink) {
            peer->echosink->uninvite_all();
            peer->echosink->send();
            peer->echosink->detach_all();
        }
        if (peer->echosource) {
            peer->echosource->stop();
            peer->echosource->remove_all();
        }
        if (peer->latencysink) {
            peer->latencysink->uninvite_all();
            peer->latencysink->send();
            peer->latencysink->detach_all();
        }
        if (peer->latencysource) {
            peer->latencysource->stop();
            peer->latencysource->remove_all();
        }
        if (peer->sharedWetSink) {
            peer->sharedWetSink->uninvite_all();
            peer->sharedWetSink->send();
            peer->sharedWetSink->detach_all();
            peer->sharedWetSink->reset();
        }

        oldSink = std::move(peer->oursink);
        oldSource = std::move(peer->oursource);
        oldLatSink = std::move(peer->latencysink);
        oldLatSource = std::move(peer->latencysource);
        oldEchoSink = std::move(peer->echosink);
        oldEchoSource = std::move(peer->echosource);
        oldSharedWetSink = std::move(peer->sharedWetSink);

        peer->ourId = newId;
        peer->oursink.reset(aoo::isink::create(newId));
        peer->oursource.reset(aoo::isource::create(newId));
        peer->latencysink.reset(aoo::isink::create(newId + LATENCY_ID_OFFSET));
        peer->latencysource.reset(aoo::isource::create(newId + LATENCY_ID_OFFSET));
        peer->echosink.reset(aoo::isink::create(newId + ECHO_ID_OFFSET));
        peer->echosource.reset(aoo::isource::create(newId + ECHO_ID_OFFSET));
        peer->sharedWetSink.reset(aoo::isink::create(newId + sharedWetSinkOffset));

        const double nowMs = Time::getMillisecondCounterHiRes();

        peer->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
        peer->buffertimeMs = RoomReconnectState::bufferTimeAfterRebuild(peer->netBufAutoBaseline,
            peer->autosizeBufferMode == AutoNetBufferModeOff, peer->buffertimeMs);
        peer->netBufProbeCooldown = 10.0;
        peer->autoNetbufInitCompleted = false;
        peer->latencyMatched = false;
        peer->resetSafetyMuted = peer->buffertimeMs < 3.0f;
        peer->smoothPingTime.reset();
        peer->fillRatio.reset();
        peer->fillRatioSlow.reset();
        peer->fastDropRate.resetInitVal(0.0f);
        peer->pingTime = 0.0f;
        peer->gotNewStylePing = false;
        peer->totalEstLatency = 0.0f;
        peer->totalLatency = 0.0f;
        peer->bufferTimeAtRealLatency = 0.0f;
        peer->hasRealLatency = false;
        peer->latencyDirty = true;
        peer->dataPacketsDropped = 0;
        peer->dataPacketsResent = 0;
        peer->lastDropCount = 0;
        peer->lastDroptime = 0.0;
        peer->lastDropRateSampleTime = 0.0;
        peer->resetDroptime = nowMs;
        peer->lastNetBufDecrTime = 0.0;
        peer->lastCodecChangeTime = 0.0;
        peer->remoteSourceId = AOO_ID_NONE;
        peer->remoteSinkId = AOO_ID_NONE;
        peer->sharedReverbSinkReady = false;
        peer->haveSentFirstPeerInfo = false;
        peer->lastFormatRetryMs = -3000.0;
        peer->recvChannels = 0;
        peer->connected = false;
        peer->recvActive = false;
        peer->sendActive = false;
        peer->lastPingAckMs.store(0.0);
        peer->lastSendPingTimeMs = -1.0;
        peer->nextPeerRetryMs = 0.0;
        peer->peerRetryDelayMs = 1000.0;

        configurePeerAooStreams(*peer);
        updateSharedReverbDestinations();

        peer->oursink->invite_source(peer->endpoint, 0, endpoint_send);
        if (peer->sendAllow && !mMainSendMute.get())
            peer->oursource->start();
        sendBlockedInfoMessage(peer->endpoint, false);
    }

    oldSink.reset();
    oldSource.reset();
    oldLatSink.reset();
    oldLatSource.reset();
    oldEchoSink.reset();
    oldEchoSource.reset();
    oldSharedWetSink.reset();

    notifySendThread();
    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "reconnect");
    return true;
}


int SonobusAudioProcessor::getNumberRemotePeers() const
{
    return mRemotePeers.size();
}


void SonobusAudioProcessor::setRemotePeerLevelGain(int index, float levelgain)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->gain = levelgain;
    }
}


float SonobusAudioProcessor::getRemotePeerLevelGain(int index) const
{
    float levelgain = 0.0f;

    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        levelgain = remote->gain;
    }
    return levelgain;
}


void SonobusAudioProcessor::setRemotePeerChannelGain(int index, int changroup, float levelgain)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.gain = levelgain;
    }
}


float SonobusAudioProcessor::getRemotePeerChannelGain(int index, int changroup) const
{
    float levelgain = 0.0f;
    
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        levelgain = remote->chanGroups[changroup].params.gain;
    }
    return levelgain;
}


void SonobusAudioProcessor::setRemotePeerChannelReverbSend(int index, int changroup, float rgain)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.monReverbSend = rgain;
    }
}


float SonobusAudioProcessor::getRemotePeerChannelReverbSend(int index, int changroup)
{
    float revsend = 0.0f;

    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        revsend = remote->chanGroups[changroup].params.monReverbSend;
    }
    return revsend;
}


void SonobusAudioProcessor::setRemotePeerPolarityInvert(int index, int changroup, bool invert)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.invertPolarity = invert;
    }
}


bool SonobusAudioProcessor::getRemotePeerPolarityInvert(int index, int changroup)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.invertPolarity;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerChannelMuted(int index, int changroup, bool muted)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.muted = muted;
    }
}


bool SonobusAudioProcessor::getRemotePeerChannelMuted(int index, int changroup) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.muted;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerChannelSoloed(int index, int changroup, bool soloed)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.soloed = soloed;
    }
}


bool SonobusAudioProcessor::getRemotePeerChannelSoloed(int index, int changroup) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index >= 0 && index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (changroup < 0) {
            // check all groups for any soloed
            bool anysoloed = false;
            for (int i=0; i < remote->numChanGroups && i < MAX_CHANGROUPS; ++i) {
                if (remote->chanGroups[i].params.soloed) {
                    anysoloed = true;
                    break;
                }
            }
            return anysoloed;
        }
        else if (changroup < MAX_CHANGROUPS) {
            return remote->chanGroups[changroup].params.soloed;
        }
    }
    return false;
}


String SonobusAudioProcessor::getRemotePeerChannelGroupName(int index, int changroup) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->chanGroups[changroup].params.name;
    }
    return "";
}


void SonobusAudioProcessor::setRemotePeerChannelGroupName(int index, int changroup, const String & name)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.name = name;
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}


void SonobusAudioProcessor::setRemotePeerChannelGroupCount(int index, int count)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        int newcnt = std::max(0, std::min(count, MAX_CHANGROUPS-1));
        remote->numChanGroups = newcnt;
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}


void SonobusAudioProcessor::setRemotePeerUserName(int index, const String & name)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        auto * remote = mRemotePeers.getUnchecked(index);
        remote->userName = name;
    }
}


String SonobusAudioProcessor::getRemotePeerUserName(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        auto * remote = mRemotePeers.getUnchecked(index);
        return remote->userName;
    }
    return "";
}


bool SonobusAudioProcessor::getRemotePeerRelayed(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size()) && mRemotePeers.getUnchecked(index)->endpoint->relayId != 0;
}


int32_t SonobusAudioProcessor::getRemotePeerTransportMode(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return aoo::net::PEER_TRANSPORT_AUTO;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return aoo::net::PEER_TRANSPORT_AUTO;
    return mAooClient->get_peer_transport_mode(peer->groupName.toRawUTF8(), peer->userName.toRawUTF8());
}


bool SonobusAudioProcessor::setRemotePeerTransportMode(int index, int32_t mode)
{
    const ScopedWriteLock sl (mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return false;
    if (mode != aoo::net::PEER_TRANSPORT_AUTO && mode != aoo::net::PEER_TRANSPORT_DIRECT
        && mode != aoo::net::PEER_TRANSPORT_RELAY)
        return false;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return false;
    const int32_t result = mAooClient->set_peer_transport_mode(peer->groupName.toRawUTF8(),
                                                               peer->userName.toRawUTF8(), mode);
    if (result > 0)
        peer->transportModeFailed = false;
    return result > 0;
}


bool SonobusAudioProcessor::isRemotePeerRelayAvailable(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()) || !mAooClient)
        return false;
    auto* peer = mRemotePeers.getUnchecked(index);
    if (!peer || peer->groupName.isEmpty() || peer->userName.isEmpty())
        return false;
    return mAooClient->is_peer_relay_available(peer->groupName.toRawUTF8(), peer->userName.toRawUTF8()) != 0;
}


bool SonobusAudioProcessor::isRemotePeerTransportModeFailed(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size()) && mRemotePeers.getUnchecked(index)->transportModeFailed;
}


std::weak_ptr<roompeerreceive::Insert> SonobusAudioProcessor::getRemotePeerReceiveInsert(int index, String& displayName) const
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
    const ScopedReadLock sl (mCoreLock);
    if (isPositiveAndBelow(index, mRemotePeers.size())) {
        auto* peer = mRemotePeers.getUnchecked(index);
        if (peer->userName.isNotEmpty())
            return peer->userName;
        const ScopedLock lock (peer->advertisedNicknameLock);
        if (peer->advertisedNickname.isNotEmpty())
            return peer->advertisedNickname;
        return peer->endpoint->ipaddr + ":" + String(peer->endpoint->port);
    }
    return {};
}


bool SonobusAudioProcessor::isRemotePeerAwaitingRoomRoster(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    return isPositiveAndBelow(index, mRemotePeers.size())
        && mRemotePeers.getUnchecked(index)->awaitingRoomRoster;
}


bool SonobusAudioProcessor::isRemotePeerRetrying(int index) const
{
    const ScopedReadLock lock(mCoreLock);
    if (!isPositiveAndBelow(index, mRemotePeers.size()))
        return false;
    const auto* peer = mRemotePeers.getUnchecked(index);
    const auto lastAck = peer->lastPingAckMs.load();
    return peer->groupName.isNotEmpty() && lastAck > 0
        && Time::getMillisecondCounterHiRes() - lastAck > 10000.0;
}


bool SonobusAudioProcessor::isRemotePeerUserInGroup(const String & name) const
{
    const ScopedReadLock sl (mCoreLock);
    for (int index = 0; index < mRemotePeers.size(); ++index) {
        auto * remote = mRemotePeers.getUnchecked(index);
        if (remote->userName == name)
            return true;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerChannelPan(int index, int changroup, int chan, float pan, bool preserveStereoWidth)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (changroup < MAX_CHANGROUPS) {
            if (remote->chanGroups[changroup].params.numChannels == 2 && chan < 2) {
                remote->chanGroups[changroup].params.panStereo[chan] = pan;
                if (!preserveStereoWidth) {
                    const auto& stereo = remote->chanGroups[changroup].params.panStereo;
                    remote->chanGroups[changroup].params.panStereoHalfWidth = (stereo[1] - stereo[0]) * 0.5f;
                }
            }
            else if (chan < MAX_CHANNELS){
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
    
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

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
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.chanStartIndex = start;
        remote->chanGroups[changroup].params.numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}


bool SonobusAudioProcessor::getRemotePeerChannelGroupStartAndCount(int index, int changroup, int & retstart, int & retcount)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        retstart = remote->chanGroups[changroup].params.chanStartIndex;
        retcount = remote->chanGroups[changroup].params.numChannels;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int start, int count)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.panDestStartIndex = start;
        remote->chanGroups[changroup].params.panDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
}


bool SonobusAudioProcessor::getRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int & retstart, int & retcount)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        retstart = remote->chanGroups[changroup].params.panDestStartIndex;
        retcount = remote->chanGroups[changroup].params.panDestChannels;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerChannelGroupSendMainMix(int index, int changroup, bool mainmix)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->chanGroups[changroup].params.sendMainMix = mainmix;
    }
}


bool SonobusAudioProcessor::getRemotePeerChannelGroupSendMainMix(int index, int changroup)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && changroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        return remote->chanGroups[changroup].params.sendMainMix;
    }
    return 0;
}


bool SonobusAudioProcessor::insertRemotePeerChannelGroup(int index, int atgroup, int chstart, int chcount)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        // push any existing ones down

        for (auto i = MAX_CHANGROUPS-1; i > atgroup; --i) {
            remote->chanGroups[i].copyParametersFrom(remote->chanGroups[i-1]);
            //mInputChannelGroups[i].chanStartIndex += chcount;
            //mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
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
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && atgroup >= 0 && atgroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        // move any existing ones after up

        for (auto i = atgroup + 1; i < MAX_CHANGROUPS; ++i) {
            remote->chanGroups[i-1].copyParametersFrom(remote->chanGroups[i]);
            //mInputChannelGroups[i].chanStartIndex += chcount;
            //mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }

    return false;
}


bool SonobusAudioProcessor::copyRemotePeerChannelGroup(int index, int fromgroup, int togroup)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size() && fromgroup < MAX_CHANGROUPS && togroup < MAX_CHANGROUPS) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        remote->chanGroups[togroup].copyParametersFrom(remote->chanGroups[fromgroup]);
        remote->modifiedChanGroups = true;
        remote->modifiedMultiChanGroups = true;
    }
    return false;
}


int SonobusAudioProcessor::getRemotePeerRecvChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->recvChannels;
    }
    return ret;
}


int SonobusAudioProcessor::getRemotePeerChannelGroupCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->numChanGroups;
    }
    return ret;
}


bool SonobusAudioProcessor::getRemotePeerViewExpanded(int index) const
{
    bool ret = false;
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->viewExpanded;
    }
    return ret;
}


void SonobusAudioProcessor::setRemotePeerViewExpanded(int index, bool expanded)
{
    const ScopedReadLock sl (mCoreLock);
    // could be -1 as index meaning all remote peers
    for (int i=0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer * remote = mRemotePeers.getUnchecked(i);
            remote->viewExpanded = expanded;
        }
    }
}


bool SonobusAudioProcessor::getLayoutFormatChangedForRemotePeer(int index) const
{
    bool ret = false;
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->modifiedChanGroups;
    }
    return ret;
}


void SonobusAudioProcessor::restoreLayoutFormatForRemotePeer(int index)
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        restoreLayoutFormatForPeer(remote, true);
    }
}


int SonobusAudioProcessor::getRemotePeerNominalSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->nominalSendChannels;
    }
    return ret;    
}


void SonobusAudioProcessor::setRemotePeerNominalSendChannelCount(int index, int numchans)
{
    const ScopedReadLock sl (mCoreLock);        
    // could be -1 as index meaning all remote peers
    for (int i=0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer * remote = mRemotePeers.getUnchecked(i);
            remote->nominalSendChannels = numchans;
            updateRemotePeerSendChannels(i, remote);
        }
    }
}


int SonobusAudioProcessor::getRemotePeerActualSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->sendChannels;
    }
    return ret;
}


int SonobusAudioProcessor::getRemotePeerOverrideSendChannelCount(int index) const
{
    int ret = 0;
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        ret = remote->sendChannelsOverride;
    }
    return ret;    
}


void SonobusAudioProcessor::setRemotePeerOverrideSendChannelCount(int index, int numchans)
{
    const ScopedReadLock sl (mCoreLock);        
    // could be -1 as index meaning all remote peers
    for (int i=0; i < mRemotePeers.size(); ++i) {
        if (index < 0 || index == i) {
            RemotePeer * remote = mRemotePeers.getUnchecked(i);
            remote->sendChannelsOverride = numchans;
            
            updateRemotePeerSendChannels(i, remote);
            
        }
    }
}


void SonobusAudioProcessor::updateRemotePeerSendChannels(int index, RemotePeer * remote) {
    // this is called while the corereadlock is already held
    int newchancnt = remote->sendChannels;

    if (remote->sendChannelsOverride < 0) {
        int totinchans = 0;
        for (int cgi=0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS ; ++cgi) {
            totinchans += mInputChannelGroups[cgi].params.numChannels;
        }
        // met and file and soundboard
        if (mSendMet.get()) {
            totinchans += 1;
        }
        if (mSendPlaybackAudio.get()) {
            totinchans += mPlaybackChannels.load();
        }
        if (mSendSoundboardAudio.get()) {
            totinchans += soundboardChannelProcessor->getNumberOfChannels();
        }

        newchancnt = isAnythingRoutedToPeer(index) ? getMainBusNumOutputChannels()
                   : remote->nominalSendChannels <= 0 ? totinchans
                   : remote->nominalSendChannels + (mSendMet.get() ? 1 : 0);
    }
    else {
        newchancnt = jmin(getMainBusNumOutputChannels(), remote->sendChannelsOverride);
    }
    
    if (remote->sendChannels != newchancnt) {
        remote->sendChannels = newchancnt;
        DBG("Peer " << index << "  has new sendChannel count: " << remote->sendChannels);
        if (remote->oursource) {
            setupSourceFormat(remote, remote->oursource.get());
            //setupSourceUserFormat(remote, remote->oursource.get());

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
    const ScopedReadLock sl (mCoreLock);        
    if (index >= 0 && index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->buffertimeMs = jmax(getMinimumRemotePeerBufferTime(), bufferMs);
        remote->totalEstLatency = remote->smoothPingTime.xbar + 2*remote->buffertimeMs + (1e3*currSamplesPerBlock/getSampleRate());
        int32_t buffer = remote->buffertimeMs;
        remote->oursink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
        remote->echosink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
        remote->latencysink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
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

        //if (remote->autosizeBufferMode == AutoNetBufferModeOff) {
        // clear drop count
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
    
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        buftimeMs = remote->buffertimeMs;
        // reflect actual truth
        buftimeMs = jmax((double)buftimeMs, 1000.0f * currSamplesPerBlock / getSampleRate());
    }
    return buftimeMs;    
}


void SonobusAudioProcessor::setRemotePeerAutoresizeBufferMode(int index, SonobusAudioProcessor::AutoNetBufferMode flag)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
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

        //remote->lastDroptime = 0;
    }
}


SonobusAudioProcessor::AutoNetBufferMode SonobusAudioProcessor::getRemotePeerAutoresizeBufferMode(int index, bool & initCompleted) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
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


bool SonobusAudioProcessor::getRemotePeerReceiveBufferFillRatio(int index, float & retratio, float & retstddev) const
{
    retratio = 0.0f;
    retstddev = 0.0f;
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        retratio = remote->fillRatio.xbar;
        retstddev = remote->fillRatioSlow.s2xx;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setRemotePeerRecvActive(int index, bool active)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        //remote->recvActive = active;

        if (active) {
            remote->recvAllow = true;
            remote->recvAllowCache = true;            
        }
        
        // TODO
#if 1
        if (active) {
            DBG("inviting peer " <<  remote->ourId << " source " << remote->remoteSourceId);
            remote->oursink->invite_source(remote->endpoint,remote->remoteSourceId, endpoint_send);
        } else {
            DBG("uninviting peer " <<  remote->ourId << " source " << remote->remoteSourceId);
            remote->oursink->uninvite_source(remote->endpoint, remote->remoteSourceId, endpoint_send);
        }
#endif
    }
}


bool SonobusAudioProcessor::getRemotePeerRecvActive(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->recvActive;
    }
    return false;        
}


void SonobusAudioProcessor::setRemotePeerSendAllow(int index, bool allow)
{
    const ScopedWriteLock sl (mCoreLock);
    if (index < mRemotePeers.size() && index >= 0) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->sendAllowCache = allow;
        remote->sendAllow = allow && !mMainSendMute.get();
        if (!remote->sendAllow) {
            remote->sendActive = false;
            remote->oursource->stop();
        }
    }
}


bool SonobusAudioProcessor::getRemotePeerSendAllow(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->sendAllow;
    }
    return false;        
}


void SonobusAudioProcessor::setRemotePeerRecvAllow(int index, bool allow, bool cached)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size() && index >= 0) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

        if (cached) {
            remote->recvAllowCache = allow;            
        }
        else {
            remote->recvAllow = allow;
            
            if (!allow) {
                setRemotePeerRecvActive(index, allow);
            }
        }
    }
}


bool SonobusAudioProcessor::getRemotePeerRecvAllow(int index, bool cached) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return cached ? remote->recvAllowCache : remote->recvAllow;
    }
    return false;        
}


void SonobusAudioProcessor::setRemotePeerSoloed(int index, bool soloed)
{
    const ScopedWriteLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        
        remote->soloed = soloed;            
    }
    
    mAnythingSoloed = hasActiveSolo();
}


bool SonobusAudioProcessor::hasActiveSolo() const
{
    const ScopedReadLock sl (mCoreLock);
    return mMainMonitorSolo.get()
        || std::any_of(mRemotePeers.begin(), mRemotePeers.end(), [](const RemotePeer* peer) {
            return peer->soloed && (peer->recvActive || !peer->awaitingRoomRoster);
        });
}


bool SonobusAudioProcessor::getRemotePeerSoloed(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return  remote->soloed;
    }
    return false;            
}


int64_t SonobusAudioProcessor::getRemotePeerPacketsReceived(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsReceived;
    }
    return 0;      
}


int64_t SonobusAudioProcessor::getRemotePeerPacketsSent(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsSent;
    }
    return 0;      
}


int64_t SonobusAudioProcessor::getRemotePeerBytesSent(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->endpoint->sentBytes;
    }
    return 0;          
}


int64_t SonobusAudioProcessor::getRemotePeerBytesReceived(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->endpoint->recvBytes;
    }
    return 0;      
}


int64_t  SonobusAudioProcessor::getRemotePeerPacketsDropped(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsDropped;
    }
    return 0;      
}


int64_t  SonobusAudioProcessor::getRemotePeerPacketsResent(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->dataPacketsResent;
    }
    return 0;      
}


bool SonobusAudioProcessor::getRemotePeerSafetyMuted(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->resetSafetyMuted;
    }
    return false;
}


bool SonobusAudioProcessor::getRemotePeerBlockedUs(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->blockedUs;
    }
    return false;
}


void  SonobusAudioProcessor::resetRemotePeerPacketStats(int index)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->dataPacketsResent = 0;
        remote->dataPacketsDropped = 0;
        remote->resetDroptime = Time::getMillisecondCounterHiRes();
        remote->fastDropRate.resetInitVal(0.0f);
    }
}


float SonobusAudioProcessor::estimateIncomingLatencyMs(const RemotePeer& peer, float bufferTimeMs) const
{
    const auto blockMs = static_cast<float>(1e3 * currSamplesPerBlock / getSampleRate());
    const auto baseMs = peer.smoothPingTime.xbar * 0.5f + jmax(bufferTimeMs, blockMs);
    if (!peer.hasRemoteInfo)
        return baseMs + 2 * blockMs;

    const auto codecMs = peer.recvFormat.codec == CodecOpus ? 2.5f : 0.0f;
    return baseMs + blockMs + deviceOutputLatencyMs.get() + codecMs + peer.remoteInLatMs;
}


bool SonobusAudioProcessor::getRemotePeerLatencyInfo(int index, LatencyInfo & retinfo) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);

#if 1
        if (remote->activeLatencyTest && remote->latencyMeasurer) {
            if (remote->latencyMeasurer->state > 1 /*remote->latencyMeasurer->measurementCount */) {

                DBG("Latency calculated: " << remote->latencyMeasurer->latencyMs);

                remote->totalLatency = remote->latencyMeasurer->latencyMs;
                remote->bufferTimeAtRealLatency = remote->buffertimeMs;
                remote->hasRealLatency = true;
                remote->latencyDirty = false;
                remote->totalEstLatency = remote->totalLatency;
            }
            else {
                DBG("Latency not calculated yet...");

            }
        }
#else
        if (remote->activeLatencyTest && remote->latencyProcessor) {
            if (remote->latencyProcessor->resolve() < 0) {
                DBG("Latency Signal below threshold...");

            }
            else 
            {
                const bool excludeBuffer = false;

                double         d, dcapt, dplay, t;
                bool inv = false;
                bool quest = false;
                t = 1000.0 / getSampleRate();
                dcapt = currSamplesPerBlock;
                dplay = currSamplesPerBlock;
                
                if (remote->latencyProcessor->err () > 0.35f) 
                {
                    remote->latencyProcessor->invert ();
                    remote->latencyProcessor->resolve ();
                }

                d = remote->latencyProcessor->del ();

                if (excludeBuffer) {
                    d -= dcapt + dplay;   
                }
                if (remote->latencyProcessor->err () > 0.30f) {
                    //printf ("???  ");   
                    quest = true;
                }
                else if (remote->latencyProcessor->inv ()) {
                    inv = true;
                }

                DBG("Peer " << index << ":  " << d << " frames " << d*t << " ms   - " << (quest ? "???" : (inv ? "Inv" : "")));

                remote->totalLatency = d*t;
                remote->hasRealLatency = true;
                remote->latencyDirty = false;
                estimated = false;
                return remote->totalLatency;
            }
        }
#endif

        retinfo.pingMs = remote->smoothPingTime.xbar;

        if (remote->hasRemoteInfo) {
            float buftimeMs = jmax((double)remote->buffertimeMs, 1000.0f * currSamplesPerBlock / getSampleRate());
            auto halfping = retinfo.pingMs*0.5f;
            auto absizeMs = 1e3*currSamplesPerBlock/getSampleRate();
            const int sendformatIndex = getSafeCodecFormat(remote->formatIndex < 0 ? mDefaultAudioFormatIndex : remote->formatIndex);
            const AudioCodecFormatInfo & sendformatinfo =  mAudioFormats.getReference(sendformatIndex);
            auto sendcodecLat = sendformatinfo.codec == CodecOpus ? 2.5f : 0.0f; // Opus adds codec latency

            // new style
            retinfo.incomingMs = estimateIncomingLatencyMs(*remote, remote->buffertimeMs);
            retinfo.outgoingMs = absizeMs + deviceInputLatencyMs.get() + sendcodecLat + remote->remoteOutLatMs + halfping + remote->remoteJitterBufMs;
            retinfo.jitterMs =  2 * remote->fillRatioSlow.s2xx * buftimeMs; // can't find a good estimate for this yet

            retinfo.isreal = true;
            retinfo.estimated = true;
            retinfo.legacy = false;
            retinfo.totalRoundtripMs =  retinfo.incomingMs + retinfo.outgoingMs;
        }
        else {
            // OLD LEGACY TEST MODE
            if (remote->hasRealLatency) {
                retinfo.estimated = remote->latencyDirty;
                retinfo.isreal = true;
                if (remote->latencyDirty) {
                    // is a good estimate
                    retinfo.totalRoundtripMs = remote->totalEstLatency;
                }
                else {
                    retinfo.totalRoundtripMs = remote->totalLatency;
                }

            }
            else {
                retinfo.isreal = false;
                retinfo.estimated = true;
                retinfo.totalRoundtripMs = remote->totalEstLatency ;
            }

            // given a roundtrip, a ping time, and our known internal buffering latency
            // we can get decent estimates for the each-direction latencies
            // outgoing = internal_input_latency + 0.5*pingtime + ??? remote buffering + ??? remote_output_latency
            // incoming = internal_output_latency + 0.5*pingtime + receivejitterbuffer + ??? remote_input_latency
            // roundtrip = incoming + outgoing
            // reflect actual truth
            float buftimeMs = jmax((double)remote->buffertimeMs, 1000.0f * currSamplesPerBlock / getSampleRate());

            retinfo.incomingMs = estimateIncomingLatencyMs(*remote, remote->buffertimeMs);
            retinfo.outgoingMs = /* unknwon_remote_output_latency + */  retinfo.totalRoundtripMs - retinfo.incomingMs;
            retinfo.jitterMs =  2 * remote->fillRatioSlow.s2xx * buftimeMs; // can't find a good estimate for this yet
            retinfo.legacy = true;
        }

        return true;
    }
    return false;          
}


bool SonobusAudioProcessor::isRemotePeerLatencyTestActive(int index)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->activeLatencyTest;
    }
    return false;      
}


bool SonobusAudioProcessor::isAnyRemotePeerRecording() const
{
    const ScopedReadLock sl (mCoreLock);
    for (int index=0; index < mRemotePeers.size(); ++index) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (remote->remoteIsRecording) return true;
    }
    return false;
}


bool  SonobusAudioProcessor::isRemotePeerRecording(int index) const
{
    const ScopedReadLock sl (mCoreLock);
    if (index > 0 && index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->remoteIsRecording;
    }
    return false;
}


bool SonobusAudioProcessor::startRemotePeerLatencyTest(int index, float durationsec)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (!remote->activeLatencyTest) {
            // invite remote's echosource to send to our latency sink

            remote->latencysink->uninvite_all();
            remote->latencysink->reset();
            remote->latencysource->remove_all();

            remote->latencysink->invite_source(remote->endpoint, remote->remoteSourceId+ECHO_ID_OFFSET, endpoint_send);
            
            // start our latency source sending to remote's echosink
            remote->latencysource->add_sink(remote->endpoint, remote->remoteSinkId+ECHO_ID_OFFSET, endpoint_send);            
            remote->latencysource->start();
            
#if 1
            remote->latencyMeasurer->measurementCount = 10000;
            //remote->latencyMeasurer->initializeWithThreshold(-50.0f);
            remote->latencyMeasurer->overrideThreshold = 0.2f;
            remote->latencyMeasurer->noiseMeasureTime = 0.2f;
            remote->latencyMeasurer->toggle(true);

#endif
            remote->hasRealLatency = false;
            remote->activeLatencyTest = true;
        }
        return true;
    }
    return false;
}


bool SonobusAudioProcessor::stopRemotePeerLatencyTest(int index)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (remote->activeLatencyTest) {
            // uninvite remote's echosource
            remote->latencysink->uninvite_all();
            
            // stop our latency source sending to anyone
            remote->latencysource->remove_all();
            remote->latencysource->stop();

            remote->activeLatencyTest = false;            
        }
        return true;
    }
    return false;          
}


void SonobusAudioProcessor::setRemotePeerSendActive(int index, bool active)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        if (active) {
            remote->sendAllowCache = true;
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
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->sendActive;
    }
    return false;        
}


void SonobusAudioProcessor::setRemotePeerConnected(int index, bool active)
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        remote->connected = active;
    }
}


bool SonobusAudioProcessor::getRemotePeerConnected(int index) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        return remote->connected;
    }
    return false;        
}


bool SonobusAudioProcessor::getRemotePeerAddressInfo(int index, String & rethost, int & retport) const
{
    const ScopedReadLock sl (mCoreLock);        
    if (index < mRemotePeers.size()) {
        RemotePeer * remote = mRemotePeers.getUnchecked(index);
        rethost = remote->endpoint->ipaddr;
        retport = remote->endpoint->port;
        return true;
    }    
    return false;
}


SonobusAudioProcessor::RemotePeer *  SonobusAudioProcessor::findRemotePeer(EndpointState * endpoint, int32_t ourId)
{
    const ScopedReadLock sl (mCoreLock);        

    RemotePeer * retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && (ourId < 0 || s->ourId == ourId)) {
            retpeer = s;
            break;
        }
    }
        
    return retpeer;        
}


SonobusAudioProcessor::RemotePeer *  SonobusAudioProcessor::findRemotePeerByRemoteSourceId(EndpointState * endpoint, int32_t sourceId)
{
    const ScopedReadLock sl (mCoreLock);        

    RemotePeer * retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->remoteSourceId == sourceId) {
            retpeer = s;
            break;
        }
    }
        
    return retpeer;        
}


SonobusAudioProcessor::RemotePeer *  SonobusAudioProcessor::findRemotePeerByRemoteSinkId(EndpointState * endpoint, int32_t sinkId)
{
    const ScopedReadLock sl (mCoreLock);        

    RemotePeer * retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->remoteSinkId == sinkId) {
            retpeer = s;
            break;
        }
    }
        
    return retpeer;        
}


SonobusAudioProcessor::RemotePeer *  SonobusAudioProcessor::findRemotePeerByEchoId(EndpointState * endpoint, int32_t echoId)
{
    const ScopedReadLock sl (mCoreLock);        

    RemotePeer * retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId+ECHO_ID_OFFSET == echoId) {
            retpeer = s;
            break;
        }
    }
        
    return retpeer;        
}


SonobusAudioProcessor::RemotePeer *  SonobusAudioProcessor::findRemotePeerByLatencyId(EndpointState * endpoint, int32_t latId)
{
    const ScopedReadLock sl (mCoreLock);        

    RemotePeer * retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId+LATENCY_ID_OFFSET == latId) {
            retpeer = s;
            break;
        }
    }
        
    return retpeer;        
}


void SonobusAudioProcessor::configurePeerAooStreams(RemotePeer& peer)
{
    int32_t playoutConcealment = 1;
    peer.oursink->set_option(aoo_opt_playout_concealment, AOO_ARG(playoutConcealment));
    peer.updatePlayoutDrain();
    peer.sharedWetSinkBlockSize = currSamplesPerBlock;
    peer.oursink->setup(getSampleRate(), peer.sharedWetSinkBlockSize, getMainBusNumOutputChannels());
    peer.sharedWetSink->setup(getSampleRate(), peer.sharedWetSinkBlockSize, 2);
    peer.sharedWetSink->set_buffersize(jmax(20, (int)peer.buffertimeMs));
    peer.oursink->set_buffersize(peer.buffertimeMs);

    int32_t flags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    peer.oursink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));

    peer.sendChannels = jmax(1, peer.sendChannels);

    setupSourceFormat(&peer, peer.oursource.get());
    float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * currSamplesPerBlock / getSampleRate());
    peer.oursource->setup(getSampleRate(), currSamplesPerBlock, peer.sendChannels);
    peer.oursource->set_buffersize(sendbufsize);
    peer.oursource->set_packetsize(peer.packetsize);

    setupSourceFormat(&peer, peer.latencysource.get(), true);
    peer.latencysource->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.latencysource->set_packetsize(peer.packetsize);
    setupSourceFormat(&peer, peer.echosource.get(), true);
    peer.echosource->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.echosource->set_buffersize(1000.0f * currSamplesPerBlock / getSampleRate());
    peer.echosource->set_packetsize(peer.packetsize);

    peer.latencysink->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.echosink->setup(getSampleRate(), currSamplesPerBlock, 1);

    peer.latencysink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));
    peer.echosink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));

    peer.latencysink->set_buffersize(peer.buffertimeMs);
    peer.echosink->set_buffersize(peer.buffertimeMs);

    // never dynamic resampling the latency and echo ones
    peer.latencysink->set_dynamic_resampling(0);
    peer.echosink->set_dynamic_resampling(0);
    peer.latencysource->set_dynamic_resampling(0);
    peer.echosource->set_dynamic_resampling(0);

    peer.oursource->set_ping_interval(2000);
    peer.latencysource->set_ping_interval(2000);
    peer.echosource->set_ping_interval(2000);

    peer.oursource->set_respect_codec_change_requests(!automaticSafeCodec.get());
    peer.latencysource->set_respect_codec_change_requests(!automaticSafeCodec.get());
    peer.echosource->set_respect_codec_change_requests(!automaticSafeCodec.get());

    peer.oursink->set_dynamic_resampling(mDynamicResampling.get() ? 1 : 0);
    peer.oursource->set_dynamic_resampling(mDynamicResampling.get() ? 1 : 0);
}


SonobusAudioProcessor::RemotePeer * SonobusAudioProcessor::doAddRemotePeerIfNecessary(EndpointState * endpoint, int32_t ourId, const String & username, const String & groupname)
{
    const ScopedWriteLock sl (mCoreLock);

    RemotePeer * retpeer = nullptr;
    bool doadd = true;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint
            && (username.isEmpty() || s->userName.isEmpty() || (s->userName == username && s->groupName == groupname))) {
            doadd = false;
            retpeer = s;
            break;
        }
    }

    
    if (doadd) {
        // find fresh id
        const int32_t newid = RoomReconnectState::allocateFreshPeerId(mNextPeerId, AOO_ID_NONE,
            [this](int32_t candidate) {
                for (auto* s : mRemotePeers) {
                    if (s && s->ourId == candidate)
                        return true;
                }
                return false;
            });
        
        adjustRemoteSendMatrix(mRemotePeers.size(), false);

        retpeer = new RemotePeer(endpoint, newid);


        retpeer->userName = username;
        retpeer->groupName = groupname;
        
        retpeer->buffertimeMs = mBufferTime.get() * 1000.0f;
        retpeer->formatIndex = mDefaultAudioFormatIndex;
        retpeer->autosizeBufferMode = (AutoNetBufferMode) defaultAutoNetbufMode;

        retpeer->resetDroptime = Time::getMillisecondCounterHiRes();
        retpeer->fastDropRate.resetInitVal(0.0f);

        // default
        retpeer->numChanGroups = 1;
        retpeer->chanGroups[0].params.numChannels = 0;
        retpeer->chanGroups[0].params.gain = 1.0f;

        retpeer->gain = mDefUserLevel.get();

        retpeer->sendAllow = !mMainSendMute.get();
        auto preserved = mPreservedPeerRebuildStates.take(groupname.toStdString(), username.toStdString());
        if (preserved && preserved->receiveInsert)
            retpeer->receiveInsert = std::move(preserved->receiveInsert);
        findAndLoadCacheForPeer(retpeer);
        if (preserved) {
            retpeer->soloed = preserved->soloed;
            retpeer->sharedReverbTapMode.store(preserved->sharedReverbTapMode, std::memory_order_relaxed);
            retpeer->autosizeBufferMode = static_cast<AutoNetBufferMode>(preserved->autosizeBufferMode);
        }

        retpeer->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
        if (preserved) {
            retpeer->buffertimeMs = RoomReconnectState::bufferTimeAfterRebuild(retpeer->netBufAutoBaseline,
                retpeer->autosizeBufferMode == AutoNetBufferModeOff, preserved->fixedBufferTimeMs);
        } else {
            retpeer->buffertimeMs = (retpeer->autosizeBufferMode == AutoNetBufferModeInitAuto
                                 || retpeer->autosizeBufferMode == AutoNetBufferModeAutoFull)
                ? retpeer->netBufAutoBaseline
                : jmax(retpeer->buffertimeMs, retpeer->netBufAutoBaseline);
        }

        retpeer->resetSafetyMuted = retpeer->buffertimeMs < 3.0f;
        retpeer->blockedUs = false;

        retpeer->nominalSendChannels = mSendChannels.get();
        retpeer->sendChannels = mSendChannels.get() <= 0 ? getActiveSendChannelCount() : mSendChannels.get() + (mSendMet.get() ? 1 : 0);

        configurePeerAooStreams(*retpeer);

        //retpeer->latencyProcessor.reset(new MTDM(getSampleRate()));
        retpeer->latencyMeasurer.reset(new LatencyMeasurer());

        
        retpeer->prepareWorkBuffer(getMainBusNumOutputChannels(), currSamplesPerBlock);
        retpeer->receiveInsert->prepare(getSampleRate(), currSamplesPerBlock);

        int outchannels = getMainBusNumOutputChannels();
        
        retpeer->recvMeterSource.resize (outchannels, meterRmsWindow);
        retpeer->sendMeterSource.resize (retpeer->sendChannels, meterRmsWindow);
        retpeer->mixerLoudnessMeter.prepare(getSampleRate() > 0.0 ? getSampleRate() : 48000.0);

        retpeer->recvAllow = preserved ? preserved->recvAllow : !mMainRecvMute.get();
        retpeer->recvAllowCache = true;
        
        retpeer->lastSendPingTimeMs = Time::getMillisecondCounterHiRes() - PEER_PING_INTERVAL_MS/2; // so that first ping doesn't happen immediately
        retpeer->haveSentFirstPeerInfo = false;

        // SonoRoom: apply active session profile (Chat raises jitter baseline, disables reserve drain).
        applySessionModeProfileToPeer(retpeer, RoomSessionMode::profileFor(getSessionMode()),
                                      getSessionMode() == RoomSessionMode::Mode::Chat, false, false);

        //retpeer->chanGroups[0].init(getSampleRate());
        for (auto chgrpi = 0; /*chgrpi < s->numChanGroups && */ chgrpi < MAX_CHANGROUPS; ++chgrpi) {
            retpeer->chanGroups[chgrpi].init(getSampleRate());
        };


        // now add it, once initialized
        mRemotePeers.add(retpeer);

        if (preserved) {
            mAnythingSoloed = hasActiveSolo();
        }

        //updateRemotePeerUserFormat(mRemotePeers.size()-1);

    }
    else if (retpeer) {
        DBG("Remote peer already exists, setting name and group");
        if (username.isNotEmpty() && retpeer->userName.isEmpty()) {
            // but set it's name and group
            retpeer->userName = username;
            retpeer->groupName = groupname;
            
            if (findAndLoadCacheForPeer(retpeer)) {
                retpeer->updatePlayoutDrain();
                
                setupSourceFormat(retpeer, retpeer->oursource.get());
                setupSourceFormat(retpeer, retpeer->latencysource.get(), true);
                setupSourceFormat(retpeer, retpeer->echosource.get(), true);

                retpeer->oursink->set_buffersize(retpeer->buffertimeMs);
                retpeer->latencysink->set_buffersize(retpeer->buffertimeMs);
                retpeer->echosink->set_buffersize(retpeer->buffertimeMs);

                applySessionModeProfileToPeer(retpeer, RoomSessionMode::profileFor(getSessionMode()),
                                              getSessionMode() == RoomSessionMode::Mode::Chat, false, false);
                
                for (auto i=0; i < retpeer->numChanGroups && i < MAX_CHANGROUPS; ++i) {
                    retpeer->chanGroups[i].commitCompressorParams();
                    retpeer->chanGroups[i].commitExpanderParams();
                    retpeer->chanGroups[i].commitEqParams();
                }
            }

        }
    }
    
    return retpeer;    
}


void SonobusAudioProcessor::commitCacheForPeer(RemotePeer * retpeer)
{
    if (retpeer->userName.isEmpty()) {
        DBG("username empty, can't commit");
        return;
    }

    PeerStateCache newcache;
    newcache.netbuf = retpeer->buffertimeMs;
    newcache.netbufauto = retpeer->autosizeBufferMode;
    newcache.name = retpeer->userName;
    newcache.sendFormat = retpeer->formatIndex;
    if (retpeer->groupName.isNotEmpty()) {
        if (retpeer->sendAllowCache)
            mSendDisabledRoomPeers.erase(getRoomPeerKey(*retpeer));
        else
            mSendDisabledRoomPeers.insert(getRoomPeerKey(*retpeer));
    }
    newcache.numChanGroups = retpeer->numChanGroups;
    newcache.mainGain = retpeer->gain;
    newcache.numMultiChanGroups = retpeer->lastMultiNumChanGroups;
    newcache.modifiedChanGroups = retpeer->modifiedMultiChanGroups;
    newcache.orderPriority = retpeer->orderPriority;

    for (int i=0; i < retpeer->numChanGroups && i < MAX_CHANGROUPS; ++i) {
        newcache.channelGroupParams[i] = retpeer->chanGroups[i].params;
    }
    for (int i=0; i < retpeer->lastMultiNumChanGroups && i < MAX_CHANGROUPS; ++i) {
        newcache.channelGroupMultiParams[i] = retpeer->lastMultiChanParams[i];
    }

    newcache.sharedReverbTapMode = (int)retpeer->sharedReverbTapMode.load(std::memory_order_relaxed);
    newcache.lastUsedTimeMs = Time::currentTimeMillis();
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && mm->isThisTheMessageThread())
        captureReceiveInsertSnapshot(retpeer);
    newcache.receiveInsertSlots = getPeerReceiveInsertSnapshot(retpeer);

    {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        PeerStateCacheMap::iterator found = mPeerStateCacheMap.find(retpeer->userName);
        if (found != mPeerStateCacheMap.end()) {
            found->second = newcache;
        } else {
            mPeerStateCacheMap.insert(PeerStateCacheMap::value_type(retpeer->userName, newcache));
            roomeffectpresets::evictLeastRecentlyUsed(mPeerStateCacheMap, 64,
                [](const PeerStateCacheMap::value_type& entry) { return entry.second.lastUsedTimeMs; });
        }
    }
    markPersistentStateDirty();
}


bool SonobusAudioProcessor::findAndLoadCacheForPeer(RemotePeer * retpeer)
{
    if (retpeer->userName.isEmpty()) {
        DBG("username empty, can't match");
        return false;
    }
    
    if (retpeer->groupName.isNotEmpty() && mSendDisabledRoomPeers.count(getRoomPeerKey(*retpeer)) != 0) {
        retpeer->sendAllowCache = false;
        retpeer->sendAllow = false;
        retpeer->sendActive = false;
        retpeer->oursource->stop();
    }

    // look for current peer by user name in peer cache and apply settings
    PeerStateCache cache;
    bool foundCache = false;
    {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        PeerStateCacheMap::iterator found = mPeerStateCacheMap.find(retpeer->userName);
        if (found == mPeerStateCacheMap.end()) {
            // no exact match, look for ones starting with the same beginning
            String namebase = retpeer->userName;
            StringArray nametoks = StringArray::fromTokens(retpeer->userName, false);
            if (nametoks.size() > 1) {
                nametoks.remove(nametoks.size()-1);
                namebase = nametoks.joinIntoString(" ").trim();
            }

            for (PeerStateCacheMap::iterator iter = mPeerStateCacheMap.begin(); iter != mPeerStateCacheMap.end(); ++iter) {
                if (iter->first.startsWith(namebase)) {
                    // close match
                    DBG("Found close peer match: " << namebase << "  with cachename: " << iter->first);
                    found = iter;
                    break;
                }
            }
        }
        else {
            DBG("Found exact peer match: " << retpeer->userName);
        }

        if (found != mPeerStateCacheMap.end()) {
            found->second.lastUsedTimeMs = Time::currentTimeMillis();
            cache = found->second;
            foundCache = true;
        }
    }

    if (foundCache) {
        retpeer->autosizeBufferMode = (AutoNetBufferMode) cache.netbufauto;
        retpeer->buffertimeMs = cache.netbuf;
        retpeer->formatIndex = cache.sendFormat;
        retpeer->numChanGroups = cache.numChanGroups; // restore this?
        retpeer->gain = cache.mainGain;
        retpeer->lastMultiNumChanGroups = cache.numMultiChanGroups;
        retpeer->modifiedChanGroups = retpeer->modifiedMultiChanGroups = cache.modifiedChanGroups;
        retpeer->orderPriority  = cache.orderPriority;
        retpeer->sharedReverbTapMode.store((uint8_t)jlimit(0, 2, cache.sharedReverbTapMode), std::memory_order_relaxed);


        for (int i=0; i < retpeer->numChanGroups  && i < MAX_CHANGROUPS; ++i) {
            retpeer->chanGroups[i].params = cache.channelGroupParams[i];
        }

        for (int i=0; i < retpeer->lastMultiNumChanGroups  && i < MAX_CHANGROUPS; ++i) {
            retpeer->lastMultiChanParams[i] = cache.channelGroupMultiParams[i];
        }

        if (!cache.receiveInsertSlots.empty() && retpeer->receiveInsert
            && retpeer->receiveInsert->occupiedCount() == 0) {
            auto slots = cache.receiveInsertSlots;
            {
                std::lock_guard<std::mutex> guard(retpeer->receiveInsertSnapshotMutex);
                retpeer->receiveInsertSnapshot = slots;
            }
            retpeer->receiveInsertGeneration->fetch_add(1);
            restoreInsertChainAsync(retpeer->receiveInsert, std::move(slots),
                                    retpeer->receiveInsertAlive, retpeer->receiveInsertGeneration, nullptr);
        }

        sendRemotePeerInfoUpdate(-1, retpeer); // send to this peer

        markPersistentStateDirty();
        return true;
    }
    return false;
}


SonobusAudioProcessor::RoomPeerKey SonobusAudioProcessor::getRoomPeerKey(const RemotePeer& peer) const
{
    return {mServerEndpoint->ipaddr, mServerEndpoint->port, peer.groupName, peer.userName};
}


bool SonobusAudioProcessor::doRemoveRemotePeerIfNecessary(EndpointState * endpoint, int32_t ourId)
{
    const ScopedReadLock sl (mCoreLock);

    bool didremove = false;
    OwnedArray<RemotePeer> removed;

    int i=0;
    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId == ourId) {
            didremove = true;
            commitCacheForPeer(s);

            {
                const ScopedWriteLock slw (mCoreLock);
                removed.add(mRemotePeers.removeAndReturn(i));
            }
            break;
        }
        ++i;
    }
    
    return didremove;
    
}


bool SonobusAudioProcessor::isAnythingRoutedToPeer(int index) const
{
    bool ret = false;

    for (int i=0; i < mRemotePeers.size(); ++i) {
        if (mRemoteSendMatrix[i][index]) {
            ret = true;
            break;
        }
    }

    return ret;
}


////

bool SonobusAudioProcessor::formatInfoToAooFormat(const AudioCodecFormatInfo & info, int channels, aoo_format_storage & retformat) {
        const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
        const bool chatMode = sessionProfile.mode == RoomSessionMode::Mode::Chat;

        if (info.codec == CodecPCM && !chatMode) {
            aoo_format_pcm *fmt = (aoo_format_pcm *)&retformat;
            fmt->header.codec = AOO_CODEC_PCM;
            fmt->header.blocksize = jmax<std::int32_t>(currSamplesPerBlock, info.min_preferred_blocksize);
            fmt->header.samplerate = getSampleRate();
            fmt->header.nchannels = channels;
            fmt->bitdepth = info.bitdepth == 2 ? AOO_PCM_INT16 : info.bitdepth == 3 ? AOO_PCM_INT24 : info.bitdepth == 4 ? AOO_PCM_FLOAT32 : info.bitdepth == 8 ? AOO_PCM_FLOAT64 : AOO_PCM_INT16;

            return true;
        }

        // Chat mode: never send PCM, stay within Opus 96-128 kbps, and use 20 ms frames.
        const AudioCodecFormatInfo * selected = &info;
        AudioCodecFormatInfo chatFallback(128000, 10, 0, 960);
        if (chatMode) {
            const bool keepOpus = info.codec == CodecOpus
                && info.bitrate >= 96000 && info.bitrate <= 128000;
            if (!keepOpus) {
                if (isPositiveAndBelow(RoomCodecPolicy::kOpus128Index, mAudioFormats.size()))
                    selected = &mAudioFormats.getReference(RoomCodecPolicy::kOpus128Index);
                else
                    selected = &chatFallback;
            }
        }

        if (selected->codec == CodecOpus) {
            aoo_format_opus *fmt = (aoo_format_opus *)&retformat;
            fmt->header.codec = AOO_CODEC_OPUS;
            int blocksize = jmax<int>(currSamplesPerBlock, selected->min_preferred_blocksize);
            if (chatMode) {
                const int chatBlock = jmax(sessionProfile.opusMinPreferredBlockSize,
                                           static_cast<int>(std::lround(getSampleRate() / 50.0)));
                blocksize = jmax(blocksize, chatBlock);
            }
            fmt->header.blocksize = blocksize;
            fmt->header.samplerate = getSampleRate();
            fmt->header.nchannels = channels;
            fmt->bitrate = selected->bitrate * fmt->header.nchannels;
            fmt->complexity = selected->complexity;
            fmt->signal_type = selected->signal_type;
            fmt->application_type = (chatMode && sessionProfile.opusApplicationType == 1)
                ? OPUS_APPLICATION_AUDIO : OPUS_APPLICATION_RESTRICTED_LOWDELAY;
            // Chat mode: enable Opus 1.5+ DRED/Deep PLC speech recovery. Music/
            // low-latency mode keeps the original codec path with all fields off.
            if (chatMode && sessionProfile.opusDredEnabled) {
                fmt->dred_duration = sessionProfile.opusDredDuration;
                fmt->packet_loss_perc = sessionProfile.opusPacketLossPerc;
                fmt->inband_fec = sessionProfile.opusInbandFec;
                fmt->decoder_complexity = sessionProfile.opusDecoderComplexity;
            } else {
                fmt->dred_duration = 0;
                fmt->packet_loss_perc = 0;
                fmt->inband_fec = 0;
                fmt->decoder_complexity = 0;
            }
            //fmt->application_type = OPUS_APPLICATION_AUDIO;
            
            return true;
        }
    
    return false;
}


    
    
void SonobusAudioProcessor::setupSourceFormat(SonobusAudioProcessor::RemotePeer * peer, aoo::isource * source, bool latencymode)
{
    // have choice and parameters
    const int formatIndex = getSafeCodecFormat((!peer || peer->formatIndex < 0) ? mDefaultAudioFormatIndex : peer->formatIndex);
    const AudioCodecFormatInfo & info =  mAudioFormats.getReference(formatIndex);
    
    aoo_format_storage f;
    int channels = latencymode ? 1  :  peer ? peer->sendChannels : getMainBusNumInputChannels();
    
    if (formatInfoToAooFormat(info, channels, f)) {        
        source->set_format(f.header);        
    }
}


ValueTree SonobusAudioProcessor::getSendUserFormatLayoutTree()
{
    // get userformat from send info
    ValueTree fmttree(channelLayoutsKey);

    if (mSendChannels.get() == 1 || mSendChannels.get() == 2) {
        // not multichannel, this is a mixdown (plus dedicated metronome channel if enabled)
        ChannelGroupParams tmpgrp;
        tmpgrp.chanStartIndex = 0;
        tmpgrp.numChannels = mSendChannels.get();
        fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
        if (mSendMet.get()) {
            ChannelGroupParams metgrp = mMetChannelGroup.params;
            metgrp.chanStartIndex = mSendChannels.get();
            metgrp.numChannels = 1;
            metgrp.isMetronome = true;
            fmttree.appendChild(metgrp.getChannelLayoutValueTree(), nullptr);
        }
    }
    else {
        int chstart = 0;
        for (int i=0; i < mInputChannelGroupCount; ++i) {
            ChannelGroupParams tmpgrp = mInputChannelGroups[i].params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);

            chstart += tmpgrp.numChannels;
        }
        // add met and file playback and soundboard if necessary
        if (mSendMet.get()) {
            ChannelGroupParams tmpgrp = mMetChannelGroup.params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
        if (mSendPlaybackAudio.get()) {
            ChannelGroupParams tmpgrp = mFilePlaybackChannelGroup.params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
        if (mSendSoundboardAudio.get()) {
            ChannelGroupParams tmpgrp = soundboardChannelProcessor->getChannelGroupParams();
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
    }

    return fmttree;
}


void SonobusAudioProcessor::setupSourceUserFormat(RemotePeer * peer, aoo::isource * source)
{
    // get userformat from send info
    ValueTree fmttree = getSendUserFormatLayoutTree();

    MemoryBlock destData;
    MemoryOutputStream stream(destData, false);

    DBG("setup source user format data: " << fmttree.toXmlString());

    fmttree.writeToStream(stream);

    source->set_userformat(destData.getData(), (int32_t) destData.getSize());
}


void SonobusAudioProcessor::updateRemotePeerUserFormat(int index, RemotePeer * onlypeer)
{
    // get userformat from send info
    ValueTree fmttree = getSendUserFormatLayoutTree();

    MemoryBlock destData;
    MemoryOutputStream stream(destData, false);

    DBG("format data: " << fmttree.toXmlString());

    fmttree.writeToStream(stream);

    char buf[AOO_MAXPACKETSIZE];


    if (destData.getSize() > AOO_MAXPACKETSIZE - 100) {
        DBG("Info too big for packet!");
        return;
    }


    const ScopedReadLock sl (mCoreLock);
    for (int i=0;  i < mRemotePeers.size(); ++i) {
        auto * peer = mRemotePeers.getUnchecked(i);
        if (index >= 0 && index != i) continue;
        if (onlypeer && onlypeer != peer) continue;

        osc::OutboundPacketStream msg(buf, sizeof(buf));

        try {
            msg << osc::BeginMessage(SONOBUS_FULLMSG_LAYOUTINFO)
            << peer->remoteSinkId
            << osc::Blob(destData.getData(), (int) destData.getSize())
            << osc::EndMessage;
        } catch (const osc::Exception& e){
            DBG("exception in osc LAYOUTINFO: " << e.what());
            continue;
        }

        DBG("Sending channellayout message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t) msg.Size());

        if (onlypeer && onlypeer == peer) break;
        if (index >= 0 && index == i) break;
    }

}


void SonobusAudioProcessor::restoreLayoutFormatForPeer(RemotePeer * remote, bool resetmulti)
{
    DBG("Restoring layout userformat for peer" );
    remote->numChanGroups = remote->origNumChanGroups;

    for (int i=0; i < MAX_CHANGROUPS && i < remote->numChanGroups; ++i) {
        remote->chanGroups[i].params = remote->origChanParams[i];

        // possibly reset monitoring pan
        if (remote->chanGroups[i].params.numChannels > remote->chanGroups[i].params.panDestChannels) {
            // set the monDestChannel count to be equal (but not more than total output channels)
            remote->chanGroups[i].params.panDestChannels = jmin(remote->chanGroups[i].params.numChannels, getTotalNumOutputChannels());
            remote->chanGroups[i].params.panDestStartIndex = jmax(0, jmin(remote->chanGroups[i].params.panDestStartIndex,
                                                                          getTotalNumOutputChannels() - remote->chanGroups[i].params.panDestChannels));
        }

        remote->chanGroups[i].commitAllParams();
    }

    remote->modifiedChanGroups = false;
    if (resetmulti) {
        remote->modifiedMultiChanGroups = false;
    }
}


void SonobusAudioProcessor::applyLayoutFormatToPeer(RemotePeer * remote, const ValueTree & valtree)
{
    DBG("Got layout userformat for peer: " << valtree.toXmlString());


    // apply this valtree to the channelgroups for this peer
    for (int i=0; i < valtree.getNumChildren(); ++i) {
        const auto & child = valtree.getChild(i);
        if (i < MAX_CHANGROUPS) {
            // first copy from our active
            remote->origChanParams[i] = remote->chanGroups[i].params;
            // then override with stuff from value tree
            remote->origChanParams[i].setFromChannelLayoutValueTree(child);
        }
    }

    remote->origNumChanGroups = jmin(valtree.getNumChildren(), MAX_CHANGROUPS);

    // check conditions for applying these changes
    bool doapply = !remote->modifiedChanGroups;

    int origchans = 0;
    for (int i=0; i < remote->origNumChanGroups; ++i) {
        origchans += remote->origChanParams[i].numChannels;
    }

    int modchans = 0;
    for (int i=0; i < remote->numChanGroups; ++i) {
        modchans += remote->chanGroups[i].params.numChannels;
    }

    // if the total number of channels changed do apply
    if (modchans != origchans) {
        doapply = true;
    }

    // if the new source (origchans) is now <= 2 and previously it was more
    // save our old one to multichan state for possible later restore
    if (origchans <= 2 && modchans > 2 && remote->modifiedMultiChanGroups) {
        DBG("Saving last multchan");
        for (int i=0; i < remote->numChanGroups; ++i) {
            remote->lastMultiChanParams[i] = remote->chanGroups[i].params;
        }
        remote->lastMultiNumChanGroups = remote->numChanGroups;
    }
    else if (origchans > 2 && modchans <= 2 && remote->lastMultiNumChanGroups > 0 && remote->modifiedMultiChanGroups) {
        // if it's now switched from mono/stereo to multichannel, possibly restore last multichanparams
        int multchans = 0;
        for (int i=0; i < remote->lastMultiNumChanGroups; ++i) {
            multchans += remote->lastMultiChanParams[i].numChannels;
        }

        if (multchans == origchans) {
            DBG("Restoring last saved multichannel");
            for (int i=0; i < remote->numChanGroups; ++i) {
                remote->chanGroups[i].params = remote->lastMultiChanParams[i];
                remote->chanGroups[i].commitAllParams();
            }
            remote->numChanGroups = remote->lastMultiNumChanGroups;
            remote->modifiedChanGroups = true;
            doapply = false;
        }
    }


    if (doapply) {
        restoreLayoutFormatForPeer(remote);
    }
}


void SonobusAudioProcessor::ServerReconnectTimer::timerCallback()
{
    if (!processor.isConnectedToServer() && !processor.mPendingReconnect) {
        AooServerConnectionInfo room;
        {
            const ScopedLock lock(processor.mClientLock);
            room = processor.mJoinedConnectionInfo;
        }
        nextDelayMs = jmin(30000, nextDelayMs * 2);
        startTimer(nextDelayMs);
        processor.connectAndJoinRoom(room);
    }
    else if (processor.isConnectedToServer()){
        processor.mRecoveringFromServerLoss = false;

        stopTimer();
    }
}


bool SonobusAudioProcessor::reconnectToMostRecent()
{
    Array<AooServerConnectionInfo> recents;
    getRecentServerConnectionInfos(recents);
    return !recents.isEmpty() && connectAndJoinRoom(recents.getReference(0));
}


bool SonobusAudioProcessor::connectAndJoinRoom(const AooServerConnectionInfo & info)
{
    // AOO peer messages carry both names, plus addresses and OSC framing.
    constexpr size_t maxCombinedNameBytes = AOO_MAXPACKETSIZE - 256;
    if (!mAooClient || info.serverHost.isEmpty() || info.userName.trim().isEmpty()
        || info.userName.getNumBytesAsUTF8() + info.groupName.getNumBytesAsUTF8() > maxCombinedNameBytes) {
        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, false,
                             TRANS("The saved connection is invalid or its names are too long for the server protocol."), true);
        return false;
    }

    mPendingReconnectInfo = info;
    mPendingReconnect = true;
    if (sendServerConnect(info.serverHost, info.serverPort, info.userName, info.userPassword))
        return true;

    mPendingReconnect = false;
    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, false,
                         TRANS("Could not reconnect to the saved server."), true);
    return false;
}


