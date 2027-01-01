// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"

using namespace SonoAudio;

// XXX
// all of this should be refactored into its own class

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
    SONOBUS_MSGTYPE_ROOMTITLE,
    SONOBUS_MSGTYPE_ROOMLOCK
};

static int32_t sonobusOscParsePattern(const char* msg, int32_t n, int32_t& rettype)
{
    int32_t offset = 0;
    if (n >= SONOBUS_MSG_DOMAIN_LEN && !memcmp(msg, SONOBUS_MSG_DOMAIN, SONOBUS_MSG_DOMAIN_LEN)) {
        offset += SONOBUS_MSG_DOMAIN_LEN;

        if (n >= (offset + SONOBUS_MSG_PING_LEN) && !memcmp(msg + offset, SONOBUS_MSG_PING, SONOBUS_MSG_PING_LEN)) {
            rettype = SONOBUS_MSGTYPE_PING;
            offset += SONOBUS_MSG_PING_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_PINGACK_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_PINGACK, SONOBUS_MSG_PINGACK_LEN)) {
            rettype = SONOBUS_MSGTYPE_PINGACK;
            offset += SONOBUS_MSG_PINGACK_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_PEERINFO_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_PEERINFO, SONOBUS_MSG_PEERINFO_LEN)) {
            rettype = SONOBUS_MSGTYPE_PEERINFO;
            offset += SONOBUS_MSG_PEERINFO_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_LAYOUTINFO_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_LAYOUTINFO, SONOBUS_MSG_LAYOUTINFO_LEN)) {
            rettype = SONOBUS_MSGTYPE_LAYOUTINFO;
            offset += SONOBUS_MSG_LAYOUTINFO_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_CHAT_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_CHAT, SONOBUS_MSG_CHAT_LEN)) {
            rettype = SONOBUS_MSGTYPE_CHAT;
            offset += SONOBUS_MSG_CHAT_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_REQLATINFO_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_REQLATINFO, SONOBUS_MSG_REQLATINFO_LEN)) {
            rettype = SONOBUS_MSGTYPE_REQLATINFO;
            offset += SONOBUS_MSG_REQLATINFO_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_LATINFO_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_LATINFO, SONOBUS_MSG_LATINFO_LEN)) {
            rettype = SONOBUS_MSGTYPE_LATINFO;
            offset += SONOBUS_MSG_LATINFO_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_SUGGESTLAT_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_SUGGESTLAT, SONOBUS_MSG_SUGGESTLAT_LEN)) {
            rettype = SONOBUS_MSGTYPE_SUGGESTLAT;
            offset += SONOBUS_MSG_SUGGESTLAT_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_BLOCKEDINFO_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_BLOCKEDINFO, SONOBUS_MSG_BLOCKEDINFO_LEN)) {
            rettype = SONOBUS_MSGTYPE_BLOCKEDINFO;
            offset += SONOBUS_MSG_BLOCKEDINFO_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_SUGGEST_GROUP_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_SUGGEST_GROUP, SONOBUS_MSG_SUGGEST_GROUP_LEN)) {
            rettype = SONOBUS_MSGTYPE_SUGGESTGROUP;
            offset += SONOBUS_MSG_SUGGEST_GROUP_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_SESSIONMODE_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_SESSIONMODE, SONOBUS_MSG_SESSIONMODE_LEN)) {
            rettype = SONOBUS_MSGTYPE_SESSIONMODE;
            offset += SONOBUS_MSG_SESSIONMODE_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_ROOMTITLE_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_ROOMTITLE, SONOBUS_MSG_ROOMTITLE_LEN)) {
            rettype = SONOBUS_MSGTYPE_ROOMTITLE;
            offset += SONOBUS_MSG_ROOMTITLE_LEN;
            return offset;
        } else if (n >= (offset + SONOBUS_MSG_ROOMLOCK_LEN) &&
                   !memcmp(msg + offset, SONOBUS_MSG_ROOMLOCK, SONOBUS_MSG_ROOMLOCK_LEN)) {
            rettype = SONOBUS_MSGTYPE_ROOMLOCK;
            offset += SONOBUS_MSG_ROOMLOCK_LEN;
            return offset;
        } else {
            return 0;
        }
    }
    return 0;
}

static void setSessionModeSinkResendOptions(aoo::isink* sink, const RoomSessionMode::Profile& profile)
{
    if (!sink)
        return;
    int32_t v = profile.resendIntervalMs;
    sink->set_option(aoo_opt_resend_interval, AOO_ARG(v));
    v = profile.resendLimit;
    sink->set_option(aoo_opt_resend_limit, AOO_ARG(v));
    v = profile.resendMaxNumFrames;
    sink->set_option(aoo_opt_resend_maxnumframes, AOO_ARG(v));
}

