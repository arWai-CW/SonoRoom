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
#include "RoomPeerReceiveInsert.h"
#include "RoomReconnectState.h"

#if defined(SONOROOM_RTSAN)
#include <sanitizer/rtsan_interface.h>
#endif


#include "aoo/aoo_net.h"
#include "aoo/aoo_pcm.h"
#include "aoo/aoo_opus.h"
#include "../deps/aoo/lib/src/relay_protocol.hpp"

#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include "mtdm.h"

#include <algorithm>

#include "LatencyMeasurer.h"
#include "Metronome.h"

using namespace SonoAudio;

#if JUCE_WINDOWS
#define NOMINMAX
#include <WinSock2.h>
#include <WS2tcpip.h>
typedef int socklen_t;
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netdb.h>
#endif

#define MAX_DELAY_SAMPLES 192000
#define SENDBUFSIZE_SCALAR 2.0f
#define PEER_PING_INTERVAL_MS 2000.0

// Shared internal declarations for the SonobusAudioProcessor implementation split.
inline String recentsCollectionKey("RecentConnections");
inline String recentsItemKey("ServerConnectionInfo");

inline String extraStateCollectionKey("ExtraState");
inline String useSpecificUdpPortKey("UseUdpPort");
inline String changeQualForAllKey("ChangeQualForAll");
inline String changeRecvQualForAllKey("ChangeRecvQualForAll");
inline String defRecordOptionsKey("DefaultRecordingOptions");
inline String defRecordFormatKey("DefaultRecordingFormat");
inline String defRecordBitsKey("DefaultRecordingBitsPerSample");
inline String recordSelfPreFxKey("RecordSelfPreFx");
inline String recordSelfSilenceMutedKey("RecordSelfSilenceWhenMuted");
inline String recordFinishOpenKey("RecordFinishOpen");
inline String defRecordDirKey("DefaultRecordDir");
inline String defRecordDirURLKey("DefaultRecordDirURL");
inline String lastBrowseDirKey("LastBrowseDir");
inline String sliderSnapKey("SliderSnapToMouse");
inline String disableShortcutsKey("DisableKeyShortcuts");
inline String peerDisplayModeKey("PeerDisplayMode");
inline String lastChatWidthKey("lastChatWidth");
inline String lastChatShownKey("lastChatShown");
inline String lastSoundboardWidthKey("lastSoundboardWidth");
inline String lastSoundboardShownKey("lastSoundboardShown");
inline String chatUseFixedWidthFontKey("chatFixedWidthFont");
inline String chatFontSizeOffsetKey("chatFontSizeOffset");
inline String linkMonitoringDelayTimesKey("linkMonDelayTimes");
inline String langOverrideCodeKey("langOverrideCode");
inline String uiScaleFactorKey("uiScaleFactor");
inline String useUnivFontKey("useUnivFont");
inline String lastWindowWidthKey("lastWindowWidth");
inline String lastWindowHeightKey("lastWindowHeight");
inline String autoresizeDropRateThreshKey("autoDropRateThreshNew");
inline String reconnectServerLossKey("reconnServLoss");

inline String compressorStateKey("CompressorState");
inline String expanderStateKey("ExpanderState");
inline String limiterStateKey("LimiterState");
inline String eqStateKey("ParametricEqState");

inline String lastUsernameKey("lastUsername");
inline String roomServerAddressKey("roomServerAddress");
inline String sharedReverbSendMutedKey("sharedReverbSendMuted");
inline String sharedReverbBypassedKey("sharedReverbBypassed");
inline String sharedReverbHearEnabledKey("sharedReverbHearEnabled");
inline String sharedReverbLevelKey("sharedReverbLevel");
inline String sharedReverbWetOnlyKey("sharedReverbWetOnly");
inline String sharedReverbPreFaderKey("sharedReverbPreFader");
inline String sharedReverbPluginKey("sharedReverbPlugin");
inline String selfStreamInsertKey("selfStreamInsert");
inline String masterPreInsertKey("masterInsert");
inline String masterPostInsertKey("masterPostInsert");
inline String masterLimiterEnabledKey("masterLimiterEnabled");
inline String masterLimiterThresholdDbKey("masterLimiterThresholdDb");
inline String masterLimiterCeilingDbKey("masterLimiterCeilingDb");
inline String masterInsertTargetKey("masterInsertTarget");
inline String masterMonitorStreamMixKey("masterMonitorStreamMix");
inline String mixerInsertWellHeightKey("mixerInsertWellHeight");
inline String mixerInputBayCollapsedKey("mixerInputBayCollapsed");
inline String mixerInputBayWidthKey("mixerInputBayWidth");
inline String mixerLiveSmoothEnabledKey("mixerLiveSmoothEnabled");
inline String mixerLiveSmoothDurationMsKey("mixerLiveSmoothDurationMs");

