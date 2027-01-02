// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "RoomAooSinkDispatch.h"
#include "SonobusPluginProcessorInternal.h"

#if !JUCE_WINDOWS
#include <cerrno>
#endif

using namespace SonoAudio;

void SonobusAudioProcessor::initializeAoo(int udpPort)
{
    int udpport = udpPort; // defaults to letting system choose it  // DEFAULT_UDP_PORT;

    // we have both an AOO source and sink

    aoo_initialize();

    const ScopedWriteLock sl(mCoreLock);

    sharedReverbDestinations.clear();
    sharedReverbSourceRunning = false;
    markSharedReverbDestinationsDirty();

    // mAooSink.reset(aoo::isink::create(1));

    mAooDummySource.reset(aoo::isource::create(0));
    aoo::isource::pointer oldSharedReverbSource;
    aoo::isource::pointer newSharedReverbSource(aoo::isource::create(sharedWetSourceId));
    if (newSharedReverbSource) {
        newSharedReverbSource->set_packetsize(600);
        newSharedReverbSource->set_respect_codec_change_requests(false);
    }
    mAudioPeerRoster.withControlSwap([&] {
        oldSharedReverbSource = std::move(sharedReverbSource);
        sharedReverbSource = std::move(newSharedReverbSource);
        sharedReverbSourceAudio.store(sharedReverbSource.get(), std::memory_order_release);
    });
    if (getSampleRate() > 0 && currSamplesPerBlock > 0)
        setupSharedReverbSource(getSampleRate(), currSamplesPerBlock);

    // mAooSink->set_buffersize(mBufferTime.get()); // ms
    // mAooSource->set_buffersize(mBufferTime.get()); // ms

    // mAooSink->set_packetsize(1024);
    // mAooSource->set_packetsize(1024);

    mUdpSocket = std::make_unique<DatagramSocket>(
        false, SocketOptions{}.withSendBufferSize(1048576).withReceiveBufferSize(1048576));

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
    } else {
        // system assigned
        if (!mUdpSocket->bindToPort(0)) {
            DBG("Error binding to any udp port!");
        } else {
            udpport = mUdpSocket->getBoundPort();
            DBG("Bound system chosen udp port to " << udpport);
        }
    }

    mUdpLocalPort = udpport;
    // SonoRoom: mark real-time audio UDP socket with DSCP EF (46) for WMM/router low-latency queuing
    sonoroom::applyLowLatencyDscp(mUdpSocket->getRawSocketHandle());

    // mLocalIPAddress = IPAddress::getLocalAddress();

    auto addresses = IPAddress::getAllAddresses(false);
    for (auto& a : addresses) {
        if (a != IPAddress::local(false)) {
            mLocalIPAddress = a;
            break;
        }
    }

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
    int rtprio = 1;                  // all that is necessary

#if JUCE_WINDOWS
    // do not use startRealtimeThread() call because it triggers the whole process to be realtime, which we don't want
    mSendThread->startThread(Thread::Priority::highest);
    mRecvThread->startThread(Thread::Priority::highest);
#else
    if (!mSendThread->startRealtimeThread(
            juce::Thread::RealtimeOptions{}.withPriority(rtprio).withMaximumProcessingTimeMs(estWorkDurationMs))) {
        DBG("Send thread failed to start realtime: trying regular");
        mSendThread->startThread(Thread::Priority::highest);
    }

    if (!mRecvThread->startRealtimeThread(
            juce::Thread::RealtimeOptions{}.withPriority(rtprio).withMaximumProcessingTimeMs(estWorkDurationMs))) {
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

    if (mRecvThread)
        mRecvThread->signalThreadShouldExit();
    if (mSendThread)
        mSendThread->signalThreadShouldExit();
    if (mEventThread)
        mEventThread->signalThreadShouldExit();

    notifySendThread();
    notifyEventThread();

    // Shutdown socket first so RecvThread wakes immediately from waitUntilReady/recvfrom.
    if (mUdpSocket)
        mUdpSocket->shutdown();

    if (mAooClient) {
        mAooClient->disconnect();
        mAooClient->quit();
    }

    bool allStopped = true;
    if (mRecvThread) {
        DBG("waiting on recv thread to die");
        allStopped = mRecvThread->stopThread(2000) && allStopped;
    }
    if (mSendThread) {
        DBG("waiting on send thread to die");
        allStopped = mSendThread->stopThread(2000) && allStopped;
    }
    if (mEventThread) {
        DBG("waiting on event thread to die");
        allStopped = mEventThread->stopThread(2000) && allStopped;
    }
    if (mClientThread) {
        DBG("waiting on client thread to die");
        allStopped = mClientThread->stopThread(2000) && allStopped;
    }

    if (!preserveMetronome && mMetEnabled.get()) {
        mMetEnabled = false;
        if (auto* param = mState.getParameter(paramMetEnabled))
            param->setValueNotifyingHost(0.0f);
    }

    if (allStopped) {
        OwnedArray<RemotePeer> removedPeers;
        const ScopedWriteLock sl(mCoreLock);

        mAooClient.reset();
        mUdpSocket.reset();
        mServerEndpoint.reset();
        mAooDummySource.reset();
        for (auto* peer : mRemotePeers) {
            if (peer) {
                unregisterPeerRecorderStem(peer->recorderId);
                removedPeers.add(peer);
            }
        }
        mRemotePeers.clearQuick(false);
        mPeerDispatchIndex.clear();
        mKnownGroupPeerEndpoints.clear();
        publishAudioPeerRoster();
        {
            const ScopedLock epLock(mEndpointsLock);
            mEndpointTable.clear();
        }

        sharedReverbDestinations.clear();
        sharedReverbSourceRunning = false;
        sharedReverbRoom.clear();
        sharedReverbHost.clear();
        sharedReverbAvailable.store(false, std::memory_order_release);
        sharedReverbHosting.store(false, std::memory_order_release);
        sharedReverbHasHost.store(false, std::memory_order_release);
        markSharedReverbDestinationsDirty();

        mAnythingSoloed = mMainMonitorSolo.get();
    } else {
        DBG("WARNING: network thread failed to exit within 2000ms; skipping unsafe teardown");
        jassertfalse;
    }

    {
        const ScopedLock sl(mClientLock);
        mIsConnectedToServer = false;
        mSessionConnectionStamp = 0.0;
        mCurrentJoinedGroup.clear();
    }

    {
        const ScopedLock sl(mPublicGroupsLock);
        mPublicGroupInfos.clear();
        mWatchPublicGroups = false;
        mPublicGroupSnapshotReady = false;
    }

    notifySendThread();
}

void SonobusAudioProcessor::cleanupAoo()
{
    resetRoomLock(false);
    disconnectFromServer();
    resetAooClientEngine(false);
    stopAooServer();
}

void SonobusAudioProcessor::startAooServer()
{
    if (mAooServer)
        return;

    {
        const ScopedWriteLock sl(mCoreLock);
        int32_t err = 0;
        mAooServer.reset(aoo::net::iserver::create(10999, &err));

        if (!mAooServer || err != 0) {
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
        if (mServerThread) {
            mServerThread->stopThread(1000);
            mServerThread.reset();
        }

        const ScopedWriteLock sl(mCoreLock);
        mAooServer.reset();
    }
}

void SonobusAudioProcessor::setAooServerEnabled(bool enabled)
{
    mAooServerEnabled.store(enabled, std::memory_order_release);
    if (JUCEApplicationBase::isStandaloneApp()) {
        if (enabled)
            startAooServer();
        else
            stopAooServer();
    }
}

bool SonobusAudioProcessor::isAooServerRunning() const
{
    const ScopedReadLock sl(mCoreLock);
    return mAooServer != nullptr;
}

bool SonobusAudioProcessor::setCurrentUsername(const String& name)
{
    if (mIsConnectedToServer)
        return false;

    const ScopedLock lock(mCurrentUsernameLock);
    mCurrentUsername = name;
    return true;
}

bool SonobusAudioProcessor::connectToServer(const String& host, int port, const String& username, const String& passwd)
{
    if (!mAooClient || username.trim().isEmpty() || username.length() > AooServerConnectionInfo::maxNicknameLength)
        return false;
    if (!mCancellingReconnect && sendServerConnect(host, port, username, passwd))
        return true;

    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, false,
                         TRANS("A previous connection is still closing. Try again shortly."), false);
    return false;
}

