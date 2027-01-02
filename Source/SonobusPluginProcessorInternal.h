// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#pragma once

#include "SonobusPluginProcessor.h"

#include "RunCumulantor.h"
#include "RoomAudioBufferCapacity.h"
#include "RoomCodecPolicy.h"
#include "RoomJitterTuning.h"
#include "RoomMixerPan.h"
#include "RoomNetQos.h"
#include "RoomSafetyGuard.h"
#include "RoomSharedReverbSend.h"
#include "RoomSharedAuxBus.h"
#include "RoomPeerReceiveInsert.h"
#include "RoomReconnectState.h"
#include "RoomDirectInvitePolicy.h"

#if defined(SONOROOM_RTSAN)
#include <sanitizer/rtsan_interface.h>
#endif

#include "aoo/aoo_net.h"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_opus.h"
#include "../deps/aoo/lib/src/relay_protocol.hpp"

#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <algorithm>
#include <exception>

#include "Metronome.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <WinSock2.h>
#include <WS2tcpip.h>
typedef int socklen_t;
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#endif

// OSC message paths used by peer control messages.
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

#define SONOBUS_MSG_ROOMLOCK "/roomlock"
#define SONOBUS_MSG_ROOMLOCK_LEN 9
#define SONOBUS_FULLMSG_ROOMLOCK SONOBUS_MSG_DOMAIN SONOBUS_MSG_ROOMLOCK

#define MAX_DELAY_SAMPLES 192000
#define SENDBUFSIZE_SCALAR 2.0f
#define PEER_PING_INTERVAL_MS 2000.0

// Shared internal declarations for the SonobusAudioProcessor implementation split.
inline constexpr const char* recentsCollectionKey = "RecentConnections";
inline constexpr const char* recentsItemKey = "ServerConnectionInfo";

inline constexpr const char* extraStateCollectionKey = "ExtraState";
inline constexpr const char* useSpecificUdpPortKey = "UseUdpPort";
inline constexpr const char* changeQualForAllKey = "ChangeQualForAll";
inline constexpr const char* changeRecvQualForAllKey = "ChangeRecvQualForAll";
inline constexpr const char* defRecordOptionsKey = "DefaultRecordingOptions";
inline constexpr const char* defRecordFormatKey = "DefaultRecordingFormat";
inline constexpr const char* defRecordBitsKey = "DefaultRecordingBitsPerSample";
inline constexpr const char* recordSelfPreFxKey = "RecordSelfPreFx";
inline constexpr const char* recordSelfSilenceMutedKey = "RecordSelfSilenceWhenMuted";
inline constexpr const char* recordFinishOpenKey = "RecordFinishOpen";
inline constexpr const char* defRecordDirKey = "DefaultRecordDir";
inline constexpr const char* defRecordDirURLKey = "DefaultRecordDirURL";
inline constexpr const char* lastBrowseDirKey = "LastBrowseDir";
inline constexpr const char* sliderSnapKey = "SliderSnapToMouse";
inline constexpr const char* peerDisplayModeKey = "PeerDisplayMode";
inline constexpr const char* lastChatWidthKey = "lastChatWidth";
inline constexpr const char* lastChatShownKey = "lastChatShown";
inline constexpr const char* chatUseFixedWidthFontKey = "chatFixedWidthFont";
inline constexpr const char* chatFontSizeOffsetKey = "chatFontSizeOffset";
inline constexpr const char* linkMonitoringDelayTimesKey = "linkMonDelayTimes";
inline constexpr const char* langOverrideCodeKey = "langOverrideCode";
inline constexpr const char* uiScaleFactorKey = "uiScaleFactor";
inline constexpr const char* lastWindowWidthKey = "lastWindowWidth";
inline constexpr const char* lastWindowHeightKey = "lastWindowHeight";
inline constexpr const char* autoresizeDropRateThreshKey = "autoDropRateThreshNew";
inline constexpr const char* reconnectServerLossKey = "reconnServLoss";