inline String blockedAddressesKey("BlockedAddresses");
inline String addressKey("Address");
inline String addressValueKey("value");


//static String inputEffectsStateKey("InputEffects");

inline String inputChannelGroupsStateKey("InputChannelGroups");
inline String extraChannelGroupsStateKey("ExtraChannelGroups");
inline String channelGroupsStateKey("ChannelGroups");
inline String channelGroupsMultiStateKey("MultiChannelGroups");
inline String channelGroupStateKey("ChannelGroup");
inline String numChanGroupsKey("numChanGroups");
inline String numMultiChanGroupsKey("numMultiChanGroups");
inline String modifiedChanGroupsKey("modifiedChanGroups");

inline String channelLayoutsKey("ChannelLayouts");


inline String peerStateCacheMapKey("PeerStateCacheMap");
inline String peerStateCacheKey("PeerStateCache");
inline String peerNameKey("name");
inline String peerLevelKey("level");
inline String peerMonoPanKey("pan");
inline String peerPan1Key("span1");
inline String peerPan2Key("span2");
inline String peerNetbufKey("netbuf");
inline String peerNetbufAutoKey("netbufauto");
inline String peerSendFormatKey("sendformat");
inline String peerOrderPriorityKey("orderpriority");
inline String peerReceiveInsertKey("receiveInsert");
inline String peerSharedReverbTapModeKey("sharedReverbTapMode");
inline String peerLastUsedTimeKey("lastUsedTimeMs");


#define METER_RMS_SEC 0.03
#define MAX_PANNERS 64

#define ECHO_SINKSOURCE_ID 12321
#define DEFAULT_UDP_PORT 11000

#define UDP_OVERHEAD_BYTES 0 // 28

// get sockaddr, IPv4 or IPv6:
inline void *get_in_addr(struct sockaddr *sa)
{
    if (sa->sa_family == AF_INET)
        return &(((struct sockaddr_in*)sa)->sin_addr);
    return &(((struct sockaddr_in6*)sa)->sin6_addr);
}

inline int get_in_port(struct sockaddr *sa)
{
    if (sa->sa_family == AF_INET)
        return (((struct sockaddr_in*)sa)->sin_port);

    return (((struct sockaddr_in6*)sa)->sin6_port);
}

inline addrinfo* getAddressInfo (bool isDatagram, const String& hostName, int portNumber)
{
    struct addrinfo hints;
    zerostruct (hints);

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = isDatagram ? SOCK_DGRAM : SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;

    struct addrinfo* info = nullptr;

    if (getaddrinfo (hostName.toRawUTF8(), String (portNumber).toRawUTF8(), &hints, &info) == 0)
        return info;

    return nullptr;
}

struct SonobusAudioProcessor::EndpointState {
    EndpointState(String ipaddr_="", int port_=0) : ipaddr(ipaddr_), port(port_) {
        rawaddr.sa_family = AF_UNSPEC;
    }
    

    DatagramSocket *owner;
    //struct sockaddr_storage addr;
    //socklen_t addrlen;
    std::unique_ptr<DatagramSocket::RemoteAddrInfo> peer;
    String ipaddr;
    int port = 0;
    int64_t relayId = 0;
    aoo::net::iclient* relayClient = nullptr;
    
    
    struct sockaddr * getRawAddr() {
        if (rawaddr.sa_family == AF_UNSPEC) {
            struct addrinfo * info = getAddressInfo(true, ipaddr, port);
            if (info) {
                memcpy(&rawaddr, info->ai_addr, info->ai_addrlen);

                freeaddrinfo(info);
            }
        }
        return &rawaddr;
    }
    
    
    // runtime state
    int64_t sentBytes = 0;
    int64_t recvBytes = 0;
    
private:
    struct sockaddr rawaddr;
    
};




#define LATENCY_ID_OFFSET 20000
#define ECHO_ID_OFFSET    40000
inline constexpr int sharedWetSinkOffset = 1000000000;
inline constexpr int sharedWetSourceId = 2000000000;

enum {
    RemoteNetTypeUnknown = 0,
    RemoteNetTypeEthernet = 1,
    RemoteNetTypeWifi = 2,
    RemoteNetTypeMobileData = 3
};