void SonobusAudioProcessor::applySessionModeProfileToPeer(RemotePeer* peer, const RoomSessionMode::Profile& profile,
                                                          bool enteringChat, bool forceLowLatencyReset,
                                                          bool reapplySourceFormat)
{
    if (!peer)
        return;

    const bool restoreFromChat = !enteringChat && (forceLowLatencyReset || peer->lowLatencyFormatSaved);
    peer->playoutReserveDrainEnabled = profile.enablePlayoutReserveDrain;

    setSessionModeSinkResendOptions(peer->oursink.get(), profile);

    peer->updatePlayoutDrain();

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
                peer->totalEstLatency = peer->smoothPingTime.xbar + 2 * peer->buffertimeMs + adjms;
                if (peer->hasRealLatency)
                    peer->totalEstLatency = peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                int32_t buffer = static_cast<int32_t>(peer->buffertimeMs);
                if (peer->oursink)
                    peer->oursink->set_buffersize(buffer);
                peer->fillRatioSlow.reset();
                peer->fillRatio.reset();
                peer->latencyDirty = true;
            }
        } else if (restoreFromChat) {
            const float floorMs = RoomJitterTuning::jitterFloor(
                minBufMs, peer->smoothPingTime.s2xx, peer->fillRatio.xbar, profile.jitterFloorMaxAllowanceMs);
            const float target = jmax(minBufMs, floorMs);
            peer->buffertimeMs = target;
            peer->totalEstLatency = peer->smoothPingTime.xbar + 2 * peer->buffertimeMs + adjms;
            int32_t buffer = static_cast<int32_t>(peer->buffertimeMs);
            if (peer->oursink)
                peer->oursink->set_option(aoo_opt_buffersize_rebuffer, AOO_ARG(buffer));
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
    if (!peer || !peer->endpoint)
        return;
    char buf[64];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_SESSIONMODE) << static_cast<osc::int32>(mode) << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in SESSIONMODE message constructions: " << e.what());
        return;
    }
    sendPeerMessage(peer, msg.Data(), static_cast<int32_t>(msg.Size()));
}

void SonobusAudioProcessor::broadcastSessionMode(RoomSessionMode::Mode mode)
{
    const ScopedReadLock sl(mCoreLock);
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
        const ScopedReadLock sl(mCoreLock);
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
    if (!peer || !peer->endpoint)
        return;
    char buf[512];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_ROOMTITLE) << title.toRawUTF8() << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in ROOMTITLE message construction: " << e.what());
        return;
    }
    sendPeerMessage(peer, msg.Data(), static_cast<int32_t>(msg.Size()));
}

void SonobusAudioProcessor::broadcastRoomTitle(const String& title)
{
    const ScopedReadLock sl(mCoreLock);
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

bool SonobusAudioProcessor::isRoomLocked() const
{
    const ScopedLock sl(mRoomLockMutex);
    return mRoomLock.isLocked();
}

String SonobusAudioProcessor::getRoomLockHost() const
{
    const ScopedLock sl(mRoomLockMutex);
    return String::fromUTF8(mRoomLock.hostName().c_str());
}

bool SonobusAudioProcessor::canToggleRoomLock() const
{
    const std::string localUser = getCurrentUsername().toStdString();
    const ScopedLock sl(mRoomLockMutex);
    return mRoomLock.canToggle(localUser);
}

bool SonobusAudioProcessor::setRoomLocked(bool locked)
{
    const String localUser = getCurrentUsername();
    const std::string localUserStd = localUser.toStdString();

    String notifyHost;
    bool notifyLocked = false;

    if (locked) {
        std::vector<std::string> currentUsers;
        {
            const ScopedReadLock rl(mCoreLock);
            currentUsers.reserve(static_cast<size_t>(mRemotePeers.size()));
            for (int i = 0; i < mRemotePeers.size(); ++i) {
                const auto* peer = mRemotePeers.getUnchecked(i);
                if (peer && peer->userName.isNotEmpty())
                    currentUsers.push_back(peer->userName.toStdString());
            }
        }
        {
            const ScopedLock sl(mRoomLockMutex);
            if (mRoomLock.isLocked() && !mRoomLock.canToggle(localUserStd))
                return false;
            mRoomLock.lock(localUserStd, currentUsers);
            notifyLocked = mRoomLock.isLocked();
            notifyHost = String::fromUTF8(mRoomLock.hostName().c_str());
        }
    } else {
        const ScopedLock sl(mRoomLockMutex);
        if (!mRoomLock.unlock(localUserStd))
            return false;
        notifyLocked = mRoomLock.isLocked();
        notifyHost = String::fromUTF8(mRoomLock.hostName().c_str());
    }

    broadcastRoomLock();
    clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockStateChanged, this, notifyLocked, notifyHost);
    return true;
}

bool SonobusAudioProcessor::allowUserIntoLockedRoom(const String& userName)
{
    const String localUser = getCurrentUsername();
    const std::string localUserStd = localUser.toStdString();
    const std::string targetStd = userName.trim().toStdString();
    if (targetStd.empty())
        return false;

    bool added = false;
    {
        const ScopedLock sl(mRoomLockMutex);
        if (!mRoomLock.isLocked() || !mRoomLock.canToggle(localUserStd))
            return false;
        added = mRoomLock.allowUser(targetStd);
    }
    if (added)
        broadcastRoomLock();
    return added;
}