inline constexpr const char* lastUsernameKey = "lastUsername";
inline constexpr const char* roomServerAddressKey = "roomServerAddress";
inline constexpr const char* liveModeEnabledKey = "liveModeEnabled";
inline constexpr const char* aooServerEnabledKey = "aooServerEnabled";
inline constexpr const char* sharedReverbSendMutedKey = "sharedReverbSendMuted";
inline constexpr const char* sharedReverbBypassedKey = "sharedReverbBypassed";
inline constexpr const char* sharedReverbHearEnabledKey = "sharedReverbHearEnabled";
inline constexpr const char* sharedReverbLevelKey = "sharedReverbLevel";
inline constexpr const char* sharedReverbWetOnlyKey = "sharedReverbWetOnly";
inline constexpr const char* sharedReverbPreFaderKey = "sharedReverbPreFader";
inline constexpr const char* sharedReverbPluginKey = "sharedReverbPlugin";
inline constexpr const char* selfStreamInsertKey = "selfStreamInsert";
inline constexpr const char* masterPreInsertKey = "masterInsert";
inline constexpr const char* masterPostInsertKey = "masterPostInsert";
inline constexpr const char* masterLimiterEnabledKey = "masterLimiterEnabled";
inline constexpr const char* masterLimiterThresholdDbKey = "masterLimiterThresholdDb";
inline constexpr const char* masterLimiterCeilingDbKey = "masterLimiterCeilingDb";
inline constexpr const char* masterInsertTargetKey = "masterInsertTarget";
inline constexpr const char* masterMonitorStreamMixKey = "masterMonitorStreamMix";
inline constexpr const char* mixerInsertWellHeightKey = "mixerInsertWellHeight";
inline constexpr const char* mixerInputBayCollapsedKey = "mixerInputBayCollapsed";
inline constexpr const char* mixerInputBayWidthKey = "mixerInputBayWidth";
inline constexpr const char* mixerLiveSmoothEnabledKey = "mixerLiveSmoothEnabled";
inline constexpr const char* mixerLiveSmoothDurationMsKey = "mixerLiveSmoothDurationMs";
inline constexpr const char* avatarCoachSeenKey = "avatarCoachSeen";
inline constexpr const char* mixerMetronomeModuleVisibleKey = "mixerMetronomeModuleVisible";
inline constexpr const char* mixerBackingModuleVisibleKey = "mixerBackingModuleVisible";
inline constexpr const char* mixerSharedReverbModuleVisibleKey = "mixerSharedReverbModuleVisible";
inline constexpr const char* mixerSharedReverbModuleExplicitKey = "mixerSharedReverbModuleExplicit";
inline constexpr const char* mixerAux2ModuleVisibleKey = "mixerAux2ModuleVisible";
inline constexpr const char* mixerModulesCoachSeenKey = "mixerModulesCoachSeen";
inline constexpr const char* vcaGroupGainsKey = "vcaGroupGains";
inline constexpr const char* vcaGroupMutesKey = "vcaGroupMutes";
inline constexpr const char* selfStreamVcaGroupKey = "selfStreamVcaGroup";
inline constexpr const char* cueMixModeEnabledKey = "cueMixModeEnabled";
inline constexpr const char* cueMasterOffsetGainKey = "cueMasterOffsetGain";
inline constexpr const char* sharedAux2NameKey = "sharedAux2Name";
inline constexpr const char* sharedAux2ReturnGainKey = "sharedAux2ReturnGain";
inline constexpr const char* sharedAux2MutedKey = "sharedAux2Muted";
inline constexpr const char* sharedAux2SoloedKey = "sharedAux2Soloed";
inline constexpr const char* sharedAux2BypassedKey = "sharedAux2Bypassed";
inline constexpr const char* sharedAux2ToMonitorKey = "sharedAux2ToMonitor";
inline constexpr const char* sharedAux2ToStreamKey = "sharedAux2ToStream";
inline constexpr const char* sharedAux2SelfSendGainKey = "sharedAux2SelfSendGain";
inline constexpr const char* sharedAux2RackKey = "sharedAux2Rack";
inline constexpr const char* inputChannelGainsKey = "inputChannelGains";
inline constexpr const char* inputDynGateEnabledKey = "inputDynGateEnabled";
inline constexpr const char* inputDynGateThreshDbKey = "inputDynGateThreshDb";
inline constexpr const char* inputDynGateRatioKey = "inputDynGateRatio";
inline constexpr const char* inputDynGateAttackMsKey = "inputDynGateAttackMs";
inline constexpr const char* inputDynGateReleaseMsKey = "inputDynGateReleaseMs";
inline constexpr const char* inputDynCompEnabledKey = "inputDynCompEnabled";
inline constexpr const char* inputDynCompThreshDbKey = "inputDynCompThreshDb";
inline constexpr const char* inputDynCompRatioKey = "inputDynCompRatio";
inline constexpr const char* inputDynCompAttackMsKey = "inputDynCompAttackMs";
inline constexpr const char* inputDynCompReleaseMsKey = "inputDynCompReleaseMs";
inline constexpr const char* inputDynCompMakeupDbKey = "inputDynCompMakeupDb";