struct SonobusAudioProcessor::RemotePeer {
    RemotePeer(EndpointState * ep = 0, int id_=0, aoo::isink::pointer oursink_ = 0, aoo::isource::pointer oursource_ = 0) : endpoint(ep), 
        ourId(id_), 
        oursink(std::move(oursink_)), oursource(std::move(oursource_))
    {
        for (int i=0; i < MAX_PANNERS; ++i) {
            recvPan[i] = recvPanLast[i] = 0.0f;
            if ((i % 2) == 0) {
                recvStereoPan[i] = -1.0f;
            } else {
                recvStereoPan[i] = 1.0f;
            }
        }
        
        oursink.reset(aoo::isink::create(ourId));
        oursource.reset(aoo::isource::create(ourId));
        
        // create latency sink/sources
        latencysink.reset(aoo::isink::create(ourId + LATENCY_ID_OFFSET));
        latencysource.reset(aoo::isource::create(ourId + LATENCY_ID_OFFSET));
        echosink.reset(aoo::isink::create(ourId + ECHO_ID_OFFSET));
        echosource.reset(aoo::isource::create(ourId + ECHO_ID_OFFSET));
        sharedWetSink.reset(aoo::isink::create(ourId + sharedWetSinkOffset));
    }

    EndpointState * endpoint = 0;
    int32_t ourId = AOO_ID_NONE;
    int32_t remoteSinkId = AOO_ID_NONE;
    int32_t remoteSourceId = AOO_ID_NONE;
    Atomic<bool> sharedReverbSinkReady { false };
    aoo::isink::pointer oursink;
    aoo::isource::pointer oursource;
    std::shared_ptr<roompeerreceive::Insert> receiveInsert = std::make_shared<roompeerreceive::Insert>();
    std::vector<roomeffectpresets::SlotSnapshot> receiveInsertSnapshot;
    mutable std::mutex receiveInsertSnapshotMutex;
    std::shared_ptr<std::atomic<bool>> receiveInsertAlive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<uint64_t>> receiveInsertGeneration = std::make_shared<std::atomic<uint64_t>>(0);

    ~RemotePeer()
    {
        if (receiveInsertAlive)
            receiveInsertAlive->store(false);
    }

    aoo::isink::pointer latencysink;
    aoo::isource::pointer latencysource;
    aoo::isink::pointer echosink;
    aoo::isource::pointer echosource;
    aoo::isink::pointer sharedWetSink;
    int sharedWetSinkBlockSize = 0;
    Atomic<bool> supportsSharedReverb { false };
    std::atomic<uint8_t> sharedReverbTapMode { static_cast<uint8_t>(roomsharedreverb::SendTapMode::inherit) };
    bool activeLatencyTest = false;
    std::unique_ptr<MTDM> latencyProcessor;
    std::unique_ptr<LatencyMeasurer> latencyMeasurer;

    float gain = 1.0f;

    float buffertimeMs = 0.0f;
    float padBufferTimeMs = 0.0f;
    AutoNetBufferMode  autosizeBufferMode = AutoNetBufferModeAutoFull;
    bool sendActive = false;
    bool recvActive = false;
    bool sendAllow = true;
    bool recvAllow = true;
    bool recvAllowCache = false; // used for recvmute all state
    bool sendAllowCache = true;
    bool soloed = false;
    bool invitedPeer = false;
    int  formatIndex = -1; // default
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
    int sendChannels = 1; // actual current send channel count
    int nominalSendChannels = 1; // 0 matches input, 1 is 1, 2 is 2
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
    void updatePlayoutDrain() {
        int32_t drain = playoutReserveDrainEnabled && autosizeBufferMode == AutoNetBufferModeAutoFull && !latencyMatched;
        oursink->set_option(aoo_opt_drain_playout_reserve, AOO_ARG(drain));
    }
    bool resetSafetyMuted = true;
    float pingTime = 0.0f; // ms
    double lastSendPingTimeMs = -1;
    double lastFormatRetryMs = -3000.0; // start eligible for an early retry once connected
    std::atomic<double> lastPingAckMs { 0.0 };
    double nextPeerRetryMs = 0.0;
    double peerRetryDelayMs = 1000.0;
    bool   gotNewStylePing = false;
    bool   haveSentFirstPeerInfo = false;
    stats::RunCumulantor1D  smoothPingTime; // ms
    stats::RunCumulantor1D  fillRatio;
    stats::RunCumulantor1D  fillRatioSlow;
    stats::RunCumulantor1D  fastDropRate;
    float totalEstLatency = 0.0f; // ms
    float totalLatency = 0.0f; // ms
    float bufferTimeAtRealLatency = 0.0f; // ms
    bool hasRealLatency = false;
    bool latencyDirty = false;
    AudioSampleBuffer workBuffer;
    std::atomic<bool> workBufferReady { false };