StringArray SonobusAudioProcessor::getRoomLockAllowedUsers() const
{
    StringArray users;
    const ScopedLock sl(mRoomLockMutex);
    for (const auto& user : mRoomLock.allowedUsers())
        users.add(String::fromUTF8(user.c_str()));
    return users;
}

void SonobusAudioProcessor::resetRoomLock(bool notifyListeners)
{
    bool wasLocked = false;
    {
        const ScopedLock sl(mRoomLockMutex);
        wasLocked = mRoomLock.isLocked();
        mRoomLock.reset();
    }
    if (notifyListeners && wasLocked) {
        clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockStateChanged, this, false, String());
    }
}

void SonobusAudioProcessor::sendRoomLockToEndpoint(EndpointState* endpoint, bool locked, const String& hostName,
                                                   uint64_t revision, const String& encodedAllowedUsers, bool rejected)
{
    if (!endpoint)
        return;
    const uint64_t safeRevision = std::min(revision, roomlock::kMaxRevision);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    try {
        msg << osc::BeginMessage(SONOBUS_FULLMSG_ROOMLOCK) << static_cast<osc::int32>(locked ? 1 : 0)
            << hostName.toRawUTF8() << static_cast<osc::int64>(safeRevision) << encodedAllowedUsers.toRawUTF8()
            << static_cast<osc::int32>(rejected ? 1 : 0) << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in ROOMLOCK message construction: " << e.what());
        return;
    }
    endpoint_send(endpoint, msg.Data(), static_cast<int32_t>(msg.Size()));
}

void SonobusAudioProcessor::sendRoomLockToPeer(RemotePeer* peer)
{
    if (!peer || !peer->endpoint)
        return;
    bool locked = false;
    String hostName;
    uint64_t revision = 0;
    String encodedAllowed;
    {
        const ScopedLock sl(mRoomLockMutex);
        locked = mRoomLock.isLocked();
        hostName = String::fromUTF8(mRoomLock.hostName().c_str());
        revision = mRoomLock.revision();
        encodedAllowed = String::fromUTF8(roomlock::encodeAllowedUsers(mRoomLock.allowedUsers()).c_str());
    }
    sendRoomLockToEndpoint(peer->endpoint, locked, hostName, revision, encodedAllowed, false);
}

void SonobusAudioProcessor::broadcastRoomLock()
{
    bool locked = false;
    String hostName;
    uint64_t revision = 0;
    String encodedAllowed;
    {
        const ScopedLock sl(mRoomLockMutex);
        locked = mRoomLock.isLocked();
        hostName = String::fromUTF8(mRoomLock.hostName().c_str());
        revision = mRoomLock.revision();
        encodedAllowed = String::fromUTF8(roomlock::encodeAllowedUsers(mRoomLock.allowedUsers()).c_str());
    }

    const ScopedReadLock rl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (peer && peer->endpoint)
            sendRoomLockToEndpoint(peer->endpoint, locked, hostName, revision, encodedAllowed, false);
    }
}

bool SonobusAudioProcessor::resolveAuthorizedOscPeer(EndpointState* endpoint, AuthorizedOscPeer& outPeer,
                                                     bool requireJoinedGroup)
{
    outPeer = {};
    if (endpoint == nullptr || isAddressBlocked(endpoint->ipaddr))
        return false;

    const String currentGroup = getCurrentJoinedGroup();
    if (requireJoinedGroup && currentGroup.isEmpty())
        return false;

    const ScopedReadLock rl(mCoreLock);
    RemotePeer* peer = findRemotePeer(endpoint, -1);
    if (peer == nullptr)
        return false;

    if (currentGroup.isNotEmpty() && peer->groupName != currentGroup)
        return false;

    String resolvedUserName = peer->userName;
    if (resolvedUserName.isEmpty()) {
        const ScopedLock nicknameLock(peer->advertisedNicknameLock);
        resolvedUserName = peer->advertisedNickname;
    }

    outPeer.userName = resolvedUserName;
    outPeer.groupName = peer->groupName;
    outPeer.currentGroup = currentGroup;
    return true;
}

bool SonobusAudioProcessor::canHandleUnknownEndpointOscMessage(const char* msg, int32_t n)
{
    int32_t type = SONOBUS_MSGTYPE_UNKNOWN;
    if (!sonobusOscParsePattern(msg, n, type))
        return false;

    // Peer-only control messages require an existing RemotePeer or known group endpoint.
    switch (type) {
    case SONOBUS_MSGTYPE_PING:
    case SONOBUS_MSGTYPE_CHAT:
    case SONOBUS_MSGTYPE_REQLATINFO:
    case SONOBUS_MSGTYPE_LATINFO:
    case SONOBUS_MSGTYPE_SUGGESTLAT:
    case SONOBUS_MSGTYPE_SUGGESTGROUP:
    case SONOBUS_MSGTYPE_BLOCKEDINFO:
        break;
    default:
        return false;
    }

    try {
        osc::ReceivedPacket packet(msg, n);
        osc::ReceivedMessage message(packet);
        (void)message;
        return true;
    } catch (const osc::Exception&) {
        return false;
    }
}