inline constexpr const char* blockedAddressesKey = "BlockedAddresses";
inline constexpr const char* addressKey = "Address";
inline constexpr const char* addressValueKey = "value";

// static String inputEffectsStateKey("InputEffects");

inline constexpr const char* inputChannelGroupsStateKey = "InputChannelGroups";
inline constexpr const char* extraChannelGroupsStateKey = "ExtraChannelGroups";
inline constexpr const char* channelGroupsStateKey = "ChannelGroups";
inline constexpr const char* channelGroupsMultiStateKey = "MultiChannelGroups";
inline constexpr const char* channelGroupStateKey = "ChannelGroup";
inline constexpr const char* numChanGroupsKey = "numChanGroups";
inline constexpr const char* numMultiChanGroupsKey = "numMultiChanGroups";
inline constexpr const char* modifiedChanGroupsKey = "modifiedChanGroups";

inline constexpr const char* channelLayoutsKey = "ChannelLayouts";

inline constexpr const char* peerStateCacheMapKey = "PeerStateCacheMap";
inline constexpr const char* peerStateCacheKey = "PeerStateCache";
inline constexpr const char* peerNameKey = "name";
inline constexpr const char* peerLevelKey = "level";
inline constexpr const char* peerMonoPanKey = "pan";
inline constexpr const char* peerPan1Key = "span1";
inline constexpr const char* peerPan2Key = "span2";
inline constexpr const char* peerNetbufKey = "netbuf";
inline constexpr const char* peerNetbufAutoKey = "netbufauto";
inline constexpr const char* peerSendFormatKey = "sendformat";
inline constexpr const char* peerOrderPriorityKey = "orderpriority";
inline constexpr const char* peerReceiveInsertKey = "receiveInsert";
inline constexpr const char* peerSharedReverbTapModeKey = "sharedReverbTapMode";
inline constexpr const char* peerSharedAux2SendGainKey = "sharedAux2SendGain";
inline constexpr const char* peerVcaGroupKey = "vcaGroup";
inline constexpr const char* peerLastUsedTimeKey = "lastUsedTimeMs";

#define METER_RMS_SEC 0.03
#define MAX_PANNERS 64

#define ECHO_SINKSOURCE_ID 12321
#define DEFAULT_UDP_PORT 11000

#define UDP_OVERHEAD_BYTES 0 // 28

// get sockaddr, IPv4 or IPv6:
inline void* get_in_addr(struct sockaddr* sa)
{
    if (sa->sa_family == AF_INET)
        return &(((struct sockaddr_in*)sa)->sin_addr);
    return &(((struct sockaddr_in6*)sa)->sin6_addr);
}

inline int get_in_port(struct sockaddr* sa)
{
    if (sa->sa_family == AF_INET)
        return (((struct sockaddr_in*)sa)->sin_port);

    return (((struct sockaddr_in6*)sa)->sin6_port);
}

inline addrinfo* getAddressInfo(bool isDatagram, const String& hostName, int portNumber)
{
    struct addrinfo hints;
    zerostruct(hints);

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = isDatagram ? SOCK_DGRAM : SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;

    struct addrinfo* info = nullptr;

    if (getaddrinfo(hostName.toRawUTF8(), String(portNumber).toRawUTF8(), &hints, &info) == 0)
        return info;

    return nullptr;
}

struct SonobusAudioProcessor::EndpointState {
    EndpointState(String ipaddr_ = {}, int port_ = 0) : ipaddr(std::move(ipaddr_)), port(port_)
    {
        const ScopedLock sl(addressLock);
        resolveAddressLocked();
    }

    EndpointState(const struct sockaddr* sa, socklen_t saLen, String ipaddr_, int port_)
        : ipaddr(std::move(ipaddr_)), port(port_)
    {
        const ScopedLock sl(addressLock);
        setRawAddressLocked(sa, saLen);
    }