    void prepareWorkBuffer(int outputChannels, int blockSize)
    {
        const int channels = jmax(2, jmax(outputChannels, recvChannels));
        const int samples = jmax(2048, blockSize);
        if (workBuffer.getNumChannels() < channels || workBuffer.getNumSamples() < samples) {
            workBuffer.setSize(jmax(channels, workBuffer.getNumChannels()),
                               jmax(samples, workBuffer.getNumSamples()), false, false, true);
            workBufferReady.store(false, std::memory_order_relaxed);
        }
    }
    float recvPanLast[MAX_PANNERS];
    // metering
    foleys::LevelMeterSource sendMeterSource;
    foleys::LevelMeterSource recvMeterSource;
    std::atomic<float> recvMeterPeak { 0.0f };
    std::atomic<float> mixerMeterPeak { 0.0f };
    std::atomic<float> mixerMeterPeakR { 0.0f };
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

    std::unique_ptr<AudioFormatWriter::ThreadedWriter> fileWriter;

    ReadWriteLock    sinkLock;
};



inline int32_t endpoint_send(void *e, const char *data, int32_t size)
{
    SonobusAudioProcessor::EndpointState * endpoint = static_cast<SonobusAudioProcessor::EndpointState*>(e);
    int result = -1;
    if (endpoint->relayClient) {
        result = endpoint->relayClient->send_relay(endpoint->relayId, data, size);
    } else if (endpoint->peer) {
        result = endpoint->owner->write(*(endpoint->peer), data, size);
    } else {
        result = endpoint->owner->write(endpoint->ipaddr, endpoint->port, data, size);
    }
    
    if (result > 0) {
        // include UDP overhead
        endpoint->sentBytes += result + UDP_OVERHEAD_BYTES;
    }
    else if (result < 0) {
        DBG("Error sending bytes to endpoint " << endpoint->ipaddr);
    }
    return result;
}

inline int32_t client_send(void *e, const char *data, int32_t size, void *raddr)
{
    SonobusAudioProcessor::EndpointState * endpoint = static_cast<SonobusAudioProcessor::EndpointState*>(e);
    int result = -1;

    const struct sockaddr *addr = (struct sockaddr *)raddr;
    
    if (addr->sa_family == AF_INET){
        result = (int) ::sendto(endpoint->owner->getRawSocketHandle(), data, (size_t)size, 0, addr, sizeof(struct sockaddr_in));
    }
    
    if (result > 0) {
        endpoint->sentBytes += result + UDP_OVERHEAD_BYTES;
    }
    
    return result;
}



class SonobusAudioProcessor::SendThread : public juce::Thread
{
public:
    SendThread(SonobusAudioProcessor & processor) : Thread("SonoBusSendThread") , _processor(processor) 
    {}
    
    void run() override {
        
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
    
    SonobusAudioProcessor & _processor;
    
};

class SonobusAudioProcessor::RecvThread : public juce::Thread
{
public:
    RecvThread(SonobusAudioProcessor & processor) : Thread("SonoBusRecvThread") , _processor(processor) 
    {}
    
    void run() override {

        setPriority(Thread::Priority::highest);

        while (!threadShouldExit()) {
         
            if (_processor.mUdpSocket->waitUntilReady(true, 20) == 1) {
                _processor.doReceiveData();
            }
        }

        DBG("Recv thread finishing");        
    }
    
    SonobusAudioProcessor & _processor;
    
};

class SonobusAudioProcessor::EventThread : public juce::Thread
{
public:
    EventThread(SonobusAudioProcessor & processor) : Thread("SonoBusEventThread") , _processor(processor) 
    {}
    
    void run() override {

        while (!threadShouldExit()) {
         
            Thread::sleep(20);
            
            _processor.handleEvents();                       
        }
        
        DBG("Event thread finishing");
    }
    
    SonobusAudioProcessor & _processor;
    
};

class SonobusAudioProcessor::ServerThread : public juce::Thread
{
public:
    ServerThread(SonobusAudioProcessor & processor) : Thread("SonoBusServerThread") , _processor(processor) 
    {}
    
    void run() override {

        if (_processor.mAooServer) {
            _processor.mAooServer->run();
        }
        
        DBG("Server thread finishing");        
    }
    
    SonobusAudioProcessor & _processor;
    
};

class SonobusAudioProcessor::ClientThread : public juce::Thread
{
public:
    ClientThread(SonobusAudioProcessor & processor) : Thread("SonoBusClientThread") , _processor(processor) 
    {}
    
    void run() override {

        if (_processor.mAooClient) {
            _processor.mAooClient->run();
        }
        
        DBG("Client thread finishing");        
    }
    
    SonobusAudioProcessor & _processor;
    
};


enum {
    OutMixBusIndex = 0,
    OutSelfBusIndex,
    OutUserBaseBusIndex,
    OutUserLastBusIndex = 9
};

#if JUCE_IOS
#define ALTBUS_ACTIVE true
#else
#define ALTBUS_ACTIVE false
#endif