bool SonobusAudioProcessor::handleOtherMessage(EndpointState* endpoint, const char* msg, int32_t n)
{
    // try to parse it as an OSC /sb  message
    int32_t type = SONOBUS_MSGTYPE_UNKNOWN;
    int32_t onset = 0;

    if (!(onset = sonobusOscParsePattern(msg, n, type))) {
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
                outmsg << osc::BeginMessage(SONOBUS_FULLMSG_PINGACK) << osc::TimeTag(tt) << osc::TimeTag(tt2)
                       << osc::EndMessage;
            } catch (const osc::Exception& e) {
                DBG("exception in pingack message constructions: " << e.what());
                return false;
            }

            endpoint_send(endpoint, outmsg.Data(), (int)outmsg.Size());

            DBG("Received ping from " << endpoint->ipaddr << ":" << endpoint->port << "  stamp: " << tt);

        } else if (type == SONOBUS_MSGTYPE_PINGACK) {
            // received from the other side
            // args: t:origtime t:theirtime

            auto it = message.ArgumentsBegin();
            auto tt = (it++)->AsTimeTag();
            auto tt2 = (it++)->AsTimeTag();
            auto tt3 = aoo_osctime_get(); // use real system time

            handlePingEvent(endpoint, tt, tt2, tt3); // jlc

        } else if (type == SONOBUS_MSGTYPE_PEERINFO) {
            // peerinfo message arguments:
            // blob containing JSON
            auto it = message.ArgumentsBegin();

            const void* infojson;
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
                const ScopedReadLock sl(mCoreLock);

                // find remote peer
                RemotePeer* peer = findRemotePeer(endpoint, -1);
                if (!peer) {
                    DBG("Could not find peer for endpoint");
                    return false;
                }

                handleRemotePeerInfoUpdate(peer, infodata);
            }

        } else if (type == SONOBUS_MSGTYPE_LAYOUTINFO) {
            // layout info message arguments:
            // i:sourceid  b:<blob containing valuetree in binary form>
            auto it = message.ArgumentsBegin();
            auto sourceid = (it++)->AsInt32();

            const void* info;
            osc::osc_bundle_element_size_t size;

            (it++)->AsBlob(info, size);
            // jlc

            ValueTree tree = ValueTree::readFromData(info, size);

            if (!tree.isValid()) {
                DBG("layoutinfo parsing failed ");
                return false;
            } else {
                DBG("Got layoutinfo");
            }

            bool changed = false;

            {
                const ScopedReadLock sl(mCoreLock);

                // find remote peer
                RemotePeer* peer = findRemotePeer(endpoint, sourceid);
                if (!peer) {
                    DBG("Could not find peer for endpoint: " << endpoint->ipaddr << "src: " << sourceid);
                } else {
                    peer->recvdChanLayout = true;
                    applyLayoutFormatToPeer(peer, tree);
                    changed = true;
                }
            }

            if (changed) {
                clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "format");
            }

        } else if (type == SONOBUS_MSGTYPE_CHAT) {
            // chat message arguments:
            // s:groupname s:from s:targets s:tags s:message
            auto it = message.ArgumentsBegin();

            String group(CharPointer_UTF8((it++)->AsString()));
            (void)(it++)->AsString(); // untrusted 'from' field; replaced with authenticated peer identity
            String targets(CharPointer_UTF8((it++)->AsString()));
            String tags(CharPointer_UTF8((it++)->AsString()));
            String chatMessage(CharPointer_UTF8((it++)->AsString()));

            AuthorizedOscPeer authPeer;
            if (resolveAuthorizedOscPeer(endpoint, authPeer)) {
                if (authPeer.currentGroup.isNotEmpty()) {
                    if (group.isNotEmpty() && group != authPeer.currentGroup)
                        return true;
                    group = authPeer.currentGroup;
                }

                SBChatEvent chatevent(SBChatEvent::UserType, group, authPeer.userName, targets, tags, chatMessage);
                mAllChatEvents.add(chatevent);
                clientListeners.call(&SonobusAudioProcessor::ClientListener::sbChatEventReceived, this, chatevent);
            }

        } else if (type == SONOBUS_MSGTYPE_REQLATINFO) {
            // received from the other side
            // args: none

            AuthorizedOscPeer authPeer;
            if (resolveAuthorizedOscPeer(endpoint, authPeer)) {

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
                           << osc::Blob(jsonstr.toRawUTF8(), (int)jsonstr.getNumBytesAsUTF8()) << osc::EndMessage;
                } catch (const osc::Exception& e) {
                    DBG("exception in reqlat message constructions: " << e.what());
                    return false;
                }

                endpoint_send(endpoint, outmsg.Data(), (int)outmsg.Size());

                DBG("Received REQLAT from " << endpoint->ipaddr << ":" << endpoint->port);
            }

        } else if (type == SONOBUS_MSGTYPE_LATINFO) {
            // latinfo message arguments:
            // blob containing JSON
            auto it = message.ArgumentsBegin();

            const void* infojson;
            osc::osc_bundle_element_size_t size;

            (it++)->AsBlob(infojson, size);

            AuthorizedOscPeer authPeer;
            if (!resolveAuthorizedOscPeer(endpoint, authPeer)) {
                return true;
            }

            String jsonstr = String::createStringFromData(infojson, size);

            juce::var infodata;
            auto result = juce::JSON::parse(jsonstr, infodata);
            if (result.failed()) {
                DBG("Peerinfo Json parsing failed: " << result.getErrorMessage());
                return false;
            }

            handleLatInfo(infodata, authPeer.userName);

        } else if (type == SONOBUS_MSGTYPE_SUGGESTLAT) {
            // received from the other side
            // args: s:username  f:latency

            auto it = message.ArgumentsBegin();
            (void)(it++)->AsString(); // untrusted 'username' field; replaced with authenticated peer identity
            auto latency = (it++)->AsFloat();

            AuthorizedOscPeer authPeer;
            if (resolveAuthorizedOscPeer(endpoint, authPeer) && std::isfinite(latency) && latency >= 0.0f) {
                clientListeners.call(&SonobusAudioProcessor::ClientListener::peerRequestedLatencyMatch, this,
                                     authPeer.userName, latency);
            }
        } else if (type == SONOBUS_MSGTYPE_SUGGESTGROUP) {
            // received from the other side
            // args: b:<json blob>

            auto it = message.ArgumentsBegin();
            if (message.ArgumentCount() >= 1) {
                const void* infojson;
                osc::osc_bundle_element_size_t size;

                (it++)->AsBlob(infojson, size);

                AuthorizedOscPeer authPeer;
                if (!resolveAuthorizedOscPeer(endpoint, authPeer)) {
                    return true;
                }

                String jsonstr = String::createStringFromData(infojson, size);

                juce::var infodata;
                auto result = juce::JSON::parse(jsonstr, infodata);

                if (result.wasOk() && infodata.isObject()) {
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

                    clientListeners.call(&SonobusAudioProcessor::ClientListener::peerSuggestedNewGroup, this,
                                         authPeer.userName, newgroup, grouppass, ispublic, otherpeers);
                }
            }
        } else if (type == SONOBUS_MSGTYPE_BLOCKEDINFO) {
            // received from the other side when they have blocked/unblocked us
            // args: s:username  b:blocked

            auto it = message.ArgumentsBegin();
            auto username = String(CharPointer_UTF8((it++)->AsString()));
            auto blocked = (it++)->AsBool();

            {
                const ScopedReadLock sl(mCoreLock);

                // find remote peer
                RemotePeer* peer = findRemotePeer(endpoint, -1);
                if (!peer) {
                    DBG("Could not find peer recv blockinfo for endpoint: " << endpoint->ipaddr);
                } else {
                    peer->blockedUs = blocked;
                    DBG("Remote peer " << username << " set blocked = " << (int)blocked);

                    if (blocked) {
                        peer->sendActive = false;
                        peer->oursource->stop();
                    }
                }
            }

            clientListeners.call(&SonobusAudioProcessor::ClientListener::peerBlockedInfoChanged, this, username,
                                 blocked);
        } else if (type == SONOBUS_MSGTYPE_SESSIONMODE) {
            // args: i:mode (0 = LowLatency, 1 = Chat)
            auto it = message.ArgumentsBegin();
            int32_t modeVal = (it++)->AsInt32();

            AuthorizedOscPeer authPeer;
            if (resolveAuthorizedOscPeer(endpoint, authPeer, true)) {
                // Never rebroadcast received mode changes; prevents broadcast storms / loops.
                setSessionMode(RoomSessionMode::modeFromInt(modeVal), false);
            }
        } else if (type == SONOBUS_MSGTYPE_ROOMTITLE) {
            // args: s:title (empty string resets to default room code title)
            auto it = message.ArgumentsBegin();
            const char* rawTitle = (it++)->AsString();

            AuthorizedOscPeer authPeer;
            if (rawTitle != nullptr && resolveAuthorizedOscPeer(endpoint, authPeer, true)) {
                setRoomTitle(String::fromUTF8(rawTitle), false);
            }
        } else if (type == SONOBUS_MSGTYPE_ROOMLOCK) {
            // args: i:locked s:hostName h:revision s:encodedAllowedUsers i:rejectedFlag
            auto it = message.ArgumentsBegin();
            const int32_t lockedVal = (it++)->AsInt32();
            const char* rawHost = (it++)->AsString();
            const int64_t revVal = (it++)->AsInt64();
            const char* rawAllowed = (it++)->AsString();
            const int32_t rejectedFlag = (it++)->AsInt32();

            if (!isAddressBlocked(endpoint->ipaddr)) {
                const String currentGroup = getCurrentJoinedGroup();
                if (currentGroup.isNotEmpty()) {
                    String senderUser;
                    bool senderIsConnectedPeer = false;
                    bool senderIsKnownGroupEndpoint = false;
                    {
                        const ScopedReadLock rl(mCoreLock);
                        if (const RemotePeer* peer = findRemotePeer(endpoint, -1)) {
                            if (peer->groupName == currentGroup) {
                                senderIsConnectedPeer = true;
                                senderIsKnownGroupEndpoint = true;
                                senderUser = peer->userName;
                            }
                        }
                        if (!senderIsConnectedPeer) {
                            const auto knownIt = mKnownGroupPeerEndpoints.find(endpoint);
                            if (knownIt != mKnownGroupPeerEndpoints.end() &&
                                knownIt->second.groupName == currentGroup) {
                                senderIsKnownGroupEndpoint = true;
                                senderUser = knownIt->second.userName;
                            }
                        }
                    }

                    const String hostName = rawHost ? String::fromUTF8(rawHost) : String();
                    const std::string hostStd = rawHost ? std::string(rawHost) : std::string();
                    const std::string senderStd = senderUser.toStdString();
                    const bool validRevision = (revVal > 0 && static_cast<uint64_t>(revVal) <= roomlock::kMaxRevision);

                    if (rejectedFlag == 1) {
                        constexpr double kRoomLockJoinRejectionWindowSec = 10.0;
                        const double elapsedSec = getElapsedConnectedTime();
                        const bool inInitialJoinWindow =
                            (elapsedSec >= 0.0 && elapsedSec <= kRoomLockJoinRejectionWindowSec);
                        const std::string localUserStd = getCurrentUsername().toStdString();
                        bool acceptRejection = false;
                        if (lockedVal != 0 && validRevision) {
                            const ScopedLock sl(mRoomLockMutex);
                            acceptRejection =
                                mRoomLock.shouldAcceptRejection(localUserStd, senderStd, hostStd, senderIsConnectedPeer,
                                                                senderIsKnownGroupEndpoint, inInitialJoinWindow);
                        }
                        if (acceptRejection) {
                            clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockBlockedJoin, this,
                                                 hostName, true);
                            leaveServerGroup(currentGroup);
                        }
                    } else if (senderIsConnectedPeer && validRevision) {
                        const std::string allowedStd = rawAllowed ? std::string(rawAllowed) : std::string();
                        const auto allowedUsers = roomlock::decodeAllowedUsers(allowedStd);
                        const uint64_t revision = static_cast<uint64_t>(revVal);
                        const bool locked = (lockedVal != 0);
                        bool changed = false;
                        bool appliedLocked = false;
                        String appliedHost;
                        {
                            const ScopedLock sl(mRoomLockMutex);
                            changed = mRoomLock.applyRemoteUpdate(senderStd, locked, hostStd, revision, allowedUsers);
                            if (changed) {
                                appliedLocked = mRoomLock.isLocked();
                                appliedHost = String::fromUTF8(mRoomLock.hostName().c_str());
                            }
                        }
                        if (changed) {
                            clientListeners.call(&SonobusAudioProcessor::ClientListener::roomLockStateChanged, this,
                                                 appliedLocked, appliedLocked ? appliedHost : String());
                        }
                    }
                }
            }
        }
        return true;
    } catch (const osc::Exception& e) {
        DBG("exception in handleOtherMessage: " << e.what());
    }
    return false;
}