    DatagramSocket* owner = nullptr;
    String ipaddr;
    int port = 0;
    int64_t relayId = 0;
    aoo::net::iclient* relayClient = nullptr;
    roomnet::EndpointKey addrKey{};
    bool hasAddrKey = false;

    // Updates the destination host/port and re-resolves the cached sockaddr.
    bool setAddress(const String& newHost, int newPort)
    {
        const ScopedLock sl(addressLock);
        if (newHost == ipaddr && newPort == port && addressValid)
            return true;
        ipaddr = newHost;
        port = newPort;
        return resolveAddressLocked();
    }

    // Returns the cached sockaddr (AF_UNSPEC while unresolved).
    struct sockaddr* getRawAddr()
    {
        const ScopedLock sl(addressLock);
        return reinterpret_cast<struct sockaddr*>(&rawaddr);
    }

    // Sends one datagram directly to the cached sockaddr. No DNS lookup and no
    // shared socket state, so it is safe to call from any send/recv thread.
    int32_t sendRaw(const char* data, int32_t size)
    {
        if (owner == nullptr)
            return -1;
        const int rawHandle = owner->getRawSocketHandle();
#if JUCE_WINDOWS
        const SOCKET sock = static_cast<SOCKET>(rawHandle);
        if (sock == INVALID_SOCKET)
            return -1;
#else
        const int sock = rawHandle;
        if (sock < 0)
            return -1;
#endif
        struct sockaddr_storage dest {
        };
        socklen_t destLen = 0;
        {
            const ScopedLock sl(addressLock);
            if (!addressValid)
                return -1;
            dest = rawaddr;
            destLen = rawaddrlen;
        }
        const int result = static_cast<int>(::sendto(sock, data, static_cast<size_t>(size), 0,
                                                     reinterpret_cast<const struct sockaddr*>(&dest), destLen));
        if (result > 0)
            sentBytes.fetch_add(result + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);
        return result;
    }

    // runtime state
    std::atomic<int64_t> sentBytes{0};
    std::atomic<int64_t> recvBytes{0};
    std::atomic<int64_t> lastSeenMs{0};
    std::atomic<int32_t> activePins{0};

private:
    bool setRawAddressLocked(const struct sockaddr* sa, socklen_t saLen)
    {
        addressValid = false;
        rawaddrlen = 0;
        memset(&rawaddr, 0, sizeof(rawaddr));
        rawaddr.ss_family = AF_UNSPEC;
        if (sa == nullptr)
            return false;

        socklen_t expectedLen = 0;
        if (sa->sa_family == AF_INET)
            expectedLen = static_cast<socklen_t>(sizeof(struct sockaddr_in));
        else if (sa->sa_family == AF_INET6)
            expectedLen = static_cast<socklen_t>(sizeof(struct sockaddr_in6));
        else
            return false;

        if (saLen > 0 && saLen < expectedLen)
            return false;
        if (static_cast<size_t>(expectedLen) > sizeof(rawaddr))
            return false;

        memcpy(&rawaddr, sa, expectedLen);
        rawaddrlen = expectedLen;
        addressValid = true;
        return true;
    }

    // Held while the endpoint address changes, but never across sendto().
    bool resolveAddressLocked()
    {
        addressValid = false;
        rawaddrlen = 0;
        memset(&rawaddr, 0, sizeof(rawaddr));
        rawaddr.ss_family = AF_UNSPEC;
        if (ipaddr.isEmpty() || port <= 0)
            return false;

        struct addrinfo* info = getAddressInfo(true, ipaddr, port);
        if (info) {
            if (info->ai_addr != nullptr && info->ai_addrlen > 0 &&
                static_cast<size_t>(info->ai_addrlen) <= sizeof(rawaddr)) {
                memcpy(&rawaddr, info->ai_addr, info->ai_addrlen);
                rawaddrlen = static_cast<socklen_t>(info->ai_addrlen);
                addressValid = true;
            }
            freeaddrinfo(info);
        }
        return addressValid;
    }

    mutable CriticalSection addressLock;
    struct sockaddr_storage rawaddr {
    };
    socklen_t rawaddrlen = 0;
    bool addressValid = false;
};

inline constexpr int sharedWetSinkOffset = 1000000000;
inline constexpr int sharedWetSourceId = 2000000000;

enum { RemoteNetTypeUnknown = 0, RemoteNetTypeEthernet = 1, RemoteNetTypeWifi = 2, RemoteNetTypeMobileData = 3 };