bool SonobusAudioProcessor::sendServerConnect(const String& host, int port, const String& username,
                                              const String& passwd)
{
    const auto result = mAooClient->connect(host.toRawUTF8(), port, username.toRawUTF8(), passwd.toRawUTF8());
    if (result <= 0)
        return false;

    mMicTestLoopback = false;
    {
        const ScopedWriteLock sl(mCoreLock);
        if (!mRecoveringFromServerLoss.get() || mServerEndpoint->ipaddr != host || mServerEndpoint->port != port)
            removeAllRemotePeers();

        mServerEndpoint->setAddress(host, port);
    }

    {
        const ScopedLock lock(mCurrentUsernameLock);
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
    if (!mAooClient)
        return false;

    return mIsConnectedToServer;
}

bool SonobusAudioProcessor::disconnectFromServer()
{
    cancelInPlaceRoomRebuild();
    stopRecordingForSessionEnd();

    if (!mAooClient)
        return false;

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
    resetRoomLock(true);

    if (mMetEnabled.get()) {
        mMetEnabled = false;
        if (auto* param = mState.getParameter(paramMetEnabled))
            param->setValueNotifyingHost(0.0f);
    }

    {
        const ScopedLock sl(mClientLock);

        mIsConnectedToServer = false;
        mSessionConnectionStamp = 0.0;

        mCurrentJoinedGroup.clear();
    }

    {
        const ScopedLock sl(mPublicGroupsLock);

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
        return info.serverHost.isNotEmpty() && info.serverPort > 0 && info.userName.isNotEmpty() &&
               info.groupName.isNotEmpty();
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
    if (info.serverHost.isEmpty() || info.serverPort <= 0 || info.userName.trim().isEmpty() ||
        info.groupName.isEmpty()) {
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
                snapshot.sharedAux2SendGain = peer->sharedAux2SendGain.load(std::memory_order_relaxed);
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

static bool pruneExpiredRecentConnectionInfosArray(Array<AooServerConnectionInfo>& infos, int64 nowMs)
{
    bool removed = false;
    for (int i = infos.size(); --i >= 0;) {
        const auto timestamp = infos.getReference(i).timestamp;
        if (timestamp <= 0 || nowMs - timestamp > SonobusAudioProcessor::recentServerConnectionMaxAgeMs) {
            infos.remove(i);
            removed = true;
        }
    }
    return removed;
}

void SonobusAudioProcessor::pruneExpiredRecentServerConnectionInfos()
{
    bool removed = false;
    {
        const ScopedLock sl(mRecentsLock);
        removed = pruneExpiredRecentConnectionInfosArray(mRecentConnectionInfos, Time::currentTimeMillis());
    }
    if (removed)
        markPersistentStateDirty();
}

void SonobusAudioProcessor::addRecentServerConnectionInfo(const AooServerConnectionInfo& cinfo)
{
    bool changed = false;
    {
        const ScopedLock sl(mRecentsLock);
        const int64 nowMs = Time::currentTimeMillis();
        changed = pruneExpiredRecentConnectionInfosArray(mRecentConnectionInfos, nowMs);

        AooServerConnectionInfo info = cinfo;
        if (info.timestamp <= 0)
            info.timestamp = nowMs;

        if (nowMs - info.timestamp <= recentServerConnectionMaxAgeMs) {
            // look for existing match, and update timestamp/title if found, otherwise add to end
            const int index = mRecentConnectionInfos.indexOf(info);
            if (index >= 0) {
                auto& existing = mRecentConnectionInfos.getReference(index);
                existing.timestamp = info.timestamp;
                existing.roomTitle = info.roomTitle;
            } else {
                mRecentConnectionInfos.add(info);
            }
            changed = true;

            // resort so most recent is first
            mRecentConnectionInfos.sort();

            // limit to the fixed cap
            if (mRecentConnectionInfos.size() > maxRecentServerConnectionInfos) {
                mRecentConnectionInfos.removeRange(maxRecentServerConnectionInfos,
                                                   mRecentConnectionInfos.size() - maxRecentServerConnectionInfos);
            }
        }
    }
    if (changed)
        markPersistentStateDirty();
}

int SonobusAudioProcessor::getRecentServerConnectionInfos(Array<AooServerConnectionInfo>& retarray)
{
    bool changed = false;
    {
        const ScopedLock sl(mRecentsLock);
        changed = pruneExpiredRecentConnectionInfosArray(mRecentConnectionInfos, Time::currentTimeMillis());
        retarray = mRecentConnectionInfos;
    }
    if (changed)
        markPersistentStateDirty();
    return retarray.size();
}

void SonobusAudioProcessor::clearRecentServerConnectionInfos()
{
    bool changed = false;
    {
        const ScopedLock sl(mRecentsLock);
        changed = !mRecentConnectionInfos.isEmpty();
        mRecentConnectionInfos.clear();
    }
    if (changed)
        markPersistentStateDirty();
}

void SonobusAudioProcessor::removeRecentServerConnectionInfo(int index)
{
    bool changed = false;
    {
        const ScopedLock sl(mRecentsLock);
        if (index >= 0 && index < mRecentConnectionInfos.size()) {
            mRecentConnectionInfos.remove(index);
            changed = true;
        }
    }
    if (changed)
        markPersistentStateDirty();
}

int SonobusAudioProcessor::getPublicGroupInfos(Array<AooPublicGroupInfo>& retarray)
{
    retarray.clearQuick();

    const ScopedLock sl(mPublicGroupsLock);
    for (auto& item : mPublicGroupInfos) {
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
    if (!mAooClient)
        return false;

    const ScopedLock sl(mPublicGroupsLock);
    mPublicGroupInfos.clear();
    mWatchPublicGroups = flag;
    mPublicGroupSnapshotReady = false;
    int32_t retval = mAooClient->group_watch_public(flag);

    if (retval < 0) {
        DBG("Error watching public groups: " << retval);
    }

    return retval >= 0;
}

bool SonobusAudioProcessor::joinServerGroup(const String& group, const String& groupsecret, bool isPublic)
{
    if (!mAooClient || group.trim().isEmpty() || group.length() > AooServerConnectionInfo::maxRoomNameLength)
        return false;
    return sendServerGroupJoin(group, groupsecret, isPublic);
}

bool SonobusAudioProcessor::sendServerGroupJoin(const String& group, const String& groupsecret, bool isPublic)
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

bool SonobusAudioProcessor::leaveServerGroup(const String& group)
{
    const bool wasInPlaceRebuild = isInPlaceRoomRebuildActive();
    cancelInPlaceRoomRebuild();

    if (!mAooClient)
        return false;

    int32_t retval = mAooClient->group_leave(group.toRawUTF8());
    if (retval >= 0 && !wasInPlaceRebuild) {
        stopRecordingForSessionEnd();
        setSessionMode(RoomSessionMode::Mode::LowLatency, false);
        setRoomTitle({}, false);
        resetRoomLock(true);
    }

    if (retval < 0) {
        DBG("Error leaving group " << group << " : " << retval);
    }

    const ScopedLock sl(mClientLock);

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

String SonobusAudioProcessor::getCurrentJoinedGroup() const
{
    const ScopedLock sl(mClientLock);
    return mCurrentJoinedGroup;
}

namespace
{
template <typename KeyT> bool makeEndpointKey(const struct sockaddr* sa, KeyT& out) noexcept
{
    if (!sa)
        return false;
    out = {};
    if (sa->sa_family == AF_INET) {
        const auto* sin = reinterpret_cast<const struct sockaddr_in*>(sa);
        out.family = 1;
        out.port = ntohs(sin->sin_port);
        std::memcpy(out.addr, &sin->sin_addr, sizeof(sin->sin_addr));
        return true;
    }
    if (sa->sa_family == AF_INET6) {
        const auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(sa);
        out.family = 2;
        out.port = ntohs(sin6->sin6_port);
        std::memcpy(out.addr, &sin6->sin6_addr, sizeof(sin6->sin6_addr));
        return true;
    }
    return false;
}

template <typename KeyT> bool tryParseIpEndpointKey(const String& host, int port, KeyT& out) noexcept
{
    if (host.isEmpty() || port < 0 || port > 65535)
        return false;
    out = {};
    const char* utf8 = host.toRawUTF8();
    struct in_addr v4 {
    };
    if (inet_pton(AF_INET, utf8, &v4) == 1) {
        out.family = 1;
        out.port = static_cast<uint16_t>(port);
        std::memcpy(out.addr, &v4, sizeof(v4));
        return true;
    }
    struct in6_addr v6 {
    };
    if (inet_pton(AF_INET6, utf8, &v6) == 1) {
        out.family = 2;
        out.port = static_cast<uint16_t>(port);
        std::memcpy(out.addr, &v6, sizeof(v6));
        return true;
    }
    return false;
}
inline int64_t currentEndpointTimeMs() noexcept
{
    return static_cast<int64_t>(Time::getMillisecondCounterHiRes());
}

inline socklen_t rawSockaddrLength(const struct sockaddr* sa) noexcept
{
    if (!sa)
        return 0;
    if (sa->sa_family == AF_INET)
        return static_cast<socklen_t>(sizeof(struct sockaddr_in));
    if (sa->sa_family == AF_INET6)
        return static_cast<socklen_t>(sizeof(struct sockaddr_in6));
    return 0;
}
} // namespace

bool SonobusAudioProcessor::isRawAddressBlocked(const struct sockaddr* sa) const
{
    if (!sa || (sa->sa_family != AF_INET && sa->sa_family != AF_INET6))
        return false;

    char hostip[INET6_ADDRSTRLEN];
    if (inet_ntop(sa->sa_family, get_in_addr(const_cast<struct sockaddr*>(sa)), hostip, sizeof(hostip)) == nullptr)
        return false;

    return isAddressBlocked(String(hostip));
}

bool SonobusAudioProcessor::isEndpointProtectedLocked(const EndpointState* ep) const
{
    if (!ep)
        return true;
    if (mServerEndpoint && mServerEndpoint.get() == ep)
        return true;
    if (ep->activePins.load(std::memory_order_acquire) > 0)
        return true;
    for (const auto* peer : mRemotePeers) {
        if (peer && peer->endpoint == ep)
            return true;
    }
    if (mKnownGroupPeerEndpoints.find(const_cast<EndpointState*>(ep)) != mKnownGroupPeerEndpoints.end())
        return true;
    return false;
}

std::shared_ptr<SonobusAudioProcessor::EndpointState>
SonobusAudioProcessor::findRawEndpointShared(const struct sockaddr* rawaddr, int64_t relayId)
{
    if (!relayId && !rawaddr)
        return nullptr;

    EndpointKey key;
    const bool hasKey = !relayId && makeEndpointKey(rawaddr, key);
    if (!relayId && !hasKey)
        return nullptr;

    const int64_t nowMs = currentEndpointTimeMs();
    const ScopedLock sl(mEndpointsLock);
    if (relayId)
        return mEndpointTable.findByRelayId(relayId, nowMs);
    return mEndpointTable.findByAddr(key, nowMs);
}

SonobusAudioProcessor::EndpointState* SonobusAudioProcessor::findRawEndpoint(const struct sockaddr* rawaddr,
                                                                             int64_t relayId)
{
    return findRawEndpointShared(rawaddr, relayId).get();
}

std::shared_ptr<SonobusAudioProcessor::EndpointState>
SonobusAudioProcessor::findEndpointShared(const String& host, int port, int64_t relayId)
{
    EndpointKey key;
    const bool hasKey = !relayId && tryParseIpEndpointKey(host, port, key);
    const int64_t nowMs = currentEndpointTimeMs();

    const ScopedLock sl(mEndpointsLock);
    if (relayId)
        return mEndpointTable.findByRelayId(relayId, nowMs);
    if (hasKey)
        return mEndpointTable.findByAddr(key, nowMs);

    for (const auto& ep : mEndpointTable.entries()) {
        if (ep && !ep->relayId && ep->ipaddr == host && ep->port == port) {
            ep->lastSeenMs.store(nowMs, std::memory_order_relaxed);
            return ep;
        }
    }
    return nullptr;
}

std::shared_ptr<SonobusAudioProcessor::EndpointState>
SonobusAudioProcessor::findOrAddRawEndpointShared(const void* rawaddr, int64_t relayId, bool isAuthoritative)
{
    if (!rawaddr)
        return nullptr;

    const struct sockaddr* sa = static_cast<const struct sockaddr*>(rawaddr);
    EndpointKey key;
    const bool hasKey = makeEndpointKey(sa, key);
    const int64_t nowMs = currentEndpointTimeMs();

    {
        const ScopedLock sl(mEndpointsLock);
        if (relayId) {
            if (auto existing = mEndpointTable.findByRelayId(relayId, nowMs))
                return existing;
        } else if (hasKey) {
            if (auto existing = mEndpointTable.findByAddr(key, nowMs))
                return existing;
        }
    }

    char hostip[INET6_ADDRSTRLEN];
    if (inet_ntop(sa->sa_family, get_in_addr(const_cast<struct sockaddr*>(sa)), hostip, sizeof(hostip)) == nullptr) {
        DBG("Error converting raw addr to IP");
        return nullptr;
    }

    const String ipaddr(hostip);
    const int port = ntohs(get_in_port(const_cast<struct sockaddr*>(sa)));
    const socklen_t saLen = rawSockaddrLength(sa);

    auto newEndpoint = std::make_shared<EndpointState>(sa, saLen, ipaddr, port);
    newEndpoint->owner = mUdpSocket.get();
    newEndpoint->relayId = relayId;
    if (relayId) {
        newEndpoint->relayClient = mAooClient.get();
    } else if (hasKey) {
        newEndpoint->addrKey = key;
        newEndpoint->hasAddrKey = true;
    }

    // Strict lock order: mCoreLock before mEndpointsLock (matches resetAooClientEngine).
    const ScopedReadLock coreLock(mCoreLock);
    const ScopedLock sl(mEndpointsLock);
    if (relayId) {
        if (auto existing = mEndpointTable.findByRelayId(relayId, nowMs))
            return existing;
    } else if (hasKey) {
        if (auto existing = mEndpointTable.findByAddr(key, nowMs))
            return existing;
    }

    const bool allowOverflow = isAuthoritative || (relayId != 0);
    if (!mEndpointTable.canInsert(allowOverflow, nowMs,
                                  [this](const EndpointState* ep) { return isEndpointProtectedLocked(ep); })) {
        DBG("Endpoint table full; dropping unassociated endpoint " << ipaddr << ":" << port);
        return nullptr;
    }

    mEndpointTable.insert(newEndpoint, nowMs);
    DBG("Added new endpoint for " << ipaddr << ":" << port);
    return newEndpoint;
}

SonobusAudioProcessor::EndpointState* SonobusAudioProcessor::findOrAddRawEndpoint(void* rawaddr, int64_t relayId)
{
    return findOrAddRawEndpointShared(rawaddr, relayId, true).get();
}

std::shared_ptr<SonobusAudioProcessor::EndpointState>
SonobusAudioProcessor::findOrAddEndpointShared(const String& host, int port, int64_t relayId, bool isAuthoritative)
{
    if (auto existing = findEndpointShared(host, port, relayId))
        return existing;

    EndpointKey key;
    const bool hasKey = !relayId && tryParseIpEndpointKey(host, port, key);

    // Resolve host outside mEndpointsLock so DNS lookup never stalls the UDP receive thread.
    auto newEndpoint = std::make_shared<EndpointState>(host, port);
    newEndpoint->owner = mUdpSocket.get();
    newEndpoint->relayId = relayId;
    if (relayId) {
        newEndpoint->relayClient = mAooClient.get();
    } else if (hasKey) {
        newEndpoint->addrKey = key;
        newEndpoint->hasAddrKey = true;
    } else {
        EndpointKey resolvedKey;
        if (makeEndpointKey(newEndpoint->getRawAddr(), resolvedKey)) {
            newEndpoint->addrKey = resolvedKey;
            newEndpoint->hasAddrKey = true;
        }
    }

    const int64_t nowMs = currentEndpointTimeMs();
    // Strict lock order: mCoreLock before mEndpointsLock (matches resetAooClientEngine).
    const ScopedReadLock coreLock(mCoreLock);
    const ScopedLock sl(mEndpointsLock);

    if (relayId) {
        if (auto existing = mEndpointTable.findByRelayId(relayId, nowMs))
            return existing;
    } else if (newEndpoint->hasAddrKey) {
        if (auto existing = mEndpointTable.findByAddr(newEndpoint->addrKey, nowMs))
            return existing;
    } else {
        for (const auto& ep : mEndpointTable.entries()) {
            if (ep && !ep->relayId && ep->ipaddr == host && ep->port == port) {
                ep->lastSeenMs.store(nowMs, std::memory_order_relaxed);
                return ep;
            }
        }
    }

    const bool allowOverflow = isAuthoritative || (relayId != 0);
    if (!mEndpointTable.canInsert(allowOverflow, nowMs,
                                  [this](const EndpointState* ep) { return isEndpointProtectedLocked(ep); })) {
        DBG("Endpoint table full; dropping unassociated endpoint " << host << ":" << port);
        return nullptr;
    }

    mEndpointTable.insert(newEndpoint, nowMs);
    DBG("Added new endpoint for " << host << ":" << port);
    return newEndpoint;
}

SonobusAudioProcessor::EndpointState* SonobusAudioProcessor::findOrAddEndpoint(const String& host, int port,
                                                                               int64_t relayId)
{
    return findOrAddEndpointShared(host, port, relayId, true).get();
}

void SonobusAudioProcessor::doReceiveData()
{
    if (!mUdpSocket)
        return;

    const int rawHandle = mUdpSocket->getRawSocketHandle();
#if JUCE_WINDOWS
    const SOCKET sock = static_cast<SOCKET>(rawHandle);
    if (sock == INVALID_SOCKET)
        return;
#else
    const int sock = rawHandle;
    if (sock < 0)
        return;
#endif

    // Drain queued UDP datagrams in a bounded batch to avoid poll+sleep overhead per packet during bursts.
    constexpr int kMaxBatchPackets = 64;
    constexpr char relayPrefix[] = "/aoo/client/relay/";
    char buf[AOO_MAXPACKETSIZE];
    bool shouldNotifySend = false;
    bool shouldNotifyEvent = false;

    for (int packetIdx = 0; packetIdx < kMaxBatchPackets && (!mRecvThread || !mRecvThread->threadShouldExit());
         ++packetIdx) {
#if JUCE_WINDOWS
        if (packetIdx > 0 && mUdpSocket->waitUntilReady(true, 0) != 1)
            break;
#endif
        struct sockaddr_storage senderAddr {
        };
        socklen_t senderAddrLen = sizeof(senderAddr);
#if JUCE_WINDOWS
        const int nbytesRaw = static_cast<int>(::recvfrom(
            sock, buf, AOO_MAXPACKETSIZE, 0, reinterpret_cast<struct sockaddr*>(&senderAddr), &senderAddrLen));
        if (nbytesRaw <= 0)
            break;
#else
        const int nbytesRaw =
            static_cast<int>(::recvfrom(sock, buf, AOO_MAXPACKETSIZE, MSG_DONTWAIT,
                                        reinterpret_cast<struct sockaddr*>(&senderAddr), &senderAddrLen));
        if (nbytesRaw < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (nbytesRaw == 0)
            continue;
#endif
        int nbytes = nbytesRaw;

        // Fast read-only, zero-alloc endpoint lookup keyed by raw sockaddr.
        std::shared_ptr<EndpointState> endpoint =
            findRawEndpointShared(reinterpret_cast<const struct sockaddr*>(&senderAddr), 0);

        if (mAooClient && nbytes >= static_cast<int>(sizeof(relayPrefix)) &&
            !memcmp(buf, relayPrefix, sizeof(relayPrefix) - 1)) {
            int32_t payloadSize = nbytes;
            void* rawSender = endpoint ? static_cast<void*>(endpoint->getRawAddr()) : static_cast<void*>(&senderAddr);
            const auto relayId = mAooClient->unwrap_relay(buf, payloadSize, rawSender);
            if (!relayId)
                continue;
            endpoint = findRawEndpointShared(nullptr, relayId);
            if (!endpoint)
                continue;
            nbytes = payloadSize;
        }

        if (endpoint)
            endpoint->recvBytes.fetch_add(nbytes + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);

        // Parse packet headers on stack before allocating any EndpointState for unknown sources.
        int32_t type = 0, id = AOO_ID_NONE, dummyid = 0;
        if ((aoo_parse_pattern(buf, nbytes, &type, &id) > 0) || (aoonet_parse_pattern(buf, nbytes, &type) > 0)) {
            if ((type == AOO_TYPE_SINK && id >= sharedWetSinkOffset) ||
                (type == AOO_TYPE_SOURCE && id == sharedWetSourceId)) {
                if (!endpoint)
                    continue;
                const ScopedReadLock lock(mCoreLock);
                const bool hostingNow = sharedReverbHosting.load(std::memory_order_acquire);
                if (type == AOO_TYPE_SINK) {
                    auto* peer = mPeerDispatchIndex.findById(id - sharedWetSinkOffset);
                    if (peer && peer->endpoint == endpoint.get() &&
                        peer->inSharedReverbRoom.load(std::memory_order_acquire) &&
                        peer->isSharedReverbHost.load(std::memory_order_acquire) && !hostingNow && peer->recvAllow &&
                        peer->sharedWetSink) {
                        peer->sharedWetSink->handle_message(buf, nbytes, endpoint.get(), endpoint_send);
                    }
                } else if (sharedReverbSource) {
                    const auto& endpointPeers = mPeerDispatchIndex.findByEndpoint(endpoint.get());
                    for (auto* peer : endpointPeers) {
                        if (peer && peer->inSharedReverbRoom.load(std::memory_order_acquire) &&
                            canSendSharedReverbTo(*peer)) {
                            sharedReverbSource->handle_message(buf, nbytes, endpoint.get(), endpoint_send);
                            break;
                        }
                    }
                }
                continue;
            }

            if (type == AOO_TYPE_SINK) {
                if (!endpoint)
                    continue;
                // forward OSC packet to matching sink(s) from verified peer endpoint only
                const ScopedReadLock sl(mCoreLock);

                auto applySinkAcceptState = [this](RemotePeer* remote) {
                    remote->dataPacketsReceived += 1;
                    if (remote->recvAllow && !remote->recvActive) {
                        remote->recvActive = true;
                    }
                    if (remote->resetSafetyMuted) {
                        updateSafetyMuting(remote);
                    }
                };

                int32_t sinkId = 0;
                if (id == AOO_ID_NONE) {
                    // compact data message: probe endpoint-indexed peer(s) in O(1), with controlled fallback
                    mPeerDispatchIndex.dispatchCompact(endpoint.get(), mRemotePeers, [&](RemotePeer* remote) {
                        if (!remote->oursink || remote->endpoint != endpoint.get() ||
                            !roomaoosinkdispatch::shouldDeliverSinkMessage(remote->endpoint, endpoint.get(), 0, id,
                                                                           AOO_ID_NONE, AOO_ID_WILDCARD))
                            return false;
                        if (!remote->oursink->handle_message(buf, nbytes, endpoint.get(), endpoint_send))
                            return false;
                        applySinkAcceptState(remote);
                        if (remote->oursink->needs_send()) {
                            shouldNotifySend = true;
                        }
                        shouldNotifyEvent = true;
                        return true;
                    });
                } else if (id != AOO_ID_WILDCARD) {
                    // AOO_ID_WILDCARD sink packets are rejected (shouldDeliverSinkMessage); concrete
                    // sink ids are dispatched only to the peer that owns the id from this endpoint.
                    if (auto* remote = mPeerDispatchIndex.findById(id);
                        remote && remote->oursink && remote->oursink->get_id(sinkId) &&
                        roomaoosinkdispatch::shouldDeliverSinkMessage(remote->endpoint, endpoint.get(), sinkId, id,
                                                                      AOO_ID_NONE, AOO_ID_WILDCARD)) {
                        if (remote->oursink->handle_message(buf, nbytes, endpoint.get(), endpoint_send)) {
                            applySinkAcceptState(remote);
                        }
                        if (remote->oursink->needs_send()) {
                            shouldNotifySend = true;
                        }
                        shouldNotifyEvent = true;
                    }
                }

            } else if (type == AOO_TYPE_SOURCE) {
                // forward OSC packet to matching sources(s)
                bool isDummySourceTarget = false;
                {
                    const ScopedReadLock sl(mCoreLock);
                    isDummySourceTarget = (mAooDummySource && mAooDummySource->get_id(dummyid) && id == dummyid);
                }

                if (isDummySourceTarget) {
                    if (!endpoint) {
                        if (!RoomDirectInvitePolicy::shouldDispatchDummySourcePacket(
                                isRawAddressBlocked(reinterpret_cast<const struct sockaddr*>(&senderAddr))))
                            continue;
                        endpoint = findOrAddRawEndpointShared(&senderAddr, 0, /*isAuthoritative=*/false);
                        if (!endpoint)
                            continue;
                        endpoint->recvBytes.fetch_add(nbytes + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);
                    }
                    const ScopedReadLock sl(mCoreLock);
                    if (mAooDummySource && mAooDummySource->get_id(dummyid) && id == dummyid) {
                        // this is the special one that can accept blind invites
                        if (RoomDirectInvitePolicy::shouldDispatchDummySourcePacket(
                                isAddressBlocked(endpoint->ipaddr))) {
                            mAooDummySource->handle_message(buf, nbytes, endpoint.get(), endpoint_send);
                            shouldNotifySend = true;
                            shouldNotifyEvent = true;
                        }
                    }
                } else if (endpoint) {
                    const ScopedReadLock sl(mCoreLock);
                    if (id == AOO_ID_WILDCARD) {
                        for (auto& remote : mRemotePeers) {
                            if (remote->oursource) {
                                remote->oursource->handle_message(buf, nbytes, endpoint.get(), endpoint_send);
                            }
                        }
                    } else if (auto* remote = mPeerDispatchIndex.findById(id); remote && remote->oursource) {
                        remote->oursource->handle_message(buf, nbytes, endpoint.get(), endpoint_send);
                    }
                    shouldNotifySend = true;
                    shouldNotifyEvent = true;
                }

            } else if (type == AOO_TYPE_CLIENT || type == AOO_TYPE_PEER) {
                // forward OSC packet to matching client without allocating an EndpointState for unknown sources
                if (mAooClient && (!endpoint || !endpoint->relayId)) {
                    if (!endpoint && type == AOO_TYPE_PEER &&
                        isRawAddressBlocked(reinterpret_cast<const struct sockaddr*>(&senderAddr)))
                        continue;
                    void* rawSender =
                        endpoint ? static_cast<void*>(endpoint->getRawAddr()) : static_cast<void*>(&senderAddr);
                    const int32_t handled = mAooClient->handle_message(buf, nbytes, rawSender);
                    if (endpoint || handled > 0) {
                        shouldNotifySend = true;
                        shouldNotifyEvent = true;
                    }
                } else if (endpoint) {
                    shouldNotifySend = true;
                    shouldNotifyEvent = true;
                }

            } else if (type == AOO_TYPE_SERVER) {
                // ignore
                DBG("Got AOO_SERVER data");
            } else {
                DBG("SonoBus bug: unknown aoo type: " << type);
            }
        } else {
            if (!endpoint) {
                if (!canHandleUnknownEndpointOscMessage(buf, nbytes) ||
                    isRawAddressBlocked(reinterpret_cast<const struct sockaddr*>(&senderAddr))) {
                    continue;
                }
                endpoint = findOrAddRawEndpointShared(&senderAddr, 0, /*isAuthoritative=*/false);
                if (!endpoint)
                    continue;
                endpoint->recvBytes.fetch_add(nbytes + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);
            }
            if (!handleOtherMessage(endpoint.get(), buf, nbytes)) {
                // not a valid AoO OSC message
                DBG("SonoBus: not a valid AOO message!");
            }
        }
    }

    if (shouldNotifySend)
        notifySendThread();
    if (shouldNotifyEvent)
        notifyEventThread();
}

int32_t SonobusAudioProcessor::sendPeerMessage(RemotePeer* peer, const char* msg, int32_t n)
{
    return endpoint_send(peer->endpoint, msg, n);
}

void SonobusAudioProcessor::notifySendThread()
{
    mNeedSendSentinel += 1;
    mSendWaitable.signal();
}

void SonobusAudioProcessor::notifyEventThread()
{
    mEventWaitable.signal();
}

void SonobusAudioProcessor::doSendData()
{
    // just try to send for everybody
    const ScopedReadLock sl(mCoreLock);

    // send stuff until there is nothing left to send

    int32_t didsomething = 1;

    auto nowtimems = Time::getMillisecondCounterHiRes();
    const bool hostingNow = sharedReverbHosting.load(std::memory_order_acquire);
    const bool sendSharedReverb =
        sharedReverbSource && hostingNow && !isSharedReverbSendMuted() && !isSharedReverbBypassed();
    if (sharedReverbSource && sendSharedReverb != sharedReverbSourceRunning) {
        if (sendSharedReverb)
            sharedReverbSource->start();
        else
            sharedReverbSource->stop();
        sharedReverbSourceRunning = sendSharedReverb;
    }
    if (sharedReverbDestinationsDirty.isDirty())
        updateSharedReverbDestinations();

    while (didsomething) {
        // mAooSource->send();
        didsomething = 0;

        if (mAooDummySource)
            didsomething |= mAooDummySource->send();
        if (sendSharedReverb && sharedReverbSource && !isSharedReverbSendMuted() && !isSharedReverbBypassed())
            didsomething |= sharedReverbSource->send();

        if (mAooClient) {
            mAooClient->send();
        }

        for (auto& remote : mRemotePeers) {
            if (!hostingNow && remote->isSharedReverbHost.load(std::memory_order_acquire) && remote->sharedWetSink)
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

            if (nowtimems > (remote->lastSendPingTimeMs + PEER_PING_INTERVAL_MS)) {
                sendPingEvent(remote);
                remote->lastSendPingTimeMs = nowtimems;
                if (!remote->haveSentFirstPeerInfo) {
                    sendRemotePeerInfoUpdate(-1, remote);
                    remote->haveSentFirstPeerInfo = true;
                }
            }
            const auto lastAck = remote->lastPingAckMs.load();
            const bool staleAck = lastAck > 0 && nowtimems - lastAck > 10000.0;
            const bool droppedInitialInvite = !remote->connected && remote->remoteSourceId == AOO_ID_NONE &&
                                              remote->groupName.isNotEmpty() && !remote->awaitingRoomRoster &&
                                              remote->resetDroptime > 0.0 && nowtimems - remote->resetDroptime > 3000.0;
            if (remote->groupName.isNotEmpty() && !remote->awaitingRoomRoster && (staleAck || droppedInitialInvite)) {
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

    bool hasEvents = (mAooClient && mAooClient->events_available() > 0) ||
                     (mAooDummySource && mAooDummySource->events_available() > 0);
    if (!hasEvents) {
        for (auto& remote : mRemotePeers) {
            if ((remote->oursource && remote->oursource->events_available() > 0) ||
                (remote->oursink && remote->oursink->events_available() > 0)) {
                hasEvents = true;
                break;
            }
        }
    }
    if (hasEvents)
        notifyEventThread();
}

struct ProcessorIdPair {
    ProcessorIdPair(SonobusAudioProcessor* proc, int32_t id_) : processor(proc), id(id_) {}
    SonobusAudioProcessor* processor;
    int32_t id;
};

static int32_t gHandleSourceEvents(void* user, const aoo_event** events, int32_t n)
{
    ProcessorIdPair* pp = static_cast<ProcessorIdPair*>(user);
    return pp->processor->handleSourceEvents(events, n, pp->id);
}

static int32_t gHandleSinkEvents(void* user, const aoo_event** events, int32_t n)
{
    ProcessorIdPair* pp = static_cast<ProcessorIdPair*>(user);
    return pp->processor->handleSinkEvents(events, n, pp->id);
}

static int32_t gHandleServerEvents(void* user, const aoo_event** events, int32_t n)
{
    ProcessorIdPair* pp = static_cast<ProcessorIdPair*>(user);
    return pp->processor->handleServerEvents(events, n);
}

static int32_t gHandleClientEvents(void* user, const aoo_event** events, int32_t n)
{
    ProcessorIdPair* pp = static_cast<ProcessorIdPair*>(user);
    return pp->processor->handleClientEvents(events, n);
}

void SonobusAudioProcessor::handleEvents()
{
    int32_t dummy = 0;
    {
        const ScopedReadLock sl(mCoreLock);
        if (mAooServer) {
            ProcessorIdPair pp(this, dummy);
            mAooServer->handle_events(gHandleServerEvents, &pp);
        }
    }

    if (mAooClient && mAooClient->events_available()) {
        ProcessorIdPair pp(this, dummy);
        mAooClient->handle_events(gHandleClientEvents, &pp);
    }

    if (mAooDummySource && mAooDummySource->events_available() > 0) {
        const ScopedWriteLock sl(mCoreLock);
        mAooDummySource->get_id(dummy);
        ProcessorIdPair pp(this, dummy);
        mAooDummySource->handle_events(gHandleSourceEvents, &pp);
    }

    const ScopedReadLock sl(mCoreLock);
    for (auto& remote : mRemotePeers) {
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
    }

    // recover stuck receive inserts (lost format events, stale playback state)
    resyncReceiveInserts();
}

int32_t SonobusAudioProcessor::handleServerEvents(const aoo_event** events, int32_t n)
{
    for (int i = 0; i < n; ++i) {
        switch (events[i]->type) {
        case AOONET_SERVER_USER_JOIN_EVENT: {
            aoonet_server_user_event* e = (aoonet_server_user_event*)events[i];

            DBG("Server - User joined: " << e->name);

            break;
        }
        case AOONET_SERVER_USER_LEAVE_EVENT: {
            aoonet_server_user_event* e = (aoonet_server_user_event*)events[i];

            DBG("Server - User left: " << e->name);

            break;
        }
        case AOONET_SERVER_GROUP_JOIN_EVENT: {
            aoonet_server_group_event* e = (aoonet_server_group_event*)events[i];

            DBG("Server - Group Joined: " << e->group << "  by user: " << e->user);

            break;
        }
        case AOONET_SERVER_GROUP_LEAVE_EVENT: {
            aoonet_server_group_event* e = (aoonet_server_group_event*)events[i];

            DBG("Server - Group Left: " << e->group << "  by user: " << e->user);

            break;
        }
        case AOONET_SERVER_ERROR_EVENT: {
            aoonet_server_event* e = (aoonet_server_event*)events[i];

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

int32_t SonobusAudioProcessor::handleClientEvents(const aoo_event** events, int32_t n)
{
    for (int i = 0; i < n; ++i) {
        switch (events[i]->type) {
        case AOONET_CLIENT_CONNECT_EVENT: {
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            if (mCancellingReconnect)
                break;

            if (e->result > 0) {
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
                    if (!sendServerGroupJoin(mPendingReconnectInfo.groupName, mPendingReconnectInfo.groupPassword,
                                             mPendingReconnectInfo.groupIsPublic))
                        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupJoined, this, false,
                                             mPendingReconnectInfo.groupName,
                                             TRANS("Could not send the saved room join."));
                }

                mPendingReconnect = false;
            }

            if (mIsConnectedToServer && mReconnectTimer.isTimerRunning()) {
                DBG("Stopping reconnect timer");
                mReconnectTimer.stopTimer();
                mRecoveringFromServerLoss = false;
            }

            if (e->result > 0 || !reconnecting || !isRetryingServerConnection())
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientConnected, this, e->result > 0,
                                     String::fromUTF8(e->errormsg), reconnecting);

            break;
        }
        case AOONET_CLIENT_DISCONNECT_EVENT: {
            setSharedReverbStatus({}, {});
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            if (e->result == 0) {
                DBG("Disconnected from server - " << String::fromUTF8(e->errormsg));

                if (getCurrentJoinedGroup().isNotEmpty() && mReconnectAfterServerLoss.get() &&
                    !mReconnectTimer.isTimerRunning()) {
                    DBG("Starting reconnect timer");
                    mRecoveringFromServerLoss = true;
                    mReconnectTimer.nextDelayMs = 1000;
                    mReconnectTimer.startTimer(1000);
                }
            }

            mPendingReconnect = false;

            if (e->result == 0) {
                {
                    const ScopedWriteLock peersLock(mCoreLock);
                    for (auto* peer : mRemotePeers)
                        peer->awaitingRoomRoster = peer->groupName.isNotEmpty();
                }
                const ScopedLock sl(mClientLock);
                mCurrentJoinedGroup.clear();
            }

            mIsConnectedToServer = false;
            mSessionConnectionStamp = 0.0;
            {
                const ScopedLock sl(mPublicGroupsLock);
                mPublicGroupInfos.clear();
                mWatchPublicGroups = false;
                mPublicGroupSnapshotReady = false;
            }

            if (!mRecoveringFromServerLoss.get() && !isInPlaceRoomRebuildActive())
                stopRecordingForSessionEnd();

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientDisconnected, this, e->result > 0,
                                 String::fromUTF8(e->errormsg));
            if (e->result > 0)
                mCancellingReconnect = false;

            break;
        }
        case AOONET_CLIENT_GROUP_JOIN_EVENT: {
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            if (e->result > 0) {
                DBG("Joined group - " << e->name);
                // The server sends existing members' PREJOIN notifications before the join reply.
                {
                    const ScopedWriteLock peersLock(mCoreLock);
                    for (int index = mRemotePeers.size() - 1; index >= 0; --index) {
                        if (mRemotePeers.getUnchecked(index)->awaitingRoomRoster)
                            removeRemotePeer(index, false);
                    }
                }
                std::string joinedGroupName;
                {
                    const ScopedLock sl(mClientLock);
                    mCurrentJoinedGroup = CharPointer_UTF8(e->name);
                    if (mActiveConnectionInfo.groupName == mCurrentJoinedGroup)
                        mJoinedConnectionInfo = mActiveConnectionInfo;

                    const bool restoreSharedReverbHosting =
                        mRebuildSharedReverbRoom.isNotEmpty() && mRebuildSharedReverbRoom == mCurrentJoinedGroup;
                    if (restoreSharedReverbHosting)
                        mRebuildSharedReverbRoom.clear();
                    mAooClient->group_reverb(e->name, restoreSharedReverbHosting ? 1 : 0);

                    mSessionConnectionStamp = Time::getMillisecondCounterHiRes();
                    joinedGroupName = mCurrentJoinedGroup.toStdString();
                }
                mInPlaceRoomRebuildActive.store(false, std::memory_order_release);

                RoomReconnectState::RoomRebuildPreserver<std::shared_ptr<roompeerreceive::Insert>>::SnapshotMap
                    discardedPreserved;
                {
                    const ScopedWriteLock stateLock(mCoreLock);
                    discardedPreserved = mPreservedPeerRebuildStates.clearIfDifferentRoomAndExtract(joinedGroupName);
                    const String joinedGroupJuce = String::fromUTF8(joinedGroupName.c_str());
                    for (auto it = mKnownGroupPeerEndpoints.begin(); it != mKnownGroupPeerEndpoints.end();) {
                        if (it->second.groupName != joinedGroupJuce)
                            it = mKnownGroupPeerEndpoints.erase(it);
                        else
                            ++it;
                    }
                }
            } else {
                DBG("Couldn't join group " << e->name << " - " << String::fromUTF8(e->errormsg));
            }
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupJoined, this, e->result > 0,
                                 CharPointer_UTF8(e->name), String::fromUTF8(e->errormsg));
            break;
        }
        case AOONET_CLIENT_GROUP_LEAVE_EVENT: {
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            if (e->result > 0) {
                setSharedReverbStatus({}, {});

                DBG("Group leave - " << e->name);

                if (!mRecoveringFromServerLoss.get() && !isInPlaceRoomRebuildActive())
                    stopRecordingForSessionEnd();

                {
                    const ScopedLock sl(mClientLock);
                    mCurrentJoinedGroup.clear();
                }

                // assume they are all part of the group, XXX
                removeAllRemotePeers();

                // SonoRoom: leaving a group returns to LowLatency without broadcasting,
                // unless this is an in-place room rebuild (which preserves SessionMode).
                if (!isInPlaceRoomRebuildActive()) {
                    setSessionMode(RoomSessionMode::Mode::LowLatency, false);
                    setRoomTitle({}, false);
                    resetRoomLock(true);
                }

                // aoo_node_remove_group(x->x_node, gensym(e->name));

            } else {
                DBG("Couldn't leave group " << e->name << " - " << String::fromUTF8(e->errormsg));
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientGroupLeft, this, e->result > 0,
                                 CharPointer_UTF8(e->name), String::fromUTF8(e->errormsg));

            break;
        }
        case AOONET_CLIENT_GROUP_REVERB_EVENT: {
            const auto* e = (const aoonet_client_peer_event*)events[i];
            const auto room = String::fromUTF8(e->group);
            if (room == getCurrentJoinedGroup())
                setSharedReverbStatus(room, String::fromUTF8(e->user));
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_WATCH_EVENT: {
            auto* e = (aoonet_client_group_event*)events[i];
            {
                const ScopedLock sl(mPublicGroupsLock);
                mPublicGroupSnapshotReady = mWatchPublicGroups && e->result > 0;
            }
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupWatchReply, this);
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_ADD_EVENT: {
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            DBG("Public group add/changed - " << e->name << " count: " << e->result);
            {
                const ScopedLock sl(mPublicGroupsLock);
                if (!mWatchPublicGroups)
                    break;
                String group = CharPointer_UTF8(e->name);
                AooPublicGroupInfo& ginfo = mPublicGroupInfos[group];
                ginfo.groupName = group;
                ginfo.activeCount = e->result;
                ginfo.timestamp = Time::getCurrentTime().toMilliseconds();
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupModified, this,
                                 CharPointer_UTF8(e->name), e->result, String::fromUTF8(e->errormsg));
            break;
        }
        case AOONET_CLIENT_GROUP_PUBLIC_DEL_EVENT: {
            aoonet_client_group_event* e = (aoonet_client_group_event*)events[i];
            DBG("Public group deleted - " << e->name);
            {
                const ScopedLock sl(mPublicGroupsLock);
                String group = CharPointer_UTF8(e->name);
                mPublicGroupInfos.erase(group);
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPublicGroupDeleted, this,
                                 CharPointer_UTF8(e->name), String::fromUTF8(e->errormsg));
            break;
        }

        case AOONET_CLIENT_PEER_PREJOIN_EVENT: {
            aoonet_client_peer_event* e = (aoonet_client_peer_event*)events[i];

            if (e->result > 0) {
                DBG("Peer attempting to join group " << e->group << " - user " << e->user);
                {
                    const ScopedWriteLock peersLock(mCoreLock);
                    for (auto* peer : mRemotePeers) {
                        if (peer->groupName == CharPointer_UTF8(e->group) &&
                            peer->userName == CharPointer_UTF8(e->user))
                            peer->awaitingRoomRoster = false;
                    }
                }

                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerPendingJoin, this,
                                     CharPointer_UTF8(e->group), CharPointer_UTF8(e->user));

            } else {
                DBG("bug bad result on join event");
            }

            break;
        }
        case AOONET_CLIENT_PEER_JOIN_EVENT: {
            aoonet_client_peer_event* e = (aoonet_client_peer_event*)events[i];

            if (e->result > 0) {
                DBG("Peer joined group " << e->group << " - user " << e->user);

                auto endpoint = findOrAddRawEndpointShared(e->address, e->relay_id, /*isAuthoritative=*/true);
                if (endpoint) {

                    // check if blocked
                    if (isAddressBlocked(endpoint->ipaddr)) {

                        clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoinBlocked, this,
                                             CharPointer_UTF8(e->group), CharPointer_UTF8(e->user), endpoint->ipaddr,
                                             endpoint->port);

                        // after a short delay
                        endpoint->activePins.fetch_add(1, std::memory_order_acq_rel);
                        Timer::callAfterDelay(400, [this, endpoint] {
                            sendBlockedInfoMessage(endpoint.get(), true);
                            endpoint->activePins.fetch_sub(1, std::memory_order_acq_rel);
                        });
                    } else {
                        const String peerGroup = e->group ? String(CharPointer_UTF8(e->group)) : String();
                        const String peerUser = e->user ? String(CharPointer_UTF8(e->user)) : String();
                        if (peerGroup.isNotEmpty() && peerUser.isNotEmpty()) {
                            const ScopedWriteLock peersLock(mCoreLock);
                            mKnownGroupPeerEndpoints[endpoint.get()] = {peerGroup, peerUser};
                        }

                        if ([&]() -> bool {
                                bool lockedNow = false;
                                bool admitted = true;
                                String hostName;
                                uint64_t revision = 0;
                                String encodedAllowed;
                                {
                                    const ScopedLock sl(mRoomLockMutex);
                                    lockedNow = mRoomLock.isLocked();
                                    if (lockedNow) {
                                        admitted = mRoomLock.isAdmitted(e->user ? std::string(e->user) : std::string());
                                        if (!admitted) {
                                            hostName = String::fromUTF8(mRoomLock.hostName().c_str());
                                            revision = mRoomLock.revision();
                                            encodedAllowed = String::fromUTF8(
                                                roomlock::encodeAllowedUsers(mRoomLock.allowedUsers()).c_str());
                                        }
                                    }
                                }
                                if (lockedNow && !admitted) {
                                    const String userStr = CharPointer_UTF8(e->user);
                                    clientListeners.call(
                                        &SonobusAudioProcessor::ClientListener::aooClientPeerJoinBlocked, this,
                                        CharPointer_UTF8(e->group), userStr, endpoint->ipaddr, endpoint->port);
                                    clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockBlockedJoin,
                                                         this, userStr, false);
                                    sendRoomLockToEndpoint(endpoint.get(), true, hostName, revision, encodedAllowed,
                                                           true);
                                    sendBlockedInfoMessage(endpoint.get(), true);
                                    endpoint->activePins.fetch_add(1, std::memory_order_acq_rel);
                                    Timer::callAfterDelay(400, [this, endpoint, hostName, revision, encodedAllowed] {
                                        sendRoomLockToEndpoint(endpoint.get(), true, hostName, revision, encodedAllowed,
                                                               true);
                                        sendBlockedInfoMessage(endpoint.get(), true);
                                        endpoint->activePins.fetch_sub(1, std::memory_order_acq_rel);
                                    });
                                    return true;
                                }
                                return false;
                            }()) {
                            // Rejected by active room lock; do not connect peer.
                        } else {
                            if (mAutoconnectGroupPeers) {
                                connectRemotePeerRaw(e->address, CharPointer_UTF8(e->user), CharPointer_UTF8(e->group),
                                                     !mMainRecvMute.get(), e->relay_id);
                            }

                            // aoo_node_add_peer(x->x_node, gensym(e->group), gensym(e->user),
                            //                   (const struct sockaddr *)e->address, e->length);

                            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoined, this,
                                                 CharPointer_UTF8(e->group), CharPointer_UTF8(e->user));
                        }
                    }
                }

            } else {
                DBG("bug bad result on join event");
            }

            break;
        }
        case AOONET_CLIENT_PEER_JOINFAIL_EVENT: {
            aoonet_client_peer_event* e = (aoonet_client_peer_event*)events[i];

            if (e->result > 0) {
                DBG("Peer failed to join group " << e->group << " - user " << e->user);
                const String failGroup = CharPointer_UTF8(e->group);
                const String failUser = CharPointer_UTF8(e->user);
                {
                    const ScopedWriteLock peersLock(mCoreLock);
                    for (auto* peer : mRemotePeers) {
                        if (peer && peer->groupName == failGroup && peer->userName == failUser) {
                            peer->transportModeFailed = true;
                            peer->connected = false;
                            peer->recvActive = false;
                            peer->sendActive = false;
                        }
                    }
                }
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerJoinFailed, this, failGroup,
                                     failUser);

            } else {
                DBG("bug bad result on join event");
            }

            break;
        }
        case AOONET_CLIENT_PEER_LEAVE_EVENT: {
            aoonet_client_peer_event* e = (aoonet_client_peer_event*)events[i];

            if (e->result > 0) {

                DBG("Peer leave group " << e->group << " - user " << e->user);

                {
                    const ScopedWriteLock peersLock(mCoreLock);
                    const String leaveGroup = e->group ? String(CharPointer_UTF8(e->group)) : String();
                    const String leaveUser = e->user ? String(CharPointer_UTF8(e->user)) : String();
                    for (int index = mRemotePeers.size() - 1; index >= 0; --index) {
                        const auto* peer = mRemotePeers.getUnchecked(index);
                        if (peer->groupName == leaveGroup && peer->userName == leaveUser)
                            removeRemotePeer(index, false);
                    }
                    for (auto it = mKnownGroupPeerEndpoints.begin(); it != mKnownGroupPeerEndpoints.end();) {
                        if (it->second.groupName == leaveGroup && it->second.userName == leaveUser)
                            it = mKnownGroupPeerEndpoints.erase(it);
                        else
                            ++it;
                    }
                }

                // If the lock host leaves, auto-unlock to prevent orphaned deadlocked rooms.
                bool autoUnlocked = false;
                {
                    const ScopedLock sl(mRoomLockMutex);
                    autoUnlocked = mRoomLock.handlePeerLeft(e->user ? std::string(e->user) : std::string());
                }
                if (autoUnlocked) {
                    clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockStateChanged, this, false,
                                         String());
                }

                // aoo_node_remove_peer(x->x_node, gensym(e->group), gensym(e->user));
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerLeft, this,
                                     CharPointer_UTF8(e->group), CharPointer_UTF8(e->user));

            } else {
                DBG("bug bad result on leave event");
            }
            break;
        }
        case AOONET_CLIENT_ERROR_EVENT: {
            aoonet_client_event* e = (aoonet_client_event*)events[i];
            DBG("client error: " << String::fromUTF8(e->errormsg));
            clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientError, this,
                                 String::fromUTF8(e->errormsg));
            break;
        }
        default:
            DBG("Got unknown client event: " << events[i]->type);
            break;
        }
    }
    return 1;
}

int SonobusAudioProcessor::connectRemotePeerRaw(void* sockaddr, const String& username, const String& groupname,
                                                bool reciprocate, int64_t relayId)
{
    EndpointState* endpoint = findOrAddRawEndpoint(sockaddr, relayId);

    if (!endpoint) {
        DBG("Error getting endpoint from raw address");
        return 0;
    }

    const ScopedWriteLock peersLock(mCoreLock);
    RemotePeer* remote = nullptr;
    for (int index = 0; index < mRemotePeers.size(); ++index) {
        auto* peer = mRemotePeers.getUnchecked(index);
        if (peer->groupName == groupname && peer->userName == username) {
            remote = peer;
            if (remote->endpoint != endpoint) {
                auto* oldEndpoint = remote->endpoint;
                disconnectRemotePeer(index);
                remote->endpoint = endpoint;
                mPeerDispatchIndex.updateEndpoint(remote, oldEndpoint, endpoint);
                remote->remoteSinkId = AOO_ID_NONE;
                remote->remoteSourceId = AOO_ID_NONE;
                markSharedReverbDestinationsDirty();
                remote->haveSentFirstPeerInfo = false;
                remote->transportModeFailed = false;
                if (!relayId && remote->relayCappedPacketsize) {
                    remote->packetsize = remote->preRelayPacketsize;
                    remote->relayCappedPacketsize = false;
                    if (remote->oursource)
                        remote->oursource->set_packetsize(remote->packetsize);
                }
            }
            break;
        }
    }
    if (remote == nullptr)
        remote = doAddRemotePeerIfNecessary(endpoint, AOO_ID_NONE, username, groupname);
    if (remote == nullptr) {
        DBG("Refusing to connect remote peer at " << endpoint->ipaddr << ":" << endpoint->port
                                                  << " - peer limit reached");
        return 0;
    }
    if (relayId && remote->packetsize > aoo::net::relay::max_payload) {
        if (!remote->relayCappedPacketsize) {
            remote->preRelayPacketsize = remote->packetsize;
            remote->relayCappedPacketsize = true;
        }
        remote->packetsize = aoo::net::relay::max_payload;
        remote->oursource->set_packetsize(remote->packetsize);
    }

    // special - use 0
    bool ret = remote->oursink->invite_source(endpoint, 0, endpoint_send) == 1;

    if (ret) {
        DBG("Successfully invited remote peer at " << endpoint->ipaddr << ":" << endpoint->port << " - ourId "
                                                   << remote->ourId);
        remote->connected = true;
        remote->invitedPeer = reciprocate;
        remote->transportModeFailed = false;
        // remote->recvActive = reciprocate;
        if (remote->sendAllow && !mMainSendMute.get()) {
            remote->sendActive = true;
            remote->oursource->start();
            updateRemotePeerUserFormat(-1, remote);
            sendRemotePeerInfoUpdate(-1, remote);
        } else {
            remote->sendActive = false;
            remote->oursource->stop();
        }
        const auto mode = getSessionMode();
        applySessionModeProfileToPeer(remote, RoomSessionMode::profileFor(mode), mode == RoomSessionMode::Mode::Chat,
                                      false, true);
        sendBlockedInfoMessage(remote->endpoint, false);

    } else {
        DBG("Error inviting remote peer at " << endpoint->ipaddr << ":" << endpoint->port << " - ourId "
                                             << remote->ourId);
    }

    return ret;
}

int SonobusAudioProcessor::connectRemotePeer(const String& host, int port, const String& username,
                                             const String& groupname, bool reciprocate)
{
    EndpointState* endpoint = findOrAddEndpoint(host, port);
    if (!endpoint) {
        DBG("Error getting endpoint for " << host << ":" << port);
        return 0;
    }

    RemotePeer* remote = doAddRemotePeerIfNecessary(endpoint, AOO_ID_NONE, username, groupname); // get new one
    if (!remote) {
        DBG("Refusing to connect remote peer at " << host << ":" << port << " - peer limit reached");
        return 0;
    }

    remote->recvAllow = !mMainRecvMute.get();

    // special - use 0
    bool ret = remote->oursink->invite_source(endpoint, 0, endpoint_send) == 1;

    if (ret) {
        DBG("Successfully invited remote peer at " << host << ":" << port << " - ourId " << remote->ourId);
        remote->connected = true;
        remote->invitedPeer = reciprocate;
        // remote->recvActive = reciprocate;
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

bool SonobusAudioProcessor::disconnectRemotePeer(const String& host, int port, int32_t ourId)
{
    auto endpoint = findEndpointShared(host, port, 0);
    bool ret = false;

    if (endpoint) {
        const ScopedReadLock sl(mCoreLock);

        RemotePeer* remote = findRemotePeer(endpoint.get(), ourId);

        if (remote) {
            if (remote->oursink) {
                DBG("uninviting all remote source " << remote->remoteSourceId);
                ret = remote->oursink->uninvite_all();
                remote->oursink->detach_all();
                // ret = remote->oursink->uninvite_source(endpoint, remote->remoteSourceId, endpoint_send) == 1;
            }

            // if we auto-invited the other end's remote source, remove that as a dest sink
            if (remote->oursource) {
                DBG("removing all remote sink " << remote->remoteSinkId);
                remote->oursource->remove_all();
                // ret |= remote->oursource->remove_sink(endpoint, remote->remoteSinkId) == 1;
            }

            remote->connected = false;
            remote->sharedReverbSinkReady = false;
            markSharedReverbDestinationsDirty();
            remote->recvActive = false;
            remote->sendActive = false;
        }
    }

    // doRemoveRemotePeerIfNecessary(endpoint, ourId);

    if (ret) {
        DBG("Successfully disconnected remote peer " << ourId << " at " << host << ":" << port);
    } else {
        DBG("Error disconnecting remote peer " << ourId << " at " << host << ":" << port);
    }

    return ret;
}

bool SonobusAudioProcessor::disconnectRemotePeer(int index)
{
    RemotePeer* remote = 0;
    bool ret = false;
    {
        const ScopedReadLock sl(mCoreLock);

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
                // ret |= remote->oursource->remove_sink(remote->endpoint, remote->remoteSinkId) == 1;
            }

            remote->connected = false;
            remote->sharedReverbSinkReady = false;
            markSharedReverbDestinationsDirty();
            remote->recvActive = false;
            remote->sendActive = false;

            // mRemotePeers.remove(index);
        }
    }

    return ret;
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
    } else if (processor.isConnectedToServer()) {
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

bool SonobusAudioProcessor::connectAndJoinRoom(const AooServerConnectionInfo& info)
{
    // AOO peer messages carry both names, plus addresses and OSC framing.
    constexpr size_t maxCombinedNameBytes = AOO_MAXPACKETSIZE - 256;
    if (!mAooClient || info.serverHost.isEmpty() || info.userName.trim().isEmpty() ||
        info.userName.getNumBytesAsUTF8() + info.groupName.getNumBytesAsUTF8() > maxCombinedNameBytes) {
        clientListeners.call(
            &SonobusAudioProcessor::ClientListener::aooClientConnected, this, false,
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