bool SonobusAudioProcessor::sendChatEvent(const SBChatEvent& event)
{
    // /sb/chat s:groupname s:from s:targets s:tags s:message

    // if peerindex < 0 - send to all peers
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_CHAT) << event.group.toRawUTF8() << event.from.toRawUTF8()
            << event.targets.toRawUTF8() << event.tags.toRawUTF8() << event.message.toRawUTF8() << osc::EndMessage;

    } catch (const osc::Exception& e) {
        DBG("exception in chat message constructions: " << e.what());
        return false;
    }

    StringArray targetnames = StringArray::fromTokens(event.targets, "|", "");

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);

        if (!targetnames.isEmpty() && !targetnames.contains(peer->userName))
            continue;

        DBG("Sending chat message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());
    }

    return true;
}

void SonobusAudioProcessor::applyLatInfoEntriesLocked(const juce::var& infolist, const String& expectedDestName,
                                                      int peerCount)
{
    if (!infolist.isArray() || expectedDestName.isEmpty() || peerCount <= 0)
        return;

    const int64_t dynamicTotalCap = static_cast<int64_t>(peerCount + 1) * static_cast<int64_t>(peerCount);
    const int maxTotalEntries = static_cast<int>(std::min<int64_t>(kMaxLatInfoTotalEntries, dynamicTotalCap));
    const int maxEntriesPerDest = std::min(kMaxLatInfoEntriesPerMessage, peerCount);
    const int maxInspect = std::min(infolist.size(), kMaxLatInfoEntriesPerMessage);

    int existingForDest = 0;
    for (const auto& existing : mLatInfoList) {
        if (existing.destName == expectedDestName)
            ++existingForDest;
    }

    for (int i = 0; i < maxInspect; ++i) {
        const auto& infodata = infolist[i];
        if (!infodata.isObject())
            continue;

        LatInfo latinfo;
        latinfo.sourceName = infodata.getProperty("srcname", "").toString();
        latinfo.destName = infodata.getProperty("destname", "").toString();
        latinfo.latencyMs = static_cast<float>(infodata.getProperty("latms", 0.0f));

        if (latinfo.sourceName.isEmpty() || latinfo.destName != expectedDestName)
            continue;

        if (!std::isfinite(latinfo.latencyMs) || latinfo.latencyMs < 0.0f)
            continue;

        bool updated = false;
        for (int j = 0; j < mLatInfoList.size(); ++j) {
            auto& existing = mLatInfoList.getReference(j);
            if (existing.sourceName == latinfo.sourceName && existing.destName == latinfo.destName) {
                existing.latencyMs = latinfo.latencyMs;
                updated = true;
                break;
            }
        }

        if (!updated && existingForDest < maxEntriesPerDest && mLatInfoList.size() < maxTotalEntries) {
            mLatInfoList.add(latinfo);
            ++existingForDest;
        }

        DBG("latinfo: srcname: " << latinfo.sourceName << "  dest: " << latinfo.destName
                                 << "  latms: " << latinfo.latencyMs);
    }
}