struct SonobusAudioProcessor::RemotePeer {
    RemotePeer(EndpointState* ep = 0, int id_ = 0, aoo::isink::pointer oursink_ = 0,
               aoo::isource::pointer oursource_ = 0)
        : endpoint(ep), ourId(id_), oursink(std::move(oursink_)), oursource(std::move(oursource_))
    {
        for (int i = 0; i < MAX_PANNERS; ++i) {
            recvPan[i] = recvPanLast[i] = 0.0f;
            if ((i % 2) == 0) {
                recvStereoPan[i] = -1.0f;
            } else {
                recvStereoPan[i] = 1.0f;
            }
        }

        oursink.reset(aoo::isink::create(ourId));
        oursource.reset(aoo::isource::create(ourId));
        sharedWetSink.reset(aoo::isink::create(ourId + sharedWetSinkOffset));
    }

    EndpointState* endpoint = 0;
    int32_t ourId = AOO_ID_NONE;
    int32_t remoteSinkId = AOO_ID_NONE;
    int32_t remoteSourceId = AOO_ID_NONE;
    Atomic<bool> sharedReverbSinkReady{false};
    std::atomic<bool> inSharedReverbRoom{false};
    std::atomic<bool> isSharedReverbHost{false};
    aoo::isink::pointer oursink;
    aoo::isource::pointer oursource;
    std::shared_ptr<roompeerreceive::Insert> receiveInsert = std::make_shared<roompeerreceive::Insert>();
    SonobusAudioProcessor::SlotSnapshotListPtr receiveInsertSnapshot;
    mutable std::mutex receiveInsertSnapshotMutex;
    std::shared_ptr<std::atomic<bool>> receiveInsertAlive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<uint64_t>> receiveInsertGeneration = std::make_shared<std::atomic<uint64_t>>(0);

    ~RemotePeer()
    {
        if (receiveInsertAlive)
            receiveInsertAlive->store(false);
    }

    aoo::isink::pointer sharedWetSink;
    int sharedWetSinkBlockSize = 0;
    Atomic<bool> supportsSharedReverb{false};
    std::atomic<uint8_t> sharedReverbTapMode{static_cast<uint8_t>(roomsharedreverb::SendTapMode::inherit)};
    std::atomic<float> sharedAux2SendGain{0.0f};
    std::atomic<int8_t> vcaGroup{static_cast<int8_t>(roomvca::kUnassigned)};

    float gain = 1.0f;

    float buffertimeMs = 0.0f;
    float padBufferTimeMs = 0.0f;
    AutoNetBufferMode autosizeBufferMode = AutoNetBufferModeAutoFull;
    bool sendActive = false;
    bool recvActive = false;
    bool sendAllow = true;
    bool recvAllow = true;
    bool recvAllowCache = false; // used for recvmute all state
    bool sendAllowCache = true;
    bool soloed = false;
    bool invitedPeer = false;
    int formatIndex = -1; // default
    // SonoRoom: saved user LowLatency format while Chat mode is active
    int savedLowLatencyFormatIndex = -1;
    bool lowLatencyFormatSaved = false;
    bool playoutReserveDrainEnabled = true;
    AudioCodecFormatInfo recvFormat;
    int reqRemoteSendFormatIndex = -1; // no pref
    int packetsize = 600;
    int preRelayPacketsize = 600;
    bool relayCappedPacketsize = false;
    bool transportModeFailed = false;
    int sendChannels = 1;          // actual current send channel count
    int nominalSendChannels = 1;   // 0 matches input, 1 is 1, 2 is 2
    int sendChannelsOverride = -1; // -1 don't override
    int recvChannels = 0;
    float recvPan[MAX_PANNERS];
    float recvStereoPan[MAX_PANNERS]; // only use 2
    // runtime state
    float _lastgain = 0.0f;
    bool connected = false;
    String userName;
    CriticalSection advertisedNicknameLock;
    String advertisedNickname;
    String groupName;
    bool awaitingRoomRoster = false;
    int64_t dataPacketsReceived = 0;
    int64_t dataPacketsSent = 0;
    int64_t dataPacketsDropped = 0;
    int64_t dataPacketsResent = 0;
    double lastDroptime = 0;
    double lastDropRateSampleTime = 0;
    double resetDroptime = 0;
    int64_t lastDropCount = 0;
    double lastNetBufDecrTime = 0;
    double lastCodecChangeTime = 0; // SonoRoom: adaptive per-peer codec policy timestamp
    double netBufProbeCooldown = 10.0;
    float netBufAutoBaseline = 0.0f;
    bool autoNetbufInitCompleted = false;
    bool latencyMatched = false;
    void updatePlayoutDrain()
    {
        int32_t drain =
            playoutReserveDrainEnabled && autosizeBufferMode == AutoNetBufferModeAutoFull && !latencyMatched;
        oursink->set_option(aoo_opt_drain_playout_reserve, AOO_ARG(drain));
    }
    bool resetSafetyMuted = true;
    float pingTime = 0.0f; // ms
    double lastSendPingTimeMs = -1;
    double lastFormatRetryMs = -3000.0; // start eligible for an early retry once connected
    std::atomic<double> lastPingAckMs{0.0};
    double nextPeerRetryMs = 0.0;
    double peerRetryDelayMs = 1000.0;
    bool gotNewStylePing = false;
    bool haveSentFirstPeerInfo = false;
    stats::RunCumulantor1D smoothPingTime; // ms
    stats::RunCumulantor1D fillRatio;
    stats::RunCumulantor1D fillRatioSlow;
    stats::RunCumulantor1D fastDropRate;
    float totalEstLatency = 0.0f;         // ms
    float totalLatency = 0.0f;            // ms
    float bufferTimeAtRealLatency = 0.0f; // ms
    bool hasRealLatency = false;
    bool latencyDirty = false;
    AudioSampleBuffer workBuffer;
    std::atomic<bool> workBufferReady{false};