void SonobusAudioProcessor::handleLatInfo(const juce::var& infolist, const String& expectedDestName)
{
    int peerCount = 0;
    {
        const ScopedReadLock rl(mCoreLock);
        peerCount = mRemotePeers.size();
    }

    const ScopedLock sl(mLatInfoLock);
    applyLatInfoEntriesLocked(infolist, expectedDestName, peerCount);
}

juce::var SonobusAudioProcessor::getAllLatInfo()
{
    juce::var infolist;

    const ScopedReadLock sl(mCoreLock);

    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (!peer)
            continue;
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

void SonobusAudioProcessor::sendBlockedInfoMessage(EndpointState* endpoint, bool blocked)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream outmsg(buf, sizeof(buf));

    try {

        outmsg << osc::BeginMessage(SONOBUS_FULLMSG_BLOCKEDINFO) << getCurrentUsername().toRawUTF8() << blocked
               << osc::EndMessage;

    } catch (const osc::Exception& e) {
        DBG("exception in blockedinfo message constructions: " << e.what());
        return;
    }

    endpoint_send(endpoint, outmsg.Data(), (int)outmsg.Size());
}

void SonobusAudioProcessor::sendReqLatInfoToAll()
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_REQLATINFO) << osc::EndMessage;

    } catch (const osc::Exception& e) {
        DBG("exception in reqlat message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);

        DBG("Sending reqlat message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());
    }
}

void SonobusAudioProcessor::sendLatencyMatchToAll(float latency)
{
    // suggest to all that they should adjust all receiving latencies to be this value

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    try {

        msg << osc::BeginMessage(SONOBUS_FULLMSG_SUGGESTLAT) << getCurrentUsername().toRawUTF8() << latency
            << osc::EndMessage;

    } catch (const osc::Exception& e) {
        DBG("exception in suggestlat message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);

        DBG("Sending suggestlat: " << latency << " message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());
    }
}

void SonobusAudioProcessor::beginLatencyMatchProcedure()
{
    const auto localLatInfo = getAllLatInfo();
    const auto localUser = getCurrentUsername();
    int peerCount = 0;
    {
        const ScopedReadLock rl(mCoreLock);
        peerCount = mRemotePeers.size();
    }

    {
        const ScopedLock sl(mLatInfoLock);
        mLatInfoList.clearQuick();

        // add our own info
        applyLatInfoEntriesLocked(localLatInfo, localUser, peerCount);
    }

    sendReqLatInfoToAll();
}

bool SonobusAudioProcessor::isLatencyMatchProcedureReady()
{
    // we expect an entry for every directional path in the mesh
    int peerCount = 0;
    {
        const ScopedReadLock rl(mCoreLock);
        peerCount = mRemotePeers.size();
    }
    const ScopedLock sl(mLatInfoLock);
    int totpeers = peerCount + 1;
    int predictedSize =
        static_cast<int>(std::min<int64_t>(kMaxLatInfoTotalEntries, static_cast<int64_t>(totpeers) * (totpeers - 1)));

    return mLatInfoList.size() >= predictedSize;
}

void SonobusAudioProcessor::getLatencyInfoList(Array<LatInfo>& retlist)
{
    const ScopedLock sl(mLatInfoLock);
    retlist.addArray(mLatInfoList);
}

void SonobusAudioProcessor::commitLatencyMatch(float latency)
{
    // Adjust the jitter buffer for each peer with extra values to pad up to the requested latency

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);

        const auto basebuftimeMs =
            jmax(getMinimumRemotePeerBufferTime(),
                 peer->netBufAutoBaseline > 0.0f ? peer->netBufAutoBaseline : peer->buffertimeMs);
        const auto baseline = estimateIncomingLatencyMs(*peer, basebuftimeMs);

        if (baseline < latency) {
            // we can add some padding
            auto padms = (latency - baseline);
            auto newbuftime = basebuftimeMs + padms;
            DBG("Adding " << padms << " ms of padding for peer: " << i);
            setRemotePeerBufferTime(i, newbuftime);
            // now set the auto baseline
        }
        peer->latencyMatched = true;
        peer->updatePlayoutDrain();
    }
}

void SonobusAudioProcessor::suggestNewGroupToPeers(const String& group, const String& groupPass,
                                                   const StringArray& peernames, bool ispublic)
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
            << osc::Blob(jsonstr.toRawUTF8(), (int)jsonstr.getNumBytesAsUTF8()) << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in suggest group message constructions: " << e.what());
        return;
    }

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (peernames.contains(peer->userName)) {
            DBG("Sending invite to new group: " << group << " message to " << i);
            this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());
        }
    }
}

void SonobusAudioProcessor::handleRemotePeerInfoUpdate(RemotePeer* peer, const juce::var& infodata)
{
    const bool supportsReverb = (bool)infodata.getProperty("sharedReverb", false);
    if (peer->supportsSharedReverb.get() != supportsReverb) {
        peer->supportsSharedReverb = supportsReverb;
        markSharedReverbDestinationsDirty();
    }
    // core read lock already held

    // infodata should contain useful info

    DBG("peerinfo: Handle remote peerinfo update ");

    bool nicknameChanged = false;
    if (peer->userName.isEmpty() && infodata.hasProperty("nickname")) {
        const auto nickname =
            infodata.getProperty("nickname", "").toString().substring(0, AooServerConnectionInfo::maxNicknameLength);
        const ScopedLock lock(peer->advertisedNicknameLock);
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
        int nettype = infodata.getProperty("nettype", (int)RemoteNetTypeUnknown);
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

void SonobusAudioProcessor::sendRemotePeerInfoUpdate(int index, RemotePeer* topeer)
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

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (topeer && topeer != peer)
            continue;
        if (index >= 0 && index != i)
            continue;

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
                << osc::Blob(jsonstr.toRawUTF8(), (int)jsonstr.getNumBytesAsUTF8()) << osc::EndMessage;
        } catch (const osc::Exception& e) {
            DBG("exception in PEERINFO message constructions: " << e.what());
            continue;
        }

        DBG("Sending peerinfo message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());

        // SonoRoom: keep late joiners in sync with the current Chat session mode and custom room title.
        if (getSessionMode() == RoomSessionMode::Mode::Chat)
            sendSessionModeToPeer(peer, RoomSessionMode::Mode::Chat);
        const auto currentRoomTitle = getRoomTitle();
        if (currentRoomTitle.isNotEmpty())
            sendRoomTitleToPeer(peer, currentRoomTitle);
        if (isRoomLocked())
            sendRoomLockToPeer(peer);

        if (index == i || topeer == peer)
            break;
    }
}