    void prepareWorkBuffer(int outputChannels, int blockSize)
    {
        const int channels = jmax(2, jmax(outputChannels, recvChannels));
        const int samples = jmax(2048, blockSize);
        if (workBuffer.getNumChannels() < channels || workBuffer.getNumSamples() < samples) {
            workBuffer.setSize(jmax(channels, workBuffer.getNumChannels()), jmax(samples, workBuffer.getNumSamples()),
                               false, false, true);
            workBufferReady.store(false, std::memory_order_relaxed);
        }
    }
    float recvPanLast[MAX_PANNERS];
    // metering
    foleys::LevelMeterSource sendMeterSource;
    foleys::LevelMeterSource recvMeterSource;
    std::atomic<float> recvMeterPeak{0.0f};
    std::atomic<float> mixerMeterPeak{0.0f};
    std::atomic<float> mixerMeterPeakR{0.0f};
    roomloudness::IntegratedLoudnessMeter mixerLoudnessMeter;
    bool viewExpanded = false;
    int orderPriority = -1;

    // channel groups
    SonoAudio::ChannelGroup chanGroups[MAX_CHANGROUPS];
    int numChanGroups = 1;
    bool modifiedChanGroups = false;
    bool modifiedMultiChanGroups = false;
    bool recvdChanLayout = false;
    SonoAudio::ChannelGroupParams lastMultiChanParams[MAX_CHANGROUPS];
    int lastMultiNumChanGroups = 0;
    // runtime state
    SonoAudio::ChannelGroupParams origChanParams[MAX_CHANGROUPS];
    int origNumChanGroups = 1;

    // remote info
    float remoteJitterBufMs = 0.0f;
    float remoteInLatMs = 0.0f;
    float remoteOutLatMs = 0.0f;
    int remoteNetType = RemoteNetTypeUnknown;
    bool remoteIsRecording = false;
    bool hasRemoteInfo = false;
    bool blockedUs = false;

    uint64_t recorderId = 0;

    ReadWriteLock sinkLock;
};

inline int32_t endpoint_send(void* e, const char* data, int32_t size)
{
    SonobusAudioProcessor::EndpointState* endpoint = static_cast<SonobusAudioProcessor::EndpointState*>(e);
    int result = -1;
    if (endpoint->relayClient) {
        result = endpoint->relayClient->send_relay(endpoint->relayId, data, size);
        if (result > 0)
            endpoint->sentBytes.fetch_add(result + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);
    } else {
        result = endpoint->sendRaw(data, size);
    }
    if (result < 0) {
        DBG("Error sending bytes to endpoint " << endpoint->ipaddr);
    }
    return result;
}