void SonobusAudioProcessor::sendPingEvent(RemotePeer* peer)
{

    auto tt = aoo_osctime_get();

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream outmsg(buf, sizeof(buf));

    try {
        outmsg << osc::BeginMessage(SONOBUS_FULLMSG_PING) << osc::TimeTag(tt) << osc::EndMessage;
    } catch (const osc::Exception& e) {
        DBG("exception in ping message construction: " << e.what());
        return;
    }

    sendPeerMessage(peer, outmsg.Data(), (int32_t)outmsg.Size());

    DBG("Sent ping to peer: " << peer->endpoint->ipaddr);
}

void SonobusAudioProcessor::handlePingEvent(EndpointState* endpoint, uint64_t tt1, uint64_t tt2, uint64_t tt3)
{
    double diff1 = aoo_osctime_duration(tt1, tt2) * 1000.0;
    double diff2 = aoo_osctime_duration(tt2, tt3) * 1000.0;
    double rtt = aoo_osctime_duration(tt1, tt3) * 1000.0;

    const ScopedReadLock sl(mCoreLock);

    auto* peer = findRemotePeer(endpoint, -1);
    if (!peer)
        return;

    peer->lastPingAckMs = Time::getMillisecondCounterHiRes();
    // smooth it
    peer->pingTime = rtt; // * 0.5;
    if (rtt < 600.0) {
        peer->smoothPingTime.Z *= 0.5f;
        peer->smoothPingTime.push(peer->pingTime);
    }

    DBG("ping recvd from " << peer->endpoint->ipaddr << ":" << peer->endpoint->port << " -- " << diff1 << " " << diff2
                           << " " << rtt << " smooth: " << peer->smoothPingTime.xbar
                           << " stdev: " << peer->smoothPingTime.s2xx);

    if (!peer->hasRealLatency) {
        peer->totalEstLatency =
            peer->smoothPingTime.xbar + 2 * peer->buffertimeMs + (1e3 * currSamplesPerBlock / getSampleRate());
    }

    peer->gotNewStylePing = true;
}