inline int32_t client_send(void* e, const char* data, int32_t size, void* raddr)
{
    SonobusAudioProcessor::EndpointState* endpoint = static_cast<SonobusAudioProcessor::EndpointState*>(e);
    if (endpoint == nullptr || endpoint->owner == nullptr || raddr == nullptr)
        return -1;

    const struct sockaddr* addr = static_cast<const struct sockaddr*>(raddr);
    socklen_t addrlen = 0;
    if (addr->sa_family == AF_INET)
        addrlen = sizeof(struct sockaddr_in);
    else if (addr->sa_family == AF_INET6)
        addrlen = sizeof(struct sockaddr_in6);
    else
        return -1;

    const int rawHandle = endpoint->owner->getRawSocketHandle();
#if JUCE_WINDOWS
    const SOCKET sock = static_cast<SOCKET>(rawHandle);
    if (sock == INVALID_SOCKET)
        return -1;
#else
    const int sock = rawHandle;
    if (sock < 0)
        return -1;
#endif

    const int result = static_cast<int>(::sendto(sock, data, static_cast<size_t>(size), 0, addr, addrlen));
    if (result > 0)
        endpoint->sentBytes.fetch_add(result + UDP_OVERHEAD_BYTES, std::memory_order_relaxed);
    return result;
}

class SonobusAudioProcessor::SendThread : public juce::Thread
{
public:
    SendThread(SonobusAudioProcessor& processor) : Thread("SonoBusSendThread"), _processor(processor) {}

    void run() override
    {

        setPriority(Thread::Priority::highest);

        bool shouldwait = false;

        while (!threadShouldExit()) {
            // don't overcall it, but make sure it runs consistently
            // if we are notified to send, the wait will return sooner than the timeout

            if (shouldwait) {
                _processor.mSendWaitable.wait(20);
            }

            auto sentinel = _processor.mNeedSendSentinel.get();

            _processor.doSendData();

            shouldwait = (sentinel == _processor.mNeedSendSentinel.get());
        }
        DBG("Send thread finishing");
    }

    SonobusAudioProcessor& _processor;
};

class SonobusAudioProcessor::RecvThread : public juce::Thread
{
public:
    RecvThread(SonobusAudioProcessor& processor) : Thread("SonoBusRecvThread"), _processor(processor) {}

    void run() override
    {

        setPriority(Thread::Priority::highest);

        while (!threadShouldExit()) {
            if (!_processor.mUdpSocket)
                break;

            const int ready = _processor.mUdpSocket->waitUntilReady(true, 20);
            if (ready == 1) {
                _processor.doReceiveData();
            } else if (ready < 0) {
                if (threadShouldExit())
                    break;
                Thread::sleep(1);
            }
        }

        DBG("Recv thread finishing");
    }

    SonobusAudioProcessor& _processor;
};

class SonobusAudioProcessor::EventThread : public juce::Thread
{
public:
    EventThread(SonobusAudioProcessor& processor) : Thread("SonoBusEventThread"), _processor(processor) {}

    void run() override
    {

        while (!threadShouldExit()) {

            _processor.mEventWaitable.wait(20);
            if (threadShouldExit())
                break;

            _processor.handleEvents();
        }

        DBG("Event thread finishing");
    }

    SonobusAudioProcessor& _processor;
};

class SonobusAudioProcessor::ServerThread : public juce::Thread
{
public:
    ServerThread(SonobusAudioProcessor& processor) : Thread("SonoBusServerThread"), _processor(processor) {}

    void run() override
    {
        try {
            if (_processor.mAooServer) {
                _processor.mAooServer->run();
            }
        } catch (const std::exception& e) {
            // Never let a peer-triggered error in the embedded AOO server
            // terminate the host process.
            DBG("Server thread exception: " << e.what());
        } catch (...) {
            DBG("Server thread unknown exception");
        }

        DBG("Server thread finishing");
    }

    SonobusAudioProcessor& _processor;
};

class SonobusAudioProcessor::ClientThread : public juce::Thread
{
public:
    ClientThread(SonobusAudioProcessor& processor) : Thread("SonoBusClientThread"), _processor(processor) {}

    void run() override
    {

        if (_processor.mAooClient) {
            _processor.mAooClient->run();
        }

        DBG("Client thread finishing");
    }

    SonobusAudioProcessor& _processor;
};

enum { OutMixBusIndex = 0, OutSelfBusIndex, OutUserBaseBusIndex, OutUserLastBusIndex = 9 };

#define ALTBUS_ACTIVE false
