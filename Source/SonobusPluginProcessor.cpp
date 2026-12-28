// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell



#include "SonobusPluginProcessor.h"
#include "SonobusPluginEditor.h"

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

String SonobusAudioProcessor::paramInGain     ("ingain");
String SonobusAudioProcessor::paramDry     ("dry");
String SonobusAudioProcessor::paramInMonitorMonoPan     ("inmonmonopan");
String SonobusAudioProcessor::paramInMonitorPan1     ("inmonpan1");
String SonobusAudioProcessor::paramInMonitorPan2     ("inmonpan2");
String SonobusAudioProcessor::paramWet     ("wet");
String SonobusAudioProcessor::paramBufferTime  ("buffertime");
String SonobusAudioProcessor::paramDefaultNetbufMs ("defnetbuf");
String SonobusAudioProcessor::paramDefaultAutoNetbuf ("defnetauto");
String SonobusAudioProcessor::paramDefaultSendQual ("defsendqual");
String SonobusAudioProcessor::paramMainSendMute ("mastsendmute");
String SonobusAudioProcessor::paramMainRecvMute ("mastrecvmute");
String SonobusAudioProcessor::paramMainInMute ("mastinmute");
String SonobusAudioProcessor::paramMainMonitorSolo ("mastmonsolo");
String SonobusAudioProcessor::paramMetEnabled ("metenabled");
String SonobusAudioProcessor::paramMetGain     ("metgain");
String SonobusAudioProcessor::paramMetTempo     ("mettempo");
String SonobusAudioProcessor::paramMetTimeSig   ("mettimesig");
String SonobusAudioProcessor::paramSendChannels    ("sendchannels");
String SonobusAudioProcessor::paramSendMetAudio    ("sendmetaudio");
String SonobusAudioProcessor::paramMetMuted        ("metmuted");
String SonobusAudioProcessor::paramMetSendToStream ("metsendtostream");
String SonobusAudioProcessor::paramSendFileAudio    ("sendfileaudio");
String SonobusAudioProcessor::paramSendSoundboardAudio    ("sendsoundboardaudio");
String SonobusAudioProcessor::paramHearLatencyTest   ("hearlatencytest");
String SonobusAudioProcessor::paramMetIsRecorded   ("metisrecorded");
String SonobusAudioProcessor::paramMainReverbEnabled  ("mainreverbenabled");
String SonobusAudioProcessor::paramMainReverbLevel  ("nmainreverblevel");
String SonobusAudioProcessor::paramMainReverbSize  ("mainreverbsize");
String SonobusAudioProcessor::paramMainReverbDamping  ("mainreverbdamp");
String SonobusAudioProcessor::paramMainReverbPreDelay  ("mainreverbpredelay");
String SonobusAudioProcessor::paramMainReverbModel  ("mainreverbmodel");
String SonobusAudioProcessor::paramDynamicResampling  ("dynamicresampling");
String SonobusAudioProcessor::paramAutoReconnectLast  ("reconnectlast");
String SonobusAudioProcessor::paramDefaultPeerLevel  ("defPeerLevel");
String SonobusAudioProcessor::paramSyncMetToHost  ("syncMetHost");
String SonobusAudioProcessor::paramSyncMetToFilePlayback  ("syncMetFile");
String SonobusAudioProcessor::paramInputReverbLevel  ("inreverblevel");
String SonobusAudioProcessor::paramInputReverbSize  ("inreverbsize");
String SonobusAudioProcessor::paramInputReverbDamping  ("inreverbdamp");
String SonobusAudioProcessor::paramInputReverbPreDelay  ("inreverbpredelay");

static String recentsCollectionKey("RecentConnections");
static String recentsItemKey("ServerConnectionInfo");

static String extraStateCollectionKey("ExtraState");
static String useSpecificUdpPortKey("UseUdpPort");
static String changeQualForAllKey("ChangeQualForAll");
static String changeRecvQualForAllKey("ChangeRecvQualForAll");
static String defRecordOptionsKey("DefaultRecordingOptions");
static String defRecordFormatKey("DefaultRecordingFormat");
static String defRecordBitsKey("DefaultRecordingBitsPerSample");
static String recordSelfPreFxKey("RecordSelfPreFx");
static String recordSelfSilenceMutedKey("RecordSelfSilenceWhenMuted");
static String recordFinishOpenKey("RecordFinishOpen");
static String defRecordDirKey("DefaultRecordDir");
static String defRecordDirURLKey("DefaultRecordDirURL");
static String lastBrowseDirKey("LastBrowseDir");
static String sliderSnapKey("SliderSnapToMouse");
static String disableShortcutsKey("DisableKeyShortcuts");
static String peerDisplayModeKey("PeerDisplayMode");
static String lastChatWidthKey("lastChatWidth");
static String lastChatShownKey("lastChatShown");
static String lastSoundboardWidthKey("lastSoundboardWidth");
static String lastSoundboardShownKey("lastSoundboardShown");
static String chatUseFixedWidthFontKey("chatFixedWidthFont");
static String chatFontSizeOffsetKey("chatFontSizeOffset");
static String linkMonitoringDelayTimesKey("linkMonDelayTimes");
static String langOverrideCodeKey("langOverrideCode");
static String uiScaleFactorKey("uiScaleFactor");
static String useUnivFontKey("useUnivFont");
static String lastWindowWidthKey("lastWindowWidth");
static String lastWindowHeightKey("lastWindowHeight");
static String autoresizeDropRateThreshKey("autoDropRateThreshNew");
static String reconnectServerLossKey("reconnServLoss");

static String compressorStateKey("CompressorState");
static String expanderStateKey("ExpanderState");
static String limiterStateKey("LimiterState");
static String eqStateKey("ParametricEqState");

static String lastUsernameKey("lastUsername");
static String roomServerAddressKey("roomServerAddress");
static String sharedReverbSendMutedKey("sharedReverbSendMuted");
static String sharedReverbBypassedKey("sharedReverbBypassed");
static String sharedReverbHearEnabledKey("sharedReverbHearEnabled");
static String sharedReverbLevelKey("sharedReverbLevel");
static String sharedReverbWetOnlyKey("sharedReverbWetOnly");
static String sharedReverbPreFaderKey("sharedReverbPreFader");
static String sharedReverbPluginKey("sharedReverbPlugin");
static String selfStreamInsertKey("selfStreamInsert");
static String masterPreInsertKey("masterInsert");
static String masterPostInsertKey("masterPostInsert");
static String masterLimiterEnabledKey("masterLimiterEnabled");
static String masterLimiterThresholdDbKey("masterLimiterThresholdDb");
static String masterLimiterCeilingDbKey("masterLimiterCeilingDb");
static String masterInsertTargetKey("masterInsertTarget");
static String masterMonitorStreamMixKey("masterMonitorStreamMix");
static String mixerInsertWellHeightKey("mixerInsertWellHeight");
static String mixerInputBayCollapsedKey("mixerInputBayCollapsed");
static String mixerInputBayWidthKey("mixerInputBayWidth");
static String mixerLiveSmoothEnabledKey("mixerLiveSmoothEnabled");
static String mixerLiveSmoothDurationMsKey("mixerLiveSmoothDurationMs");

static String blockedAddressesKey("BlockedAddresses");
static String addressKey("Address");
static String addressValueKey("value");


//static String inputEffectsStateKey("InputEffects");

static String inputChannelGroupsStateKey("InputChannelGroups");
static String extraChannelGroupsStateKey("ExtraChannelGroups");
static String channelGroupsStateKey("ChannelGroups");
static String channelGroupsMultiStateKey("MultiChannelGroups");
static String channelGroupStateKey("ChannelGroup");
static String numChanGroupsKey("numChanGroups");
static String numMultiChanGroupsKey("numMultiChanGroups");
static String modifiedChanGroupsKey("modifiedChanGroups");

static String channelLayoutsKey("ChannelLayouts");


static String peerStateCacheMapKey("PeerStateCacheMap");
static String peerStateCacheKey("PeerStateCache");
static String peerNameKey("name");
static String peerLevelKey("level");
static String peerMonoPanKey("pan");
static String peerPan1Key("span1");
static String peerPan2Key("span2");
static String peerNetbufKey("netbuf");
static String peerNetbufAutoKey("netbufauto");
static String peerSendFormatKey("sendformat");
static String peerOrderPriorityKey("orderpriority");
static String peerReceiveInsertKey("receiveInsert");
static String peerSharedReverbTapModeKey("sharedReverbTapMode");
static String peerLastUsedTimeKey("lastUsedTimeMs");


#define METER_RMS_SEC 0.03
#define MAX_PANNERS 64

#define ECHO_SINKSOURCE_ID 12321
#define DEFAULT_UDP_PORT 11000

#define UDP_OVERHEAD_BYTES 0 // 28

// get sockaddr, IPv4 or IPv6:
static void *get_in_addr(struct sockaddr *sa)
{
    if (sa->sa_family == AF_INET)
        return &(((struct sockaddr_in*)sa)->sin_addr);
    return &(((struct sockaddr_in6*)sa)->sin6_addr);
}

static int get_in_port(struct sockaddr *sa)
{
    if (sa->sa_family == AF_INET)
        return (((struct sockaddr_in*)sa)->sin_port);

    return (((struct sockaddr_in6*)sa)->sin6_port);
}

static addrinfo* getAddressInfo (bool isDatagram, const String& hostName, int portNumber)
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
static constexpr int sharedWetSinkOffset = 1000000000;
static constexpr int sharedWetSourceId = 2000000000;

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



static int32_t endpoint_send(void *e, const char *data, int32_t size)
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

static int32_t client_send(void *e, const char *data, int32_t size, void *raddr)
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


SonobusAudioProcessor::BusesProperties SonobusAudioProcessor::getDefaultLayout()
{
    auto props = SonobusAudioProcessor::BusesProperties();
    auto plugtype = PluginHostType::getPluginLoadedAs();

    // common to all
    props = props.withInput  ("Main In",  AudioChannelSet::stereo(), true)
    .withOutput ("Mix Out", AudioChannelSet::stereo(), true);


    // extra inputs
    if (plugtype == AudioProcessor::wrapperType_AAX) {
        // only one sidechain mono allowed, doesn't even work anyway
        props = props.withInput ("Aux 1 In", AudioChannelSet::mono(), ALTBUS_ACTIVE);
    }
    else if (plugtype == AudioProcessor::wrapperType_VST) {
        // no multi-bus outputs for now for VST2, so it works in OBS
    }
    else {
        // throw in some input sidechains
        props = props.withInput  ("Aux 1 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 2 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 3 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 4 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 5 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 6 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 7 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withInput  ("Aux 8 In",  AudioChannelSet::stereo(), ALTBUS_ACTIVE);
    }

    // outputs
    if (plugtype == AudioProcessor::wrapperType_VST) {
        // no multi-bus outputs for now for VST2, so it works in OBS
    }
    else {
        props = props.withOutput ("Aux 1 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 2 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 3 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 4 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 5 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 6 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 7 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE)
        .withOutput ("Aux 8 Out", AudioChannelSet::stereo(), ALTBUS_ACTIVE);
    }


    return props;
}


//==============================================================================
SonobusAudioProcessor::SonobusAudioProcessor()
: AudioProcessor ( getDefaultLayout() ),
mReconnectTimer(*this),
soundboardChannelProcessor(std::make_unique<SoundboardChannelProcessor>()),
mGlobalState("SonobusGlobalState"),
mState (*this, &mUndoManager, "SonoBusAoO",
{
           std::make_unique<AudioParameterFloat>(ParameterID(paramInGain, 1),     TRANS ("In Gain"),    NormalisableRange<float>(0.0, 4.0, 0.0, 0.33), mInGain.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); }, 
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramInMonitorMonoPan, 1),     TRANS ("In Pan"),    NormalisableRange<float>(-1.0, 1.0, 0.0), mInMonMonoPan.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { if (fabs(v) < 0.01) return TRANS("C"); return String((int)rint(abs(v*100.0f))) + ((v > 0 ? "% R" : "% L")) ; },
                                          [](const String& s) -> float { return s.getFloatValue()*1e-2f; }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramInMonitorPan1, 1),     TRANS ("In Pan 1"),    NormalisableRange<float>(-1.0, 1.0, 0.0), mInMonPan1.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { if (fabs(v) < 0.01) return TRANS("C"); return String((int)rint(abs(v*100.0f))) + ((v > 0 ? "% R" : "% L")) ; },
                                          [](const String& s) -> float { return s.getFloatValue()*1e-2f; }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramInMonitorPan2, 1),     TRANS ("In Pan 2"),    NormalisableRange<float>(-1.0, 1.0, 0.0), mInMonPan2.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { if (fabs(v) < 0.01) return TRANS("C"); return String((int)rint(abs(v*100.0f))) + ((v > 0 ? "% R" : "% L")) ; },
                                          [](const String& s) -> float { return s.getFloatValue()*1e-2f; }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramDry, 1),     TRANS ("Dry Level"),    NormalisableRange<float>(0.0,    1.0, 0.0, 0.5), JUCEApplicationBase::isStandaloneApp() ? mDry.get() : 1.0f, "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); }, 
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramWet, 1),     TRANS ("Output Level"),    NormalisableRange<float>(0.0, 2.0, 0.0, 0.5), mWet.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); }, 
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramDefaultNetbufMs, 1),     TRANS ("Default Jitter Buffer Time"),    NormalisableRange<float>(0.0, mMaxBufferTime.get(), 0.001, 0.5), mBufferTime.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String(v*1000.0) + " ms"; }, 
                                          [](const String& s) -> float { return s.getFloatValue()*1e-3f; }),
    std::make_unique<AudioParameterChoice>(ParameterID(paramSendChannels, 1), TRANS ("Send Channels"), StringArray({ "Match # Inputs", "Send Mono", "Send Stereo"}), JUCEApplicationBase::isStandaloneApp() ? mSendChannels.get() : 0),

    std::make_unique<AudioParameterBool>(ParameterID(paramMetEnabled, 1), TRANS ("Metronome Enabled"), mMetEnabled.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramSendMetAudio, 1), TRANS ("Send Metronome Audio"), mSendMet.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMetMuted, 1), TRANS ("Metronome Mute"), mMetMuted.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMetSendToStream, 1), TRANS ("Send Metronome to Stream"), mMetSendToStream.get()),
    std::make_unique<AudioParameterFloat>(ParameterID(paramMetGain, 1),     TRANS ("Metronome Gain"),    NormalisableRange<float>(0.0, 1.0, 0.0, 0.5), mMetGain.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); },
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),

    std::make_unique<AudioParameterFloat>(ParameterID(paramMetTempo, 1),     TRANS ("Metronome Tempo"),    NormalisableRange<float>(10.0, 400.0, 1, 0.5), mMetTempo.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String(v) + " bpm"; },
                                          [](const String& s) -> float { return s.getFloatValue(); }),

    std::make_unique<AudioParameterChoice>(ParameterID(paramMetTimeSig, 1), TRANS ("Metronome Time Signature"),
                                           SonoAudio::Metronome::getTimeSignatureChoices(), mMetTimeSig.get()),

    std::make_unique<AudioParameterBool>(ParameterID(paramSendFileAudio, 1), TRANS ("Send Playback Audio"), mSendPlaybackAudio.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramSendSoundboardAudio, 1), TRANS ("Send Soundboard Audio"), mSendSoundboardAudio.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramHearLatencyTest, 1), TRANS ("Hear Latency Test"), mHearLatencyTest.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMetIsRecorded, 1), TRANS ("Record Metronome to File"), mMetIsRecorded.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMainReverbEnabled, 1), TRANS ("Main Reverb Enabled"), mMainReverbEnabled.get()),
    std::make_unique<AudioParameterFloat>(ParameterID(paramMainReverbLevel, 1),     TRANS ("Main Reverb Level"),    NormalisableRange<float>(0.0,    1.0, 0.0, 0.4), mMainReverbLevel.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); }, 
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramMainReverbSize, 1),     TRANS ("Main Reverb Size"),    NormalisableRange<float>(0.0, 1.0, 0.0), mMainReverbSize.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String((int)(v*100)) + " %"; },
                                          [](const String& s) -> float { return s.getFloatValue()*0.01f; }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramMainReverbDamping, 1),     TRANS ("Main Reverb Damping"),    NormalisableRange<float>(0.0, 1.0, 0.0), mMainReverbDamping.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String((int)(v*100)) + " %"; },
                                          [](const String& s) -> float { return s.getFloatValue()*0.01f; }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramMainReverbPreDelay, 1),     TRANS ("Pre-Delay Time"),    NormalisableRange<float>(0.0, 100.0, 1.0, 1.0), mMainReverbPreDelay.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String(v, 0) + " ms"; }, 
                                          [](const String& s) -> float { return s.getFloatValue(); }),

    std::make_unique<AudioParameterChoice>(ParameterID(paramMainReverbModel, 1), TRANS ("Main Reverb Model"), StringArray({ "Freeverb", "MVerb", "Zita"}), mMainReverbModel.get()),

    std::make_unique<AudioParameterBool>(ParameterID(paramMainSendMute, 1), TRANS ("Main Send Mute"), mMainSendMute.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMainRecvMute,1 ), TRANS ("Main Receive Mute"), mMainRecvMute.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMainInMute, 1), TRANS ("Main In Mute"), mMainInMute.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramMainMonitorSolo, 1), TRANS ("Main Monitor Solo"), mMainMonitorSolo.get()),

    std::make_unique<AudioParameterChoice>(ParameterID(paramDefaultAutoNetbuf, 1), TRANS ("Def Auto Net Buffer Mode"), StringArray({ "Off", "Auto-Increase", "Auto-Full", "Initial-Auto"}), defaultAutoNetbufMode),

    std::make_unique<AudioParameterInt>(ParameterID(paramDefaultSendQual, 1), TRANS ("Def Send Format"), 0, 14, mDefaultAudioFormatIndex),
    std::make_unique<AudioParameterBool>(ParameterID(paramDynamicResampling, 1), TRANS ("Dynamic Resampling"), mDynamicResampling.get()),
    std::make_unique<AudioParameterBool>(ParameterID(paramAutoReconnectLast, 1), TRANS ("Reconnect Last"), mAutoReconnectLast.get()),
    std::make_unique<AudioParameterFloat>(ParameterID(paramDefaultPeerLevel, 1),     TRANS ("Default User Level"),    NormalisableRange<float>(0.0,    1.0, 0.0, 0.5), mDefUserLevel.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); },
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),
    std::make_unique<AudioParameterBool>(ParameterID(paramSyncMetToHost, 1), TRANS ("Sync to Host"), JUCEApplicationBase::isStandaloneApp() ? false : true),
    std::make_unique<AudioParameterFloat>(ParameterID(paramInputReverbLevel, 1),     TRANS ("Input Reverb Level"),    NormalisableRange<float>(0.0,    1.0, 0.0, 0.4), mInputReverbLevel.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return Decibels::toString(Decibels::gainToDecibels(v), 1); },
                                          [](const String& s) -> float { return Decibels::decibelsToGain(s.getFloatValue()); }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramInputReverbSize, 1),     TRANS ("Input Reverb Size"),    NormalisableRange<float>(0.0, 1.0, 0.0), mInputReverbSize.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String((int)(v*100)) + " %"; },
                                          [](const String& s) -> float { return s.getFloatValue()*0.01f; }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramInputReverbDamping, 1),     TRANS ("Input Reverb Damping"),    NormalisableRange<float>(0.0, 1.0, 0.0), mInputReverbDamping.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String((int)(v*100)) + " %"; },
                                          [](const String& s) -> float { return s.getFloatValue()*0.01f; }),
    std::make_unique<AudioParameterFloat>(ParameterID(paramInputReverbPreDelay, 1),     TRANS ("Input Reverb Pre-Delay Time"),    NormalisableRange<float>(0.0, 100.0, 1.0, 1.0), mInputReverbPreDelay.get(), "", AudioProcessorParameter::genericParameter,
                                          [](float v, int maxlen) -> String { return String(v, 0) + " ms"; },
                                          [](const String& s) -> float { return s.getFloatValue(); }),
    std::make_unique<AudioParameterBool>(ParameterID(paramSyncMetToFilePlayback, 1), TRANS ("Sync Met to File Playback"), false),

})
{
    mState.addParameterListener (paramInGain, this);
    mState.addParameterListener (paramDry, this);
    mState.addParameterListener (paramWet, this);
    mState.addParameterListener (paramInMonitorMonoPan, this);
    mState.addParameterListener (paramInMonitorPan1, this);
    mState.addParameterListener (paramInMonitorPan2, this);
    mState.addParameterListener (paramDefaultAutoNetbuf, this);
    mState.addParameterListener (paramDefaultNetbufMs, this);
    mState.addParameterListener (paramDefaultSendQual, this);
    mState.addParameterListener (paramMainSendMute, this);
    mState.addParameterListener (paramMainRecvMute, this);
    mState.addParameterListener (paramMetEnabled, this);
    mState.addParameterListener (paramMetGain, this);
    mState.addParameterListener (paramMetTempo, this);
    mState.addParameterListener (paramMetTimeSig, this);
    mState.addParameterListener (paramSendMetAudio, this);
    mState.addParameterListener (paramMetMuted, this);
    mState.addParameterListener (paramMetSendToStream, this);
    mState.addParameterListener (paramSendFileAudio, this);
    mState.addParameterListener (paramSendSoundboardAudio, this);
    mState.addParameterListener (paramHearLatencyTest, this);
    mState.addParameterListener (paramMetIsRecorded, this);
    mState.addParameterListener (paramMainReverbEnabled, this);
    mState.addParameterListener (paramMainReverbSize, this);
    mState.addParameterListener (paramMainReverbLevel, this);
    mState.addParameterListener (paramMainReverbDamping, this);
    mState.addParameterListener (paramMainReverbPreDelay, this);
    mState.addParameterListener (paramMainReverbModel, this);
    mState.addParameterListener (paramSendChannels, this);
    mState.addParameterListener (paramDynamicResampling, this);
    mState.addParameterListener (paramAutoReconnectLast, this);
    mState.addParameterListener (paramMainInMute, this);
    mState.addParameterListener (paramMainMonitorSolo, this);
    mState.addParameterListener (paramDefaultPeerLevel, this);
    mState.addParameterListener (paramSyncMetToHost, this);
    mState.addParameterListener (paramSyncMetToFilePlayback, this);
    mState.addParameterListener (paramInputReverbSize, this);
    mState.addParameterListener (paramInputReverbLevel, this);
    mState.addParameterListener (paramInputReverbDamping, this);
    mState.addParameterListener (paramInputReverbPreDelay, this);

    for (int i=0; i < MAX_PEERS; ++i) {
        for (int j=0; j < MAX_PEERS; ++j) {
            mRemoteSendMatrix[i][j] = false;
        }
    }

   
    
    // SonoRoom: the self stream-output insert chain is always stereo
    // (our send mix is folded into 2 channels for the stream device).
    selfStreamInsert->setReceiveChannels(2);
    masterInsert->setReceiveChannels(2);
    masterPostInsert->setReceiveChannels(2);

    // use this to match our main app support dir
    PropertiesFile::Options options;
    options.applicationName     = "SonoBus";
    options.filenameSuffix      = ".xml";
    options.osxLibrarySubFolder = "Application Support/SonoBus";
   #if JUCE_LINUX
    options.folderName          = "~/.config/sonobus";
   #else
    options.folderName          = "";
   #endif

    mSupportDir = options.getDefaultFile().getParentDirectory();

   
    
#if (JUCE_IOS)
    mDefaultRecordDir = URL(File::getSpecialLocation (File::userDocumentsDirectory));
    if (mDefaultRecordDir.isLocalFile()) {
        mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
    }
    DBG("Default record dir: " << mDefaultRecordDir.toString(false));
#elif (JUCE_ANDROID)
    //auto parentDir = File::getSpecialLocation (File::userApplicationDataDirectory);
    //parentDir = parentDir.getChildFile("Recordings");
    //mDefaultRecordDir = URL(parentDir);
    //mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
    // LEAVE EMPTY by default
#else
    auto parentDir = File::getSpecialLocation (File::userMusicDirectory);
    parentDir = parentDir.getChildFile("SonoBus");
    mDefaultRecordDir = URL(parentDir);
    mLastBrowseDir = mDefaultRecordDir.getLocalFile().getFullPathName();
#endif


    initFormats();
    
    mDefaultAutoNetbufModeParam = mState.getParameter(paramDefaultAutoNetbuf);
    mDefaultAudioFormatParam = mState.getParameter(paramDefaultSendQual);

    const bool isplugin = !JUCEApplicationBase::isStandaloneApp();
    if (isplugin) {
        // default dry to 1.0 if plugin
        mDry = 1.0;
        mSendChannels = 0; // match inputs default for plugin
        mSyncMetToHost = true;
    } else {
        mDry = 0.0;
        mSyncMetToHost = false;
    }

    mState.getParameter(paramDry)->setValue(mDry.get());
    mState.getParameter(paramSendChannels)->setValue(mState.getParameter(paramSendChannels)->convertTo0to1(mSendChannels.get()));

    mTempoParameter = mState.getParameter(paramMetTempo);
    
    mMetronome = std::make_unique<SonoAudio::Metronome>();
    
    mMetronome->loadBarSoundFromBinaryData(BinaryData::bar_click_wav, BinaryData::bar_click_wavSize);
    mMetronome->loadBeatSoundFromBinaryData(BinaryData::beat_click_wav, BinaryData::beat_click_wavSize);
    mMetronome->setTempo(100.0);
    {
        const auto& metTs = SonoAudio::Metronome::getTimeSignaturePreset(mMetTimeSig.get());
        mMetronome->setTimeSignature(metTs.beatsPerBar, metTs.beatUnit);
    }
    
    mMainReverb = std::make_unique<Reverb>();
    mMainReverbParams.dryLevel = 0.0f;
    mMainReverbParams.wetLevel = mMainReverbLevel.get() * 0.5f;
    mMainReverbParams.damping = mMainReverbDamping.get();
    mMainReverbParams.roomSize = jmap(mMainReverbSize.get(), 0.55f, 1.0f);
    mMainReverb->setParameters(mMainReverbParams);


    for (int i=0; i < MAX_CHANGROUPS; ++i) {

        // default to all independent
        mInputChannelGroups[i].params.chanStartIndex = i;
        mInputChannelGroups[i].params.numChannels = 1;

        mInputChannelGroups[i].params.setToDefaults(isplugin);
    }

    mMetChannelGroup.params.name = TRANS("Metronome");
    mMetChannelGroup.params.numChannels = 1;
    mMetChannelGroup.params.isMetronome = true;

    mRecMetChannelGroup.params.name = TRANS("Metronome");
    mRecMetChannelGroup.params.numChannels = 1;
    mRecMetChannelGroup.params.isMetronome = true;

    mFilePlaybackChannelGroup.params.name = TRANS("File Playback");
    mFilePlaybackChannelGroup.params.numChannels = 2;

    mRecFilePlaybackChannelGroup.params.name = TRANS("File Playback");
    mRecFilePlaybackChannelGroup.params.numChannels = 2;


    mTransportSource.addChangeListener(this);
    
    // audio setup
    mFormatManager.registerBasicFormats();    
    
    initializeAoo();

    mFreshInit = false; // need to ensure this before loaddefaultpluginstate

    if (isplugin) {
        loadDefaultPluginSettings();
    }
    
    loadGlobalState();
    
    moveOldMisplacedFiles();

    mFreshInit = true;
    startTimerHz(30);
}



SonobusAudioProcessor::~SonobusAudioProcessor()
{
    sharedReverbAlive->store(false);
    pluginRestoreAlive->store(false);
    closeSharedReverbPluginEditor();
    stopTimer();
    mTransportSource.setSource(nullptr);
    mTransportSource.removeChangeListener(this);

    cleanupAoo();
}

void SonobusAudioProcessor::moveOldMisplacedFiles()
{
    // old dummy mistake location
    PropertiesFile::Options dummyoptions;
    dummyoptions.applicationName     = "dummy";
    dummyoptions.filenameSuffix      = ".xml";
    dummyoptions.osxLibrarySubFolder = "Application Support/SonoBus";
   #if JUCE_LINUX
    dummyoptions.folderName          = "~/.config/sonobus";
   #else
    dummyoptions.folderName          = "";
   #endif
    auto dummyloc = dummyoptions.getDefaultFile().getParentDirectory();
    
    if (dummyloc.getFullPathName().contains("dummy") && dummyloc.exists()) {
        // move any files from here into our real one... (and outside the iterator loop in case it gets mad)
        std::vector<File> tomove;
        for (auto entry : RangedDirectoryIterator(dummyloc, false)) {
            tomove.push_back(entry.getFile());
        }
        for (auto & file : tomove) {
            auto targfile = mSupportDir.getNonexistentChildFile(file.getFileNameWithoutExtension(), file.getFileExtension());
            if (file.moveFileTo(targfile)) {
                DBG("Moving old misplaced file: " << file.getFullPathName() << " to: " << targfile.getFullPathName());
            }
        }
    }
    
}


void SonobusAudioProcessor::setUseSpecificUdpPort(int port)
{
    mUseSpecificUdpPort = port;
    
    if (port != 0) {
        if (port != mUdpLocalPort) {
            cleanupAoo();
            initializeAoo(port);
        }
    }
}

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

void SonobusAudioProcessor::AudioCodecFormatInfo::computeName()
{
    if (codec == SonobusAudioProcessor::CodecOpus) {
        name = String::formatted("Opus %d kbps/ch", bitrate/1000);
    }
    else {
        if (bitdepth == 2) {
            name = "PCM 16 bit";
        }
        else if (bitdepth == 3) {
            name = "PCM 24 bit";
        }
        else if (bitdepth == 4) {
            name = "PCM 32 bit float";
        }
        else if (bitdepth == 8) {
            name = "PCM 64 bit float";
        }
    }
}

void SonobusAudioProcessor::initFormats()
{
    mAudioFormats.clear();
    
    // low bandwidth to high
    //mAudioFormats.add(AudioCodecFormatInfo(8000, 10, OPUS_SIGNAL_MUSIC, 960));
    mAudioFormats.add(AudioCodecFormatInfo(16000, 10, OPUS_SIGNAL_MUSIC, 960));
    mAudioFormats.add(AudioCodecFormatInfo(24000, 10, OPUS_SIGNAL_MUSIC, 480));
    mAudioFormats.add(AudioCodecFormatInfo(48000, 10, OPUS_SIGNAL_MUSIC, 240));
    mAudioFormats.add(AudioCodecFormatInfo(64000, 10, OPUS_SIGNAL_MUSIC, 240));
    mAudioFormats.add(AudioCodecFormatInfo(96000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(128000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(160000, 10, OPUS_SIGNAL_MUSIC, 120));
    mAudioFormats.add(AudioCodecFormatInfo(256000, 10, OPUS_SIGNAL_MUSIC, 120));
    
    mAudioFormats.add(AudioCodecFormatInfo(2));
    mAudioFormats.add(AudioCodecFormatInfo(3));
    mAudioFormats.add(AudioCodecFormatInfo(4));
    //mAudioFormats.add(AudioCodecFormatInfo(CodecPCM, 8)); // insanity!
}

int SonobusAudioProcessor::findFormatIndex(SonobusAudioProcessor::AudioCodecFormatCodec codec, int bitrate, int bitdepth) const
{
    for (int i=0; i < mAudioFormats.size(); ++i) {
        const auto & format = mAudioFormats.getReference(i);
        if (format.codec == codec) {
            if (format.codec == CodecOpus) {
                if (format.bitrate == bitrate) {
                    return i;
                }
            }
            else if (bitdepth == format.bitdepth){
                return i;
            }
        }
    }
    
    return -1;
}


String SonobusAudioProcessor::getAudioCodeFormatName(int formatIndex) const
{
    if (formatIndex >= mAudioFormats.size() || formatIndex < 0) return "";
    
    const AudioCodecFormatInfo & info = mAudioFormats.getReference(formatIndex);
    return info.name;    
}

bool SonobusAudioProcessor::getAudioCodeFormatInfo(int formatIndex, AudioCodecFormatInfo & retinfo) const
{
    if (formatIndex >= mAudioFormats.size() || formatIndex < 0) return false;
    retinfo = mAudioFormats.getReference(formatIndex);
    return true;    
}


void SonobusAudioProcessor::setDefaultAudioCodecFormat(int formatIndex)
{
    if (formatIndex < mAudioFormats.size() && formatIndex >= 0) {
        mDefaultAudioFormatIndex = formatIndex;
        mDefaultAudioFormatParam->setValueNotifyingHost(mDefaultAudioFormatParam->convertTo0to1(mDefaultAudioFormatIndex));
    }
    
}

int SonobusAudioProcessor::getSafeCodecFormat(int formatIndex) const
{
    if (!isPositiveAndBelow(formatIndex, mAudioFormats.size())
        || (automaticSafeCodec.get() && mAudioFormats.getReference(formatIndex).hasBassDropoutRisk()))
        return findFormatIndex(CodecOpus, 96000, 0);
    return formatIndex;
}

void SonobusAudioProcessor::applyDefaultSendFormatToPeers()
{
    const ScopedWriteLock lock(mCoreLock);
    for (auto* peer : mRemotePeers) {
        if (peer->lowLatencyFormatSaved)
            peer->savedLowLatencyFormatIndex = mDefaultAudioFormatIndex;
        if (peer->formatIndex == mDefaultAudioFormatIndex)
            continue;
        peer->formatIndex = mDefaultAudioFormatIndex;
        applyPeerSourceFormat(peer);
    }
}

void SonobusAudioProcessor::setAutomaticSafeCodec(bool enabled)
{
    const ScopedReadLock lock(mCoreLock);
    if (automaticSafeCodec.exchange(enabled) == enabled)
        return;
    for (auto* peer : mRemotePeers) {
        peer->oursource->set_respect_codec_change_requests(!enabled);
        peer->latencysource->set_respect_codec_change_requests(!enabled);
        peer->echosource->set_respect_codec_change_requests(!enabled);
        const int preferred = peer->formatIndex < 0 ? mDefaultAudioFormatIndex : peer->formatIndex;
        if (isPositiveAndBelow(preferred, mAudioFormats.size())
            && mAudioFormats.getReference(preferred).hasBassDropoutRisk())
            applyPeerSourceFormat(peer);
    }
}


void SonobusAudioProcessor::setDefaultAutoresizeBufferMode(AutoNetBufferMode flag)
{
    defaultAutoNetbufMode = flag;
    mDefaultAutoNetbufModeParam->setValueNotifyingHost(mDefaultAutoNetbufModeParam->convertTo0to1(defaultAutoNetbufMode));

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


void SonobusAudioProcessor::setMetronomeMonitorDelayParams(SonoAudio::DelayParams & params)
{
    mMetChannelGroup.params.monitorDelayParams = params;
    // commit them now
    mMetChannelGroup.commitMonitorDelayParams();

    mRecMetChannelGroup.params.monitorDelayParams = params;
    mRecMetChannelGroup.commitMonitorDelayParams();
}

bool SonobusAudioProcessor::getMetronomeMonitorDelayParams(SonoAudio::DelayParams & retparams)
{
    retparams = mMetChannelGroup.params.monitorDelayParams;
    return true;
}

void SonobusAudioProcessor::setMetronomeChannelDestStartAndCount(int start, int count)
{
    mMetChannelGroup.params.monDestStartIndex = start;
    mMetChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mMetChannelGroup.commitMonitorDelayParams(); // need to do this too

    mRecMetChannelGroup.params.monDestStartIndex = start;
    mRecMetChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mRecMetChannelGroup.commitMonitorDelayParams(); // need to do this too
}

bool SonobusAudioProcessor::getMetronomeChannelDestStartAndCount(int & retstart, int & retcount)
{
    retstart = mMetChannelGroup.params.monDestStartIndex;
    retcount = mMetChannelGroup.params.monDestChannels;
    return true;
}


void SonobusAudioProcessor::setMetronomePan(float pan)
{
    mMetChannelGroup.params.pan[0] = pan;
    mRecMetChannelGroup.params.pan[0] = pan;
}

float SonobusAudioProcessor::getMetronomePan() const
{
    return mMetChannelGroup.params.pan[0];
}

void SonobusAudioProcessor::setMetronomeGain(float gain)
{
    mState.getParameter(paramMetGain)->setValueNotifyingHost(mState.getParameter(paramMetGain)->convertTo0to1(gain));
}

float SonobusAudioProcessor::getMetronomeGain() const
{
    return mMetGain.get();
}

void SonobusAudioProcessor::setMetronomeMonitor(float mgain)
{
    mMetChannelGroup.params.monitor = mgain;
}

float SonobusAudioProcessor::getMetronomeMonitor() const
{
    return mMetChannelGroup.params.monitor;
}



void SonobusAudioProcessor::setFilePlaybackMonitorDelayParams(SonoAudio::DelayParams & params)
{
    mFilePlaybackChannelGroup.params.monitorDelayParams = params;
    // commit them now
    mFilePlaybackChannelGroup.commitMonitorDelayParams();

    mRecFilePlaybackChannelGroup.params.monitorDelayParams = params;
    mRecFilePlaybackChannelGroup.commitMonitorDelayParams();

}

bool SonobusAudioProcessor::getFilePlaybackMonitorDelayParams(SonoAudio::DelayParams & retparams)
{
    retparams = mFilePlaybackChannelGroup.params.monitorDelayParams;
    return true;
}

void SonobusAudioProcessor::setFilePlaybackDestStartAndCount(int start, int count)
{
    mFilePlaybackChannelGroup.params.monDestStartIndex = start;
    mFilePlaybackChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mFilePlaybackChannelGroup.commitMonitorDelayParams(); // need to do this too

    mRecFilePlaybackChannelGroup.params.monDestStartIndex = start;
    mRecFilePlaybackChannelGroup.params.monDestChannels = std::max(1, std::min(count, MAX_CHANNELS));
    mRecFilePlaybackChannelGroup.commitMonitorDelayParams(); // need to do this too
}

bool SonobusAudioProcessor::getFilePlaybackDestStartAndCount(int & retstart, int & retcount)
{
    retstart = mFilePlaybackChannelGroup.params.monDestStartIndex;
    retcount = mFilePlaybackChannelGroup.params.monDestChannels;
    return true;
}

void SonobusAudioProcessor::setFilePlaybackGain(float gain)
{
    mFilePlaybackChannelGroup.params.gain = gain;
    mRecFilePlaybackChannelGroup.params.gain = gain;
    //mTransportSource.setGain(gain);
}

float SonobusAudioProcessor::getFilePlaybackGain() const
{
    return mFilePlaybackChannelGroup.params.gain;
    //return mTransportSource.getGain();
}

void SonobusAudioProcessor::setFilePlaybackMonitor(float mgain)
{
    mFilePlaybackChannelGroup.params.monitor = mgain;
    mRecFilePlaybackChannelGroup.params.monitor = mgain;
}

float SonobusAudioProcessor::getFilePlaybackMonitor() const
{
    return mFilePlaybackChannelGroup.params.monitor;
}


void SonobusAudioProcessor::setInputCompressorParams(int changroup, CompressorParams & params)
{
    // sanity check and compute automakeupgain if necessary    
    params.ratio = jlimit(1.0f, 120.0f, params.ratio);
    if (params.automakeupGain) {
        // makeupgain = (-thresh -  abs(thresh/ratio))/2
        params.makeupGainDb = (-params.thresholdDb - abs(params.thresholdDb/params.ratio)) * 0.5f;
    }

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.compressorParams = params;
        mInputChannelGroups[changroup].compressorParamsChanged = true;
    }
}

bool SonobusAudioProcessor::getInputCompressorParams(int changroup, CompressorParams & retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.compressorParams;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setInputLimiterParams(int changroup, CompressorParams & params)
{
    // sanity check and compute automakeupgain if necessary    
    params.ratio = jlimit(1.0f, 120.0f, params.ratio);

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.limiterParams = params;
        mInputChannelGroups[changroup].limiterParamsChanged = true;
    }
}

bool SonobusAudioProcessor::getInputLimiterParams(int changroup, CompressorParams & retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.limiterParams;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setInputMonitorDelayParams(int changroup, SonoAudio::DelayParams & params)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.monitorDelayParams = params;
        // commit them now
        mInputChannelGroups[changroup].commitMonitorDelayParams();
    }
}

bool SonobusAudioProcessor::getInputMonitorDelayParams(int changroup, SonoAudio::DelayParams & retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.monitorDelayParams;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setInputExpanderParams(int changroup, CompressorParams & params)
{
    // sanity check and compute automakeupgain if necessary    
    params.ratio = jlimit(1.0f, 120.0f, params.ratio);

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.expanderParams = params;
        mInputChannelGroups[changroup].expanderParamsChanged = true;
    }
}

bool SonobusAudioProcessor::getInputExpanderParams(int changroup, CompressorParams & retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.expanderParams;
        return true;
    }
    return false;
}

void SonobusAudioProcessor::setInputEqParams(int changroup, ParametricEqParams & params)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].params.eqParams = params;
        mInputChannelGroups[changroup].eqParamsChanged = true;
    }
}

bool SonobusAudioProcessor::getInputEqParams(int changroup, ParametricEqParams & retparams)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        retparams = mInputChannelGroups[changroup].params.eqParams;
        return true;
    }
    return false;
}


void SonobusAudioProcessor::setInputGroupCount(int count)
{
    int newcnt = std::max(0, std::min(count, MAX_CHANGROUPS-1));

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

bool SonobusAudioProcessor::getInputGroupChannelStartAndCount(int changroup, int & retstart, int & retcount)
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

bool SonobusAudioProcessor::getInputGroupChannelDestStartAndCount(int changroup, int & retstart, int & retcount)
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

        for (auto i = MAX_CHANGROUPS-1; i > atgroup; --i) {
            mInputChannelGroups[i].copyParametersFrom(mInputChannelGroups[i-1]);
            //mInputChannelGroups[i].chanStartIndex += chcount;
            //mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
        }
        mInputChannelGroups[atgroup].params.chanStartIndex = chstart;
        mInputChannelGroups[atgroup].params.numChannels = std::max(1, std::min(chcount, MAX_CHANNELS));
        mInputChannelGroups[atgroup].params.monDestStartIndex = jmax(0, jmin(2 * (chstart / 2), getTotalNumOutputChannels()-1));
        mInputChannelGroups[atgroup].params.monDestChannels = std::max(1, std::min(2, getTotalNumOutputChannels() - mInputChannelGroups[atgroup].params.monDestStartIndex));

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
            mInputChannelGroups[i-1].copyParametersFrom(mInputChannelGroups[i]);
            //mInputChannelGroups[i].chanStartIndex += chcount;
            //mInputChannelGroups[i-1].numChannels = std::max(1, std::min(count, MAX_CHANNELS));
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
    insertInputChannelGroup(togroup, mInputChannelGroups[atgroup].params.chanStartIndex, mInputChannelGroups[atgroup].params.numChannels);
    int origgroup = atgroup < togroup ? atgroup : atgroup+1;
    // copy from origgroup to new atgroup
    mInputChannelGroups[togroup].copyParametersFrom(mInputChannelGroups[origgroup]);

    // remove origgroup
    removeInputChannelGroup(origgroup);

    return true;
}



void SonobusAudioProcessor::setInputGroupName(int changroup, const String & name)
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
        mInputChannelGroups[changroup].params.gain = gain;
    }
}

float SonobusAudioProcessor::getInputGroupGain(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        return mInputChannelGroups[changroup].params.gain;
    }
    return 0.0f;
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



void SonobusAudioProcessor::setInputReverbSend(int changroup, float rgain, bool input)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        if (input) {
            mInputChannelGroups[changroup].params.inReverbSend = rgain;
        } else {
            mInputChannelGroups[changroup].params.monReverbSend = rgain;
        }
    }
}

float SonobusAudioProcessor::getInputReverbSend(int changroup, bool input)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        if (input) {
            return mInputChannelGroups[changroup].params.inReverbSend;
        } else {
            return mInputChannelGroups[changroup].params.monReverbSend;
        }
    }
    return 0.0f;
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



void SonobusAudioProcessor::commitCompressorParams(RemotePeer * peer, int changroup)
{   
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        peer->chanGroups[changroup].commitCompressorParams();
    }
}

void SonobusAudioProcessor::commitInputCompressorParams(int changroup)
{   
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].commitCompressorParams();
    }
}

void SonobusAudioProcessor::commitInputExpanderParams(int changroup)
{
   
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        //mInputCompressorControl.setParamValue("/compressor/Bypass", mInputCompressorParams.enabled ? 0.0f : 1.0f);
        mInputChannelGroups[changroup].commitExpanderParams();
    }

}

void SonobusAudioProcessor::commitInputLimiterParams(int changroup)
{   
    //mInputLimiterControl.setParamValue("/limiter/Bypass", mInputLimiterParams.enabled ? 0.0f : 1.0f);
    //mInputLimiterControl.setParamValue("/limiter/threshold", mInputLimiterParams.thresholdDb);
    //mInputLimiterControl.setParamValue("/limiter/ratio", mInputLimiterParams.ratio);
    //mInputLimiterControl.setParamValue("/limiter/attack", mInputLimiterParams.attackMs * 1e-3);
    //mInputLimiterControl.setParamValue("/limiter/release", mInputLimiterParams.releaseMs * 1e-3);

    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].commitLimiterParams();
    }

}


void SonobusAudioProcessor::commitInputEqParams(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].commitEqParams();
    }
}

void SonobusAudioProcessor::commitInputMonitoringParams(int changroup)
{
    if (changroup >= 0 && changroup < MAX_CHANGROUPS) {
        mInputChannelGroups[changroup].commitMonitorDelayParams();
    }
}



// should use shared pointer
foleys::LevelMeterSource * SonobusAudioProcessor::getRemotePeerRecvMeterSource(int index)
{
    if (index >= mRemotePeers.size()) return nullptr;
    const ScopedReadLock sl (mCoreLock);        
    auto remote = mRemotePeers.getUnchecked(index);
    return &(remote->recvMeterSource);
}

foleys::LevelMeterSource * SonobusAudioProcessor::getRemotePeerSendMeterSource(int index)
{
    if (index >= mRemotePeers.size()) return nullptr;
    const ScopedReadLock sl (mCoreLock);        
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
    notifySendThread();
    markPersistentStateDirty();
}

void SonobusAudioProcessor::setSharedReverbBypassed(bool bypassed)
{
    sharedReverbBypassed = bypassed;
    notifySendThread();
    markPersistentStateDirty();
}

bool SonobusAudioProcessor::canSendSharedReverbTo(const RemotePeer& peer) const
{
    const roomsharedreverb::SendState state {
        sharedReverbHosting.load(std::memory_order_acquire),
        mMainSendMute.get(),
        isSharedReverbSendMuted(),
        isSharedReverbBypassed()
    };
    return peer.groupName == sharedReverbRoom
        && state.sendToPeer(peer.sharedReverbSinkReady.get(), peer.sendAllowCache, peer.supportsSharedReverb.get());
}

void SonobusAudioProcessor::markPersistentStateDirty()
{
    if (suppressPersistentStateDirty.load(std::memory_order_acquire))
        return;
    persistentStateRevision.fetch_add(1, std::memory_order_relaxed);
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
    if (masterInsert)
        mixInsert(*masterInsert);
    if (masterPostInsert)
        mixInsert(*masterPostInsert);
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
    hash = mixFingerprint(hash, static_cast<uint64_t>(sharedReverbHostPlugin.getIdentifier().hashCode64()));
    hash = mixFingerprint(hash, sharedReverbAvailable.load() ? 1u : 0u);
    hash = mixFingerprint(hash, sharedReverbHosting.load() ? 1u : 0u);
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(selfStreamGain.load(std::memory_order_acquire))));
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(selfStreamPan.load(std::memory_order_acquire))));
    hash = mixFingerprint(hash, selfStreamMuted.load(std::memory_order_acquire) ? 1u : 0u);
    hash = mixFingerprint(hash, selfStreamAudition.load(std::memory_order_acquire) ? 1u : 0u);
    hash = mixFingerprint(hash, isMasterLimiterEnabled() ? 1u : 0u);
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(getMasterLimiterThresholdDb())));
    hash = mixFingerprint(hash, static_cast<uint64_t>(std::hash<float>{}(getMasterLimiterCeilingDb())));
    hash = mixFingerprint(hash, static_cast<uint64_t>(static_cast<int>(getMasterInsertTarget())));
    hash = mixFingerprint(hash, isMasterMonitorStreamMixEnabled() ? 1u : 0u);
    return hash;
}

void SonobusAudioProcessor::captureReceiveInsertSnapshot(RemotePeer* peer)
{
    if (!peer || !peer->receiveInsert)
        return;
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && !mm->isThisTheMessageThread())
        return;
    auto captured = roomeffectpresets::captureInsert(*peer->receiveInsert, {});
    {
        std::lock_guard<std::mutex> guard(peer->receiveInsertSnapshotMutex);
        peer->receiveInsertSnapshot = std::move(captured.slots);
    }
}

std::vector<roomeffectpresets::SlotSnapshot> SonobusAudioProcessor::getPeerReceiveInsertSnapshot(RemotePeer* peer) const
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
    if (selfStreamInsert) {
        auto captured = roomeffectpresets::captureInsert(*selfStreamInsert, {});
        std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
        savedSelfStreamInsertSlots = std::move(captured.slots);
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
    bool changed = false;
    if (insertFp != lastInsertFingerprint) {
        lastInsertFingerprint = insertFp;
        capturePersistentInsertSnapshots();
        changed = true;
    }
    if (paramFp != lastParamFingerprint) {
        lastParamFingerprint = paramFp;
        changed = true;
    }
    if (changed)
        markPersistentStateDirty();
    return changed;
}

void SonobusAudioProcessor::resetPersistentStateTracking()
{
    lastInsertFingerprint = computeInsertFingerprint();
    lastParamFingerprint = computeParamFingerprint();
    persistentFingerprintInitialized.store(true, std::memory_order_release);
}

std::shared_ptr<AudioPluginFormatManager> SonobusAudioProcessor::getPluginRestoreFormatsFor(const PluginDescription& description)
{
    if (!sharedReverbFormats) {
        sharedReverbFormats = std::make_shared<AudioPluginFormatManager>();
        sharedReverbFormats->addDefaultFormats();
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
        Timer::callAfterDelay(150, [this, weakInsert, slots = std::move(slots), alive, generation, inFlight, expectedGen]() mutable {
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
        formats->createPluginInstanceAsync(snap.description, state->sampleRate, state->blockSize,
            [this, state, stop, slotIndex, snap, formats](std::unique_ptr<AudioPluginInstance> instance, const String& error) mutable {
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
        slots = savedSelfStreamInsertSlots;
    }
    if (slots.empty() || !selfStreamInsert || (!forceReplace && selfStreamInsert->occupiedCount() > 0))
        return;
    selfStreamInsertRestoring->store(true);
    restoreInsertChainAsync(selfStreamInsert, std::move(slots), pluginRestoreAlive,
                            selfStreamInsertGeneration, selfStreamInsertRestoring);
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
    std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
    savedMasterPreInsertSlots = std::move(preSlots);
    savedMasterPostInsertSlots = std::move(postSlots);
}

void SonobusAudioProcessor::notifyMasterInsertStateChanged()
{
    captureMasterInsertSnapshots();
    notifyPersistentStateChanged();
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
                                std::shared_ptr<std::atomic<bool>> restoring,
                                const std::vector<roomeffectpresets::SlotSnapshot>& savedSlots) {
        if (!insert || restoring->load())
            return;
        std::vector<roomeffectpresets::SlotSnapshot> slots;
        {
            std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
            slots = savedSlots;
        }
        if (slots.empty() || (!forceReplace && insert->occupiedCount() > 0))
            return;
        restoring->store(true);
        restoreInsertChainAsync(insert, std::move(slots), pluginRestoreAlive, generation, restoring);
    };
    restoreOne(masterInsert, masterInsertGeneration, masterInsertRestoring, savedMasterPreInsertSlots);
    restoreOne(masterPostInsert, masterPostInsertGeneration, masterPostInsertRestoring, savedMasterPostInsertSlots);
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
        for (auto* peer : mRemotePeers)
            peer->sharedWetSink->reset();
        sharedReverbSource->remove_all();
        sharedReverbDestinations.clear();
        sharedReverbSource->stop();
        sharedReverbSourceRunning = false;
        // NOTE: Do NOT reset sharedReverbHostPlugin / savedSharedReverbPlugin here.
        // Leaving or switching rooms must keep the local shared reverb plugin and
        // its parameters loaded so reopening a room restores them.
    }
    sharedReverbRoom = room;
    sharedReverbHost = host;
    sharedReverbAvailable.store(room.isNotEmpty(), std::memory_order_release);
    sharedReverbHosting.store(hosting, std::memory_order_release);
    notifySendThread();
}

void SonobusAudioProcessor::updateSharedReverbDestinations()
{
    auto& destinations = sharedReverbDestinations;
    destinations.erase(std::remove_if(destinations.begin(), destinations.end(), [&](const auto& item) {
        for (auto* peer : mRemotePeers)
            if (canSendSharedReverbTo(*peer) && peer->endpoint == item.first
                && peer->remoteSinkId + sharedWetSinkOffset == item.second)
                return false;
        sharedReverbSource->remove_sink(item.first, item.second);
        return true;
    }), destinations.end());
    for (auto* peer : mRemotePeers) {
        if (canSendSharedReverbTo(*peer)) {
            const auto item = std::make_pair(peer->endpoint, peer->remoteSinkId + sharedWetSinkOffset);
            if (std::find(destinations.begin(), destinations.end(), item) == destinations.end()) {
                sharedReverbSource->add_sink(item.first, item.second, endpoint_send);
                destinations.push_back(item);
            }
        }
    }
}

bool SonobusAudioProcessor::setSharedReverbPlugin(std::unique_ptr<AudioPluginInstance> plugin, const MemoryBlock* savedState)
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
            roomeffectpresets::SlotSnapshot snap;
            snap.description = plugin->getPluginDescription();
            if (savedState && savedState->getSize() > 0)
                snap.state = *savedState;
            else
                plugin->getStateInformation(snap.state);
            savedSharedReverbPlugin = std::move(snap);
        } else {
            savedSharedReverbPlugin.reset();
        }
    }
    auto previous = sharedReverbHostPlugin.swapPlugin(std::move(plugin), blockSize);
    if (previous)
        previous->releaseResources();
    resetPersistentStateTracking();
    markPersistentStateDirty();
    return true;
}

void SonobusAudioProcessor::clearSharedReverbPlugin()
{
    if (isSharedReverbHosting())
        requestSharedReverb(false);
    sharedReverbWetOnly = false;
    sharedReverbBypassed = false;
    setSharedReverbPlugin(nullptr);
    notifySendThread();
    markPersistentStateDirty();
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
            hasSaved = savedSharedReverbPlugin.has_value();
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

    std::optional<roomeffectpresets::SlotSnapshot> snapshot;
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
    formats->createPluginInstanceAsync(snapshot->description, sampleRate, blockSize,
        [this, alive, formats, snapshot = std::move(*snapshot), generation](std::unique_ptr<AudioPluginInstance> instance, const String& error) {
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

void SonobusAudioProcessor::restoreSharedReverbSnapshotAsync(const std::optional<roomeffectpresets::SlotSnapshot>& snapshot)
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
        savedSharedReverbPlugin = snapshot;
    }
    const uint64_t expectedGen = ++sharedReverbGeneration;
    sharedReverbRestoring.store(false);
    if (!snapshot) {
        clearSharedReverbHostPluginOnMessageThread();
        notifyPersistentStateChanged();
        return;
    }
    if (sharedReverbHostPlugin.hasPlugin()
        && sharedReverbHostPlugin.getIdentifier() != snapshot->description.createIdentifierString()) {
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
    formats->createPluginInstanceAsync(snapshotCopy.description, sampleRate, blockSize,
        [this, alive, formats, snapshotCopy, expectedGen](std::unique_ptr<AudioPluginInstance> instance, const String& error) mutable {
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
                notifyPersistentStateChanged();
        });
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

std::vector<SonobusAudioProcessor::MixerPeer> SonobusAudioProcessor::getMixerPeers() const
{
    const ScopedReadLock lock(mCoreLock);
    std::vector<MixerPeer> result;
    result.reserve(static_cast<size_t>(mRemotePeers.size()));
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (peer->awaitingRoomRoster
            || (!peer->connected && peer->userName.isEmpty() && peer->recvAllow))
            continue;
        const bool canPan = peer->recvChannels > 0 && peer->numChanGroups > 0;
        const auto pan = canPan ? roommixer::getParticipantPan(peer->numChanGroups,
            [&](int group) { return peer->chanGroups[group].params.numChannels; },
            [&](int group, int channel) { return getRemotePeerChannelPan(i, group, channel); }) : 0.0f;
        const auto peakL = peer->mixerMeterPeak.exchange(0.0f, std::memory_order_relaxed);
        const auto peakR = peer->mixerMeterPeakR.exchange(0.0f, std::memory_order_relaxed);
        const auto tapMode = static_cast<roomsharedreverb::SendTapMode>(
            peer->sharedReverbTapMode.load(std::memory_order_relaxed));
        const bool effectivePreFader = roomsharedreverb::isEffectivePreFader(sharedReverbPreFader.get(), tapMode);
        const bool overridden = tapMode != roomsharedreverb::SendTapMode::inherit;
        result.push_back({ peer->receiveInsert, getRemotePeerDisplayName(i), peer->gain,
                           pan, peer->recvAllow ? peakL : 0.0f,
                           canPan, !peer->recvAllow, peer->soloed,
                           effectivePreFader, overridden,
                           peer->recvAllow ? peakR : 0.0f,
                           peer->recvChannels,
                           peer->recvAllow ? peer->mixerLoudnessMeter.getIntegratedLufs()
                                           : -std::numeric_limits<float>::infinity() });
    }
    return result;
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
            case MixerControl::gain: setRemotePeerLevelGain(i, static_cast<float>(value)); break;
            case MixerControl::pan: {
                const auto* peer = mRemotePeers.getUnchecked(i);
                if (peer->recvChannels > 0) {
                    roommixer::setParticipantPan(static_cast<float>(value), peer->numChanGroups,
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
            case MixerControl::solo: setRemotePeerSoloed(i, value != 0.0); break;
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


void SonobusAudioProcessor::updateDynamicResampling()
{
    const ScopedReadLock sl (mCoreLock);
    bool newval = mDynamicResampling.get();
    for (int i=0; i < mRemotePeers.size(); ++i) {
        RemotePeer * remote = mRemotePeers.getUnchecked(i);
        remote->oursink->set_dynamic_resampling(newval ? 1 : 0);
        remote->oursource->set_dynamic_resampling(newval ? 1 : 0);
    }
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

void SonobusAudioProcessor::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &mTransportSource) {
        if (!mTransportSource.isPlaying() && mTransportSource.getCurrentPosition() >= mTransportSource.getLengthInSeconds()) {
            // at end, return to start
            mTransportSource.setPosition(0.0);
        }

#if 0
        if (mSendChannels.get() == 0) {
            if (mTransportSource.isPlaying() && mSendPlaybackAudio.get()) {
                // override sending
                int srcchans = mCurrentAudioFileSource ? mCurrentAudioFileSource->getAudioFormatReader()->numChannels : 2;
                setRemotePeerOverrideSendChannelCount(-1, jmax(getMainBusNumInputChannels(), srcchans));
            }
            else if (!mTransportSource.isPlaying()) {
                // remove override
                setRemotePeerOverrideSendChannelCount(-1, -1);
            }
        }
#endif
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



void SonobusAudioProcessor::parameterChanged (const String &parameterID, float newValue)
{
    if (parameterID == paramDry) {
        mDry = newValue;
    }
    else if (parameterID == paramInGain) {
        //mInGain = newValue; // NO LONGER USE GLOBAL mInGain

        // for now just apply it to the first input channel group
        //mInputChannelGroups[0].gain = newValue;
    }
    else if (parameterID == paramMetGain) {
        mMetGain = newValue;
        //mMetChannelGroup.params.gain = newValue;
    }
    else if (parameterID == paramMetTempo) {
        mMetTempo = newValue;
    }
    else if (parameterID == paramMetTimeSig) {
        mMetTimeSig = (int) newValue;
    }
    else if (parameterID == paramMetEnabled) {
        mMetEnabled = newValue > 0;
    }
    else if (parameterID == paramDynamicResampling) {
        mDynamicResampling = newValue > 0;
        updateDynamicResampling();
    }
    else if (parameterID == paramAutoReconnectLast) {
        mAutoReconnectLast = newValue > 0;
    }
    else if (parameterID == paramDefaultPeerLevel) {
        mDefUserLevel = newValue;
    }
    else if (parameterID == paramSyncMetToHost) {
        mSyncMetToHost = newValue > 0;
    }
    else if (parameterID == paramSyncMetToFilePlayback) {
        mSyncMetStartToPlayback = newValue > 0;
    }
    else if (parameterID == paramSendChannels) {
        mSendChannels = (int) newValue;
        
        setRemotePeerNominalSendChannelCount(-1, mSendChannels.get());
        updateRemotePeerUserFormat();
    }
    else if (parameterID == paramMainReverbSize)
    {
        mMainReverbSize = newValue;
        mMainReverbParams.roomSize = jmap(mMainReverbSize.get(), 0.55f, 1.0f); //  mMainReverbSize.get() * 0.55f + 0.45f;
        mReverbParamsChanged = true;
        
        mMReverb.setParameter(MVerbFloat::SIZE, jmap(mMainReverbSize.get(), 0.45f, 0.95f)); 
        mMReverb.setParameter(MVerbFloat::DECAY, jmap(mMainReverbSize.get(), 0.45f, 0.95f));

        
        //mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
        //mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));

        //mMainReverb->setParameters(mMainReverbParams);
    }
    else if (parameterID == paramMainReverbLevel)
    {
        mMainReverbLevel = newValue;
        mMainReverbParams.wetLevel = mMainReverbLevel.get() * 0.35f;
        mReverbParamsChanged = true;
        mMReverb.setParameter(MVerbFloat::GAIN, jmap(mMainReverbLevel.get(), 0.0f, 0.8f)); 

        //mZitaControl.setParamValue("/Zita_Rev1/Output/Level", jlimit(-70.0f, 40.0f, Decibels::gainToDecibels(mMainReverbLevel.get()) + 0.0f));
        mZitaControl.setParamValue("/Zita_Rev1/Output/Level", jlimit(-70.0f, 40.0f, Decibels::gainToDecibels(mMainReverbLevel.get()) + 6.0f));
        //mMainReverb->setParameters(mMainReverbParams);
    }
    else if (parameterID == paramMainReverbDamping)
    {
        mMainReverbDamping = newValue;
        mMainReverbParams.damping = mMainReverbDamping.get();
        mReverbParamsChanged = true;
        mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/HF_Damping",                                    
                                   jmap(mMainReverbDamping.get(), 23520.0f, 1500.0f));
        mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mMainReverbDamping.get(), 0.0f, 0.85f));                

    }
    else if (parameterID == paramMainReverbPreDelay)
    {
        mMainReverbPreDelay = newValue;
        mZitaControl.setParamValue("/Zita_Rev1/Input/In_Delay",                                    
                                   jlimit(0.0f, 100.0f, mMainReverbPreDelay.get()));      
        mMReverb.setParameter(MVerbFloat::PREDELAY, jmap(mMainReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms

    }
    else if (parameterID == paramMainReverbEnabled) {
        mMainReverbEnabled = newValue > 0;
    }
    else if (parameterID == paramMainReverbModel) {
        mMainReverbModel = (int) newValue;

        mReverbParamsChanged = true;        
    }
    else if (parameterID == paramInputReverbSize)
    {
        mInputReverbSize = newValue;

        mInputReverb.setParameter(MVerbFloat::SIZE, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
        mInputReverb.setParameter(MVerbFloat::DECAY, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    }
    else if (parameterID == paramInputReverbLevel)
    {
        mInputReverbLevel = newValue;
        mInputReverb.setParameter(MVerbFloat::GAIN, jmap(mInputReverbLevel.get(), 0.0f, 0.8f));
    }
    else if (parameterID == paramInputReverbDamping)
    {
        mInputReverbDamping = newValue;
        mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mInputReverbDamping.get(), 0.0f, 0.85f));

    }
    else if (parameterID == paramInputReverbPreDelay)
    {
        mInputReverbPreDelay = newValue;
        mInputReverb.setParameter(MVerbFloat::PREDELAY, jmap(mInputReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms
    }

    else if (parameterID == paramSendFileAudio) {
        mSendPlaybackAudio = newValue > 0;

#if 0
        if (mTransportSource.isPlaying() && mSendPlaybackAudio.get()) {
            // override sending
            int srcchans = mCurrentAudioFileSource ? mCurrentAudioFileSource->getAudioFormatReader()->numChannels : 2;
            setRemotePeerOverrideSendChannelCount(-1, jmax(getMainBusNumInputChannels(), srcchans)); // should be something different?
        }
        else if (!mSendPlaybackAudio.get()) {
            // remove override
            setRemotePeerOverrideSendChannelCount(-1, -1); 
        }
#endif
    }
    else if (parameterID == paramSendSoundboardAudio) {
        mSendSoundboardAudio = newValue > 0;
    }
    else if (parameterID == paramHearLatencyTest) {
        mHearLatencyTest = newValue > 0;
    }
    else if (parameterID == paramMetIsRecorded) {
        mMetIsRecorded = newValue > 0;
    }
    else if (parameterID == paramSendMetAudio) {
        mSendMet = newValue > 0;
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    }
    else if (parameterID == paramMetMuted) {
        mMetMuted = newValue > 0;
    }
    else if (parameterID == paramMetSendToStream) {
        mMetSendToStream = newValue > 0;
    }
    else if (parameterID == paramMainInMute) {
        mMainInMute = newValue > 0;
    }
    else if (parameterID == paramMainMonitorSolo) {
        mMainMonitorSolo = newValue > 0;
        mAnythingSoloed = hasActiveSolo();
    }
    else if (parameterID == paramMainSendMute) {
        const ScopedWriteLock sl (mCoreLock);
        mMainSendMute = newValue > 0;
        for (auto* remote : mRemotePeers) {
            remote->sendAllow = remote->sendAllowCache && !mMainSendMute.get();
            if (!remote->sendAllow) {
                remote->sendActive = false;
                remote->oursource->stop();
            } else if (remote->connected || remote->groupName.isNotEmpty()) {
                remote->sendActive = true;
                remote->oursource->start();
            }
        }
    }
    else if (parameterID == paramMainRecvMute) {
        // allow or disallow sending to all peers

        mMainRecvMute = newValue > 0;
                       
        for (int i=0; i < getNumberRemotePeers(); ++i) {
            bool connected  = getRemotePeerConnected(i);
            bool isGroupPeer = getRemotePeerUserName(i).isNotEmpty();
            
            if (!connected && !isGroupPeer) {
                /*
                 String hostname;
                 int port = 0;
                 processor.getRemotePeerAddressInfo(i, hostname, port);
                 processor.connectRemotePeer(hostname, port);
                 */
            }
            else
            {
                if (!mMainRecvMute.get()) {
                    // turns on allow and allows receiving
                    // actually restores from cached values
                    bool cached = getRemotePeerRecvAllow(i, true);
                    setRemotePeerRecvActive(i, cached);
                } else {
                    // turns off sending and allow
                    // set cached value
                    bool curr = getRemotePeerRecvAllow(i);
                    setRemotePeerRecvAllow(i, curr, true); // set cached only
                    
                    setRemotePeerRecvAllow(i, false);
                }
            }
        }
    }
    else if (parameterID == paramWet) {
        mWet = newValue;
    }
    else if (parameterID == paramInMonitorMonoPan) {
        // old one
        mInMonMonoPan = newValue;
        mInputChannelGroups[0].params.pan[0] = newValue; // XXX
    }
    else if (parameterID == paramInMonitorPan1) {
        // old one
        mInMonPan1 = newValue;
        mInputChannelGroups[0].params.panStereo[0] = newValue;
    }
    else if (parameterID == paramInMonitorPan2) {
        // old one
        mInMonPan2 = newValue;
        mInputChannelGroups[0].params.panStereo[1] = newValue;
    }
    else if (parameterID == paramDefaultSendQual) {
        mDefaultAudioFormatIndex = (int) newValue;
        
        if (mChangingDefaultAudioCodecChangesAll) {
            for (int i=0; i < getNumberRemotePeers(); ++i) {
                setRemotePeerAudioCodecFormat(i, mDefaultAudioFormatIndex);
            }
        }
        
    }
    else if (parameterID == paramDefaultNetbufMs) {
        mBufferTime = newValue;
    }
    else if (parameterID == paramDefaultAutoNetbuf) {
        defaultAutoNetbufMode = (int) newValue;
    }

}

//==============================================================================
const String SonobusAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool SonobusAudioProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool SonobusAudioProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool SonobusAudioProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double SonobusAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int SonobusAudioProcessor::getNumPrograms()
{
    return 1;   // NB: some hosts don't cope very well if you tell them there are 0 programs,
                // so this should be at least 1, even if you're not really implementing programs.
}

int SonobusAudioProcessor::getCurrentProgram()
{
    return 0;
}

void SonobusAudioProcessor::setCurrentProgram (int index)
{
}

const String SonobusAudioProcessor::getProgramName (int index)
{
    return {};
}

void SonobusAudioProcessor::changeProgramName (int index, const String& newName)
{
}

//==============================================================================
void SonobusAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    const ScopedReadLock sl (mCoreLock);
    const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
    // Use this method as the place to do any pre-playback
    // initialisation that you need..
    bool blocksizechanged = lastSamplesPerBlock != samplesPerBlock;

    int inchannels =  getTotalNumInputChannels(); // getMainBusNumInputChannels();
    int outchannels = getMainBusNumOutputChannels();


    lastSamplesPerBlock = currSamplesPerBlock = samplesPerBlock;

    DBG("Prepare to play: SR " <<  sampleRate << "  prevrate: " << mPrevSampleRate <<  "  blocksize: " <<  samplesPerBlock << "  totinch: " << getTotalNumInputChannels() << "  mbinch: " << getMainBusNumInputChannels() << "  outch: " << getMainBusNumOutputChannels());
    DBG("  numinbuses: " << getBusCount(true) << "  numoutbuses: " << getBusCount(false));

    prepareSharedReverbPlugin(sampleRate, samplesPerBlock);
    for (auto* peer : mRemotePeers) {
        peer->receiveInsert->prepare(sampleRate, samplesPerBlock);
        peer->mixerLoudnessMeter.prepare(sampleRate);
    }
    selfStreamInsert->prepare(sampleRate, samplesPerBlock);
    restoreSelfStreamInsertIfReady();
    masterInsert->setReceiveChannels(2);
    masterPostInsert->setReceiveChannels(2);
    masterInsert->prepare(sampleRate, samplesPerBlock);
    masterPostInsert->prepare(sampleRate, samplesPerBlock);
    restoreSavedMasterInsertsIfReady();
    selfStreamLoudnessMeter.prepare(sampleRate);
    metLoudnessMeter.prepare(sampleRate);
    sharedReverbHostLoudnessMeter.prepare(sampleRate);
    sharedReverbReturnLoudnessMeter.prepare(sampleRate);
    outputLoudnessMeter.prepare(sampleRate);
    mLastSelfStreamGain = 1.0f;
    mLastSelfStreamPanL = 1.0f;
    mLastSelfStreamPanR = 1.0f;
    mLastSharedReverbLevel = 0.0f;
    mLastMetGain = 0.0f;
    
    mMetronome->setSampleRate(sampleRate);
    mMainReverb->setSampleRate(sampleRate);
    mMReverb.setSampleRate(sampleRate);
    mInputReverb.setSampleRate(sampleRate);

    mZitaReverb.init(sampleRate);
    mZitaReverb.buildUserInterface(&mZitaControl);

    //DBG("Zita Reverb Params:");
    //for(int i=0; i < mZitaControl.getParamsCount(); i++){
    //    DBG(mZitaControl.getParamAddress(i));
    //}
    
    // setting default values for the Faust module parameters
    mZitaControl.setParamValue("/Zita_Rev1/Output/Dry/Wet_Mix", -1.0f);
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Low_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/Mid_RT60", jlimit(1.0f, 8.0f, mMainReverbSize.get() * 7.0f + 1.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Output/Level", jlimit(-70.0f, 40.0f, Decibels::gainToDecibels(mMainReverbLevel.get()) + 6.0f));
    mZitaControl.setParamValue("/Zita_Rev1/Decay_Times_in_Bands_(see_tooltips)/HF_Damping",                                    
                               jmap(mMainReverbDamping.get(), 23520.0f, 1500.0f));


    //



    
    mMReverb.setParameter(MVerbFloat::MIX, 1.0f); // full wet
    mMReverb.setParameter(MVerbFloat::GAIN, jmap(mMainReverbLevel.get(), 0.0f, 0.8f)); 
    mMReverb.setParameter(MVerbFloat::SIZE, jmap(mMainReverbSize.get(), 0.45f, 0.95f)); 
    mMReverb.setParameter(MVerbFloat::DECAY, jmap(mMainReverbSize.get(), 0.45f, 0.95f));
    mMReverb.setParameter(MVerbFloat::EARLYMIX, 0.75f);
    mMReverb.setParameter(MVerbFloat::PREDELAY, jmap(mMainReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms
    mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, mMainReverbDamping.get());
    mMReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mMainReverbDamping.get(), 0.0f, 0.85f));                
    mMReverb.setParameter(MVerbFloat::BANDWIDTHFREQ, 1.0f);
    mMReverb.setParameter(MVerbFloat::DENSITY, 0.5f);


    mInputReverb.setParameter(MVerbFloat::MIX, 1.0f); // full wet
    mInputReverb.setParameter(MVerbFloat::GAIN, jmap(mInputReverbLevel.get(), 0.0f, 0.8f));
    mInputReverb.setParameter(MVerbFloat::SIZE, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    mInputReverb.setParameter(MVerbFloat::DECAY, jmap(mInputReverbSize.get(), 0.45f, 0.95f));
    mInputReverb.setParameter(MVerbFloat::EARLYMIX, 0.75f);
    mInputReverb.setParameter(MVerbFloat::PREDELAY, jmap(mInputReverbPreDelay.get(), 0.0f, 100.0f, 0.0f, 0.5f)); // takes 0->1  where = 200ms
    mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, mInputReverbDamping.get());
    mInputReverb.setParameter(MVerbFloat::DAMPINGFREQ, jmap(mInputReverbDamping.get(), 0.0f, 0.85f));
    mInputReverb.setParameter(MVerbFloat::BANDWIDTHFREQ, 1.0f);
    mInputReverb.setParameter(MVerbFloat::DENSITY, 0.5f);

    
    mMainReverbParams.roomSize = jmap(mMainReverbSize.get(), 0.55f, 1.0f);
    mMainReverb->setParameters(mMainReverbParams);



    mTransportBlockSize = jmax(2048, samplesPerBlock);
    mTransportSource.prepareToPlay(mTransportBlockSize, getSampleRate());

    //mAooSource->set_format(fmt->header);
    setupSourceFormat(0, mAooDummySource.get());
    mAooDummySource->setup(sampleRate, samplesPerBlock, getTotalNumInputChannels());



    if (lastInputChannels == 0 || lastOutputChannels == 0 || mInputChannelGroupCount == 0) {
        // first time these are set, do some initialization

        lastInputChannels = inchannels;
        lastOutputChannels = outchannels;

        if (mInputChannelGroupCount == 0) {
            mInputChannelGroupCount = 1;
            mInputChannelGroups[0].params.chanStartIndex = 0;
            mInputChannelGroups[0].params.numChannels = jmax(1, getMainBusNumInputChannels()); // default to only as many channels as the main input bus has
            mInputChannelGroups[0].params.monDestStartIndex = 0;
            mInputChannelGroups[0].params.monDestChannels = jmin(2, outchannels);
            mInputChannelGroups[0].commitMonitorDelayParams(); // need to do this too
        }
    }
    else if (lastInputChannels != inchannels || lastOutputChannels != outchannels) {

        lastInputChannels = inchannels;
        lastOutputChannels = outchannels;
    }

    //if (mInputChannelGroupCount == 0) {
    //    mInputChannelGroupCount = inchannels;
    //}

    // can't be more than number of inchannels
    //mInputChannelGroupCount = jmin(inchannels, mInputChannelGroupCount);
    mInputChannelGroupCount = jmin(MAX_CHANGROUPS, mInputChannelGroupCount);

    inputChannelMute.clearAbove(inchannels);
    inputChannelMute.resetRamps(inchannels);


    for (int i=0; /*i < mInputChannelGroupCount && */ i < MAX_CHANGROUPS; ++i) {
        mInputChannelGroups[i].init(sampleRate);
    }

    meterRmsWindow = sampleRate * METER_RMS_SEC / currSamplesPerBlock;

    int totsendchans = 0;
    int fileplaychans = mPlaybackChannels.load();
    int soundboardchans = soundboardChannelProcessor->getFileSourceNumberOfChannels();

    soundboardChannelProcessor->prepareToPlay(sampleRate, meterRmsWindow, currSamplesPerBlock);

    for (int cgi=0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS ; ++cgi) {
        totsendchans += mInputChannelGroups[cgi].params.numChannels;
    }
    // plus a possible metronome send
    if (mSendMet.get()) {
        totsendchans += 1;
    }
    if (mSendPlaybackAudio.get()) {
        // plus a possible file sending
        totsendchans += fileplaychans;
    }
    if (mSendSoundboardAudio.get()) {
        // plus a possible soundboard sending
        totsendchans += soundboardchans;
    }

    int realsendchans = mSendChannels.get() <= 0 ? totsendchans : mSendChannels.get() + (mSendMet.get() ? 1 : 0);
    mActiveSendChannels = totsendchans;

    inputMeterSource.resize (inchannels, meterRmsWindow);
    outputMeterSource.resize (outchannels, meterRmsWindow);
    postinputMeterSource.resize (totsendchans, meterRmsWindow);
    metMeterSource.resize (1, 2*meterRmsWindow);
    filePlaybackMeterSource.resize (fileplaychans, meterRmsWindow);
    sharedReverbHostMeter.resize(roomsharedreverb::maxAooSendChannels, meterRmsWindow);
    sharedReverbSendMeter.resize(2, meterRmsWindow);
    sharedReverbReturnMeter.resize(2, meterRmsWindow);

    if (sendMeterSource.getNumChannels() < realsendchans) {
        sendMeterSource.resize (realsendchans, meterRmsWindow);
    }

    setupSourceFormatsForAll();

    
    ensureBuffers(samplesPerBlock);


    mMetChannelGroup.init(sampleRate);
    mFilePlaybackChannelGroup.init(sampleRate);
    mRecMetChannelGroup.init(sampleRate);
    mRecFilePlaybackChannelGroup.init(sampleRate);


    if (lrintf(mPrevSampleRate) != lrintf(sampleRate) || blocksizechanged) {


        {
            const ScopedReadLock peersLock (mCoreLock);
            for (int i = 0; i < mRemotePeers.size(); ++i) {
                auto* peer = mRemotePeers.getUnchecked(i);
                if (peer->buffertimeMs < getMinimumRemotePeerBufferTime()
                    || peer->autosizeBufferMode == AutoNetBufferModeInitAuto)
                    setRemotePeerBufferTime(i, peer->autosizeBufferMode == AutoNetBufferModeInitAuto
                                                 ? getMinimumRemotePeerBufferTime() : peer->buffertimeMs);
            }
        }

        mPrevSampleRate = sampleRate;
    }

    sendRemotePeerInfoUpdate();
}

void SonobusAudioProcessor::setupSourceFormatsForAll()
{
    const ScopedReadLock sl (mCoreLock);
    //const ScopedLock slformat (mSourceFormatLock);

    double sampleRate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    setupSharedReverbSource(sampleRate, blockSize);
    int inchannels = getActiveSendChannelCount(); // getTotalNumInputChannels(); // getMainBusNumInputChannels();
    int outchannels = getMainBusNumOutputChannels();

    int i=0;
    for (auto s : mRemotePeers) {
        s->sendChannels = isAnythingRoutedToPeer(i) ? outchannels
                        : s->nominalSendChannels <= 0 ? inchannels
                        : s->nominalSendChannels + (mSendMet.get() ? 1 : 0);
        if (s->sendChannelsOverride > 0) {
            s->sendChannels = jmin(outchannels, s->sendChannelsOverride);
        }

        if (s->oursource) {
            setupSourceFormat(s, s->oursource.get());
            //setupSourceUserFormat(s, s->oursource.get());

            s->oursource->setup(sampleRate, blockSize, s->sendChannels);  // todo use inchannels maybe?
            float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * blockSize / getSampleRate());
            s->oursource->set_buffersize(sendbufsize);

        }
        const ScopedWriteLock sinkLock(s->sinkLock);
        if (s->oursink) {
            int sinkchan = jmax(outchannels, s->recvChannels);
            s->prepareWorkBuffer(outchannels, blockSize);
            s->oursink->setup(sampleRate, blockSize, sinkchan);
            s->sharedWetSinkBlockSize = blockSize;
            s->sharedWetSink->setup(sampleRate, s->sharedWetSinkBlockSize, 2);
        }

        if (s->latencysource) {
            setupSourceFormat(s, s->latencysource.get(), true);
            s->latencysource->setup(getSampleRate(), blockSize, 1);
            setupSourceFormat(s, s->echosource.get(), true);
            s->echosource->setup(getSampleRate(), blockSize, 1);
            float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * blockSize / getSampleRate());
            s->echosource->set_buffersize(sendbufsize);

            s->netBufAutoBaseline = getMinimumRemotePeerBufferTime();

            s->latencysink->setup(sampleRate, blockSize, 1);
            s->echosink->setup(sampleRate, blockSize, 1);

            //s->latencyProcessor.reset(new MTDM(sampleRate));
            //s->latencyMeasurer.reset(new LatencyMeasurer());
        }

        s->recvMeterSource.resize (s->recvChannels, meterRmsWindow);
        //s->sendMeterSource.resize (s->sendChannels, meterRmsWindow);

        // XXX
        for (auto chgrpi = 0; /*chgrpi < s->numChanGroups && */ chgrpi < MAX_CHANGROUPS; ++chgrpi) {
            s->chanGroups[chgrpi].init(sampleRate);
        };

        // for now the first channel group has them all
        //s->chanGroups[0].init(sampleRate);
        //s->chanGroups[0].numChannels = s->recvChannels;

        ++i;
    }

    updateRemotePeerUserFormat();

}


void SonobusAudioProcessor::releaseResources()
{
    // When playback stops, you can use this as an opportunity to free up any
    // spare memory, etc.
    mTransportSource.releaseResources();
    soundboardChannelProcessor->releaseResources();
    const ScopedReadLock lock(mCoreLock);
    for (auto* peer : mRemotePeers)
        peer->receiveInsert->release();
    selfStreamInsert->release();
    masterInsert->release();
    masterPostInsert->release();
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool SonobusAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
#if JucePlugin_IsMidiEffect
    ignoreUnused (layouts);
    return true;
#else
    

    auto plugtype = PluginHostType::getPluginLoadedAs();

    if (plugtype == AudioProcessor::wrapperType_VST) {
        // for now only allow mono or stereo usage with VST2
        // It really only exists for compatibility with OBS

        if (layouts.getMainInputChannelSet() != AudioChannelSet::mono()
            && layouts.getMainInputChannelSet() != AudioChannelSet::stereo()
            && layouts.getMainInputChannelSet() != AudioChannelSet::disabled()
            ) {
            return false;
        }
        if (layouts.getMainOutputChannelSet() != AudioChannelSet::mono()
            && layouts.getMainOutputChannelSet() != AudioChannelSet::stereo()
            && layouts.getMainOutputChannelSet() != AudioChannelSet::disabled()) {
            return false;
        }
    }

    return true;
  #endif
}
#endif

void SonobusAudioProcessor::timerCallback()
{
    if (++persistentPollCounter >= 15) {
        persistentPollCounter = 0;
        pollPersistentStateDirty();
    }
    if (!mBuffersResizeNeeded.exchange(false, std::memory_order_acquire))
        return;
    const ScopedReadLock peersLock(mCoreLock);
    const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
    if (getSampleRate() > 0)
        ensureBuffers(mRequestedBufferSamples.load(std::memory_order_relaxed));
}

void SonobusAudioProcessor::ensureBuffersAfterLayoutChange()
{
    if (getSampleRate() <= 0.0)
        return;

    if (auto* mm = MessageManager::getInstanceWithoutCreating();
        mm != nullptr && mm->isThisTheMessageThread())
    {
        // Layout edits happen on the message thread. Grow scratch buffers before the
        // next audio callback so channel count and mono-send gain never depend on the
        // asynchronously resized scratch capacity.
        const ScopedReadLock peersLock(mCoreLock);
        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        ensureBuffers(mRequestedBufferSamples.load(std::memory_order_relaxed));
    }
    else
    {
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    }
}

void SonobusAudioProcessor::ensureBuffers(int numSamples)
{
    // SonoRoom: pre-size working buffers so buffer-size probing never allocates on RT thread
    numSamples = jmax(numSamples, 2048, tempBuffer.getNumSamples());
    auto mainBusNumInputChannels  = getTotalNumInputChannels(); // getMainBusNumInputChannels();
    auto mainBusNumOutputChannels = getTotalNumOutputChannels();
    auto maxchans = jmax(2, jmax(mainBusNumOutputChannels, mainBusNumInputChannels));

    int totsendchans = 0;
    int selfrecchans = 0;

    for (int cgi=0; cgi < mInputChannelGroupCount && cgi < MAX_CHANGROUPS ; ++cgi) {
        totsendchans += mInputChannelGroups[cgi].params.numChannels;
    }
    selfrecchans = totsendchans;
    int sendCapacity = jmax(selfrecchans, mainBusNumInputChannels);

    // plus a possible metronome send
    if (mSendMet.get()) {
        totsendchans += 1;
        sendCapacity += 1;
    }
    int fileplaychans = mPlaybackChannels.load();
    int fileplaymaxchans = jmax(maxchans, fileplaychans);
    if (mSendPlaybackAudio.get()) {
        // plus a possible file sending
        totsendchans += fileplaychans;
        sendCapacity += fileplaymaxchans;
    }

    meterRmsWindow = getSampleRate() * METER_RMS_SEC / currSamplesPerBlock;

    int soundboardplaychans = soundboardChannelProcessor->getFileSourceNumberOfChannels();

    soundboardChannelProcessor->ensureBuffers(numSamples, maxchans, meterRmsWindow);

    if (mSendSoundboardAudio.get()) {
        // plus a possible soundboard sending
        totsendchans += soundboardplaychans;
        sendCapacity += soundboardplaychans;
    }

    bool needpeersendupdate = false;
    if (getActiveSendChannelCount() != totsendchans) {
        mActiveSendChannels = totsendchans;
        needpeersendupdate = true;
    }

    int realsendchans = mSendChannels.get() <= 0 ? totsendchans : mSendChannels.get() + (mSendMet.get() ? 1 : 0);
    const int meterChannels = mSendChannels.get() <= 0 ? sendCapacity : realsendchans;


    mActiveInputChannels = selfrecchans;

    if (sendMeterSource.getNumChannels() < meterChannels) {
        sendMeterSource.resize (meterChannels, meterRmsWindow);
    }
    if (postinputMeterSource.getNumChannels() < selfrecchans)
        postinputMeterSource.resize(selfrecchans, meterRmsWindow);

    if (filePlaybackMeterSource.getNumChannels() < fileplaychans) {
        filePlaybackMeterSource.resize (fileplaychans, meterRmsWindow);
    }


    auto maxworkbufchans = jmax(maxchans, sendCapacity, realsendchans);

    if (tempBuffer.getNumSamples() < numSamples || tempBuffer.getNumChannels() < maxchans) {
        tempBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (mixBuffer.getNumSamples() < numSamples || mixBuffer.getNumChannels() < maxchans) {
        mixBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (workBuffer.getNumSamples() < numSamples || workBuffer.getNumChannels() != maxworkbufchans) {

        // only grow the work buffer channel count
        if (maxworkbufchans > workBuffer.getNumChannels() || workBuffer.getNumSamples() < numSamples) {
            workBuffer.setSize(maxworkbufchans, numSamples, false, false, true);
        }

        needpeersendupdate = true;
    }
    if (inputBuffer.getNumSamples() < numSamples || inputBuffer.getNumChannels() != maxchans) {
        inputBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (monitorBuffer.getNumSamples() < numSamples || monitorBuffer.getNumChannels() != maxchans) {
        monitorBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (sendWorkBuffer.getNumSamples() < numSamples || sendWorkBuffer.getNumChannels() != maxworkbufchans) {
        sendWorkBuffer.setSize(maxworkbufchans, numSamples, false, false, true);
    }
    if (!roomaudio::fits(inputPostBuffer, sendCapacity, numSamples)) {
        const int channels = jmax(sendCapacity, inputPostBuffer.getNumChannels());
        inputPostBuffer.setSize(channels, numSamples, false, false, true);
        inputPreBuffer.setSize(channels, numSamples, false, false, true);
    }
    if (fileBuffer.getNumSamples() < numSamples || fileBuffer.getNumChannels() != fileplaymaxchans) {
        fileBuffer.setSize(fileplaymaxchans, numSamples, false, false, true);
    }
    if (metBuffer.getNumSamples() < numSamples || metBuffer.getNumChannels() != maxchans) {
        metBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (!roomaudio::fits(metMixBuffer, maxchans, numSamples)) {
        metMixBuffer.setSize(maxchans, numSamples, false, false, true);
        metMixBuffer.clear();
    }
    if (!roomaudio::fits(metOutBuffer, maxchans, numSamples)) {
        metOutBuffer.setSize(maxchans, numSamples, false, false, true);
        metOutBuffer.clear();
    }
    // SonoRoom: pre-size the shared reverb work buffer here so the RT callback never
    // has to allocate. Without this, sharedReverbBuffer stays 0x0, every fits() check
    // in processBlock() fails, and the entire shared reverb chain (host send meter,
    // plugin processing, wet send meter, local wet output) is silently skipped.
    if (roomaudio::needsSharedReverbResize(sharedReverbBuffer.getNumChannels(),
                                           sharedReverbBuffer.getNumSamples(), 2, numSamples)) {
        sharedReverbBuffer.setSize(2, numSamples, false, false, true);
    }
    if (mainFxBuffer.getNumSamples() < numSamples || mainFxBuffer.getNumChannels() != maxchans) {
        mainFxBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (inputRevBuffer.getNumSamples() < numSamples || inputRevBuffer.getNumChannels() != maxchans) {
        inputRevBuffer.setSize(maxchans, numSamples, false, false, true);
    }
    if (silentBuffer.getNumSamples() < numSamples) {
        silentBuffer.setSize(1, numSamples, false, false, true);
        silentBuffer.clear();
    }
    // SonoRoom: pre-size the self stream-output work buffers here so the RT
    // callback never allocates. fits() gates in processBlock() simply skip
    // the chain for oversized blocks instead of allocating.
    if (!roomaudio::fits(selfStreamWorkBuffer, 2, numSamples)) {
        selfStreamWorkBuffer.setSize(2, numSamples, false, false, true);
        selfStreamWorkBuffer.clear();
    }
    if (!roomaudio::fits(masterWorkBuffer, 2, numSamples)) {
        masterWorkBuffer.setSize(2, numSamples, false, false, true);
        masterWorkBuffer.clear();
    }
    if (!roomaudio::fits(streamMixBuffer, 2, numSamples)) {
        beginStreamOutputBlock();
        streamMixBuffer.setSize(2, numSamples, false, false, true);
        streamMixBuffer.clear();
    }
    for (int i=0; i < mRemotePeers.size(); ++i) {
        auto* remote = mRemotePeers.getUnchecked(i);
        {
            const ScopedWriteLock sinkLock(remote->sinkLock);
            remote->prepareWorkBuffer(getMainBusNumOutputChannels(), numSamples);
        }
        if (needpeersendupdate)
            updateRemotePeerSendChannels(i, remote);
    }
}


void SonobusAudioProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midiMessages)
{
    // SonoRoom: record RT heartbeat for audio watchdog
    mLastProcessBlockMs.store((std::int64_t) Time::getMillisecondCounter(), std::memory_order_relaxed);
    ScopedNoDenormals noDenormals;
    auto totalInputChannels  = getTotalNumInputChannels();
    auto mainBusInputChannels  = getMainBusNumInputChannels();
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
    bool sendfileaudio = mSendPlaybackAudio.get();
    bool sendsoundboardaudio = mSendSoundboardAudio.get();
    bool sendmet = mSendMet.get();

    bool userwritingpossible = userWritingPossible.load();
    bool writingpossible = writingPossible.load();

    inGain = mMainInMute.get() ? 0.0f : inGain;

    drynow = (mAnythingSoloed.get() && !mMainMonitorSolo.get()) ? 0.0f : drynow;

    if (hostSamples == 0)
        return;

    if (hostSamples != lastSamplesPerBlock) {
        //DBG("blocksize changed from " << lastSamplesPerBlock << " to " << numSamples);
        blocksizeCounter = 0;
    }
    else if (blocksizeCounter >= 0) {
        ++blocksizeCounter;

        if (blocksizeCounter > 30) { // change currblocksize if stable
            // SonoRoom RT fix: no DBG logging on the audio thread (locks the stderr/log mutex
            // and builds strings). The stabilization event is still observable via state.
            // DBG("sample frames stabilized at: " << numSamples);
            currSamplesPerBlock = hostSamples;
            blocksizeCounter = -1;
            mNeedsSampleSetup = true;

            //setupSourceFormatsForAll();
        }
    }
    lastSamplesPerBlock = hostSamples;

    int inputChannels = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
    {
        inputChannels += mInputChannelGroups[i].params.numChannels;
    }
    const int fileChannels = mPlaybackChannels.load(std::memory_order_relaxed);
    int totsendchans = inputChannels;
    // plus a possible metronome send
    if (sendmet) {
        totsendchans += 1;
    }
    if (sendfileaudio) {
        // plus a possible file sending
        totsendchans += fileChannels;
    }
    if (sendsoundboardaudio) {
        // plus a possible soundboard sending
        totsendchans += soundboardChannelProcessor->getFileSourceNumberOfChannels();
    }

    const int realsendchans = sendChans <= 0 ? totsendchans : sendChans + (sendmet ? 1 : 0);
    const auto requestResize = [&] {
        if (hostSamples > mRequestedBufferSamples.load(std::memory_order_relaxed))
            mRequestedBufferSamples.store(hostSamples, std::memory_order_relaxed);
        mBuffersResizeNeeded.store(true, std::memory_order_release);
    };

    const int numSamples = std::min({ hostSamples, inputPostBuffer.getNumSamples(),
                                      inputBuffer.getNumSamples(), sendWorkBuffer.getNumSamples(),
                                      tempBuffer.getNumSamples(), silentBuffer.getNumSamples() });
    if (numSamples < hostSamples || inputChannels != mActiveInputChannels.load(std::memory_order_relaxed)
        || totsendchans != getActiveSendChannelCount()
        || !roomaudio::fits(inputPostBuffer, inputChannels, numSamples)
        || !roomaudio::fits(sendWorkBuffer, realsendchans, numSamples)
        || sendMeterSource.getNumChannels() < realsendchans)
        requestResize();

    if (numSamples == 0 || !roomaudio::fits(inputBuffer, totalOutputChannels, numSamples)
        || !roomaudio::fits(tempBuffer, totalOutputChannels, numSamples)) {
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

    double useBpm = mMetTempo.get();
    bool syncmethost = mSyncMetToHost.get();
    bool syncmetplayback = mSyncMetStartToPlayback.get();

    AudioPlayHead * playhead = getPlayHead();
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
            mTempoParameter->setValueNotifyingHost(mTempoParameter->convertTo0to1(mMetTempo.get()));
        }
    }
    
    // main bus only
    
    for (auto i = mainBusInputChannels; i < mainBusOutputChannels; ++i) {
        // replicate last input channel (basically only if it's the 2nd channel)
        if (mainBusInputChannels > 0 && i < 2) {
            buffer.copyFrom(i, 0, buffer, mainBusInputChannels-1, 0, numSamples);
        } else {
            buffer.clear (i, 0, numSamples);            
        }
    }
    
    // other buses need clearing
    for (auto i = jmax(mainBusOutputChannels, totalInputChannels); i < jmax(totalOutputChannels, totalInputChannels); ++i) {
        buffer.clear (i, 0, numSamples);            
    }
    
    
    // This is the place where you'd normally do the guts of your plugin's
    // audio processing...
    // Make sure to reset the state if your inner loop is processing
    // the samples and the outer loop is handling the channels.
    // Alternatively, you can process the samples with the channels
    // interleaved by keeping the same state.


    uint64_t t = aoo_osctime_get();

    // meter input pre everything
    inputMeterSource.measureBlock (buffer, 0, numSamples);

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
    const bool recordPreFX = writingpossible && mRecordInputPreFX && fits(inputPreBuffer, 0);
    if (recordPreFX) {
        inputPreBuffer.clear(0, numSamples);
    }

    bool inReverbEnabled = false;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
    {
        if (mInputChannelGroups[i].params.inReverbSend > 0.0f) {
            inReverbEnabled = true;
            break;
        }
    }

    bool doinreverb = (inReverbEnabled || mLastInputReverbEnabled) && fits(inputRevBuffer, 2);
    int revfxchannels = 2;

    if (doinreverb) {
        inputRevBuffer.clear(0, numSamples);
    }


    // Input Gain and FX processing
    int destch = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
    {
        auto * revbuf = doinreverb ? &inputRevBuffer : nullptr;

        mInputChannelGroups[i].processBlock(buffer, inputPostBuffer, destch, mInputChannelGroups[i].params.numChannels, silentBuffer, numSamples, inGain,
                                            nullptr, revbuf, 0, revfxchannels, inReverbEnabled);

        if (recordPreFX) {
            // copy input as-is for later recording
            for (int ch = 0; ch < mInputChannelGroups[i].params.numChannels && destch + ch < inputPreBuffer.getNumChannels(); ++ch) {
                int usech = mInputChannelGroups[i].params.chanStartIndex + ch;
                const auto * srcbuf = usech < buffer.getNumChannels() ? buffer.getReadPointer(usech) : silentBuffer.getReadPointer(0);
                inputPreBuffer.copyFrom(destch + ch, 0, srcbuf, numSamples);
            }
        }

        destch += mInputChannelGroups[i].params.numChannels;
    }


    postinputMeterSource.measureBlock (inputPostBuffer, 0, numSamples);


    // compressor makeup meter level per channel
    destch = 0;
    for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
        float redlev = 1.0f;
        if (mInputChannelGroups[i].params.compressorParams.enabled && mInputChannelGroups[i].compressorOutputLevel) {
            redlev = jlimit(0.0f, 1.0f, Decibels::decibelsToGain(*mInputChannelGroups[i].compressorOutputLevel));
        }
        for (auto j=0; j < mInputChannelGroups[i].params.numChannels; ++j) {
            //int ch = mInputChannelGroups[i].chanStartIndex + j;
            int ch = destch + j;
            postinputMeterSource.setReductionLevel(ch, redlev);
        }
        destch += mInputChannelGroups[i].params.numChannels;
    }
    
    
    // do the input panning before everything else
    int sendCh = sendChans;
    //int sendPanChannels = sendCh == 0 ?  inputBuffer.getNumChannels() : jmin(inputBuffer.getNumChannels(), jmax(mainBusOutputChannels, sendCh));
    int sendPanChannels = jmin(sendWorkBuffer.getNumChannels(), realsendchans);
    const int voiceSendChannels = (sendCh <= 0) ? jmin(sendPanChannels, inputChannels) : jmin(sendPanChannels, sendCh);
    //int panChannels = jmin(inputBuffer.getNumChannels(), jmax(mainBusOutputChannels, sendCh));
    // if sending as mono, split the difference about applying gain attenuation for the number of input channels
    const int mixedInputChannels = jmin(inputChannels, inputPostBuffer.getNumChannels());
    const float tgain = voiceSendChannels == 1 ? 1.0f / jmax(1.0f, mixedInputChannels * 0.5f) : 1.0f;

    sendWorkBuffer.clear(0, numSamples);

    if (sendCh == 0 || voiceSendChannels > 2) {
        // copy straight-thru
        for (auto i = 0; i < voiceSendChannels && i < inputChannels && i < inputPostBuffer.getNumChannels(); ++i) {
            sendWorkBuffer.copyFrom (i, 0, inputPostBuffer, i, 0, numSamples);
        }
    }
    else {
        int srcstart = 0;

        for (auto i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i)
        {
            // change dest ch target
            int dstch = mInputChannelGroups[i].params.panDestStartIndex;  // todo change dest ch target
            int dstcnt = jmin(voiceSendChannels, mInputChannelGroups[i].params.panDestChannels);

            mInputChannelGroups[i].processPan(inputPostBuffer, srcstart, sendWorkBuffer, dstch, dstcnt, numSamples, tgain);
            srcstart += mInputChannelGroups[i].params.numChannels;
        }
    }

    const bool selfStreamOk = fits(selfStreamWorkBuffer, 2) && fits(streamMixBuffer, 2);

    // MAIN EFFECTS BUS
    bool mainReverbEnabled = mMainReverbEnabled.get();
    bool doreverb = (mainReverbEnabled || mLastMainReverbEnabled) && fits(mainFxBuffer, jmax(2, mainBusOutputChannels));
    bool hasmainfx = doreverb;
    int fxchannels = 2;

    if (doreverb)
        mainFxBuffer.clear(0, numSamples);


    // handle what's going to be monitored
    inputBuffer.clear(0, numSamples);

    bool anyinputsoloed = false;
    for (auto i = 0; i < mInputChannelGroupCount; ++i) {
        if (mInputChannelGroups[i].params.soloed) {
            anyinputsoloed = true;
            break;
        }
    }

    int monPanChannels = jmin(inputBuffer.getNumChannels(), totalOutputChannels);
    float tmgain = monPanChannels == 1 && mainBusInputChannels > 0 ? (1.0f/std::max(1.0f, (float)(mainBusInputChannels * 0.5f))): 1.0f;
    int srcstart = 0;
    for (auto i = 0; i < mInputChannelGroupCount; ++i)
    {
        float utmgain = anyinputsoloed && !mInputChannelGroups[i].params.soloed ? 0.0f : tmgain;
        int dstch = mInputChannelGroups[i].params.monDestStartIndex;
        int dstcnt = jmin(monPanChannels, mInputChannelGroups[i].params.monDestChannels);

        auto * revbuffer = doreverb ? &mainFxBuffer : nullptr;

        mInputChannelGroups[i].processMonitor(inputPostBuffer, srcstart,
                                              inputBuffer, dstch, dstcnt,
                                              numSamples, utmgain, nullptr, 
                                              revbuffer, 0, fxchannels, mainReverbEnabled, drynow);

        srcstart += mInputChannelGroups[i].params.numChannels;
    }

    // for multichannel send, met and file playback and soundboard follow the last input channel
    auto metstartch = srcstart;
    auto filestartch = sendmet ? metstartch + 1 : srcstart;
    const int metSendChannel = sendmet ? ((sendCh <= 0) ? metstartch : voiceSendChannels) : -1;

    // write out self-only output bus XXXX FIXME
    /*
    if (auto selfbus = getBus(false, OutSelfBusIndex)) {
        if (selfbus->isEnabled()) {
            int index = getChannelIndexInProcessBlockBuffer(false, OutSelfBusIndex, 0);
            int cnt = getChannelCountOfBus(false, OutSelfBusIndex);
            for (int i=0; i < cnt && i < inputPostBuffer.getNumChannels(); ++i) {
                int srcchan = i; //  i < mainBusInputChannels ? i : mainBusInputChannels - 1;
                buffer.copyFrom(index+i, 0, inputPostBuffer, srcchan, 0, numSamples);
            }
        }
    }
     */

    
    // file playback goes to everyone

    bool hasfiledata = false;
    double transportPos = syncmetplayback ? mTransportSource.getCurrentPosition() : 0.0;

    if (mPlaybackLoaded && fits(fileBuffer, fileChannels))
    {
        for (int offset = 0; offset < numSamples;) {
            const int count = jmin(mTransportBlockSize, numSamples - offset);
            AudioSourceChannelInfo info(&fileBuffer, offset, count);
            {
#if defined(SONOROOM_RTSAN)
                // RT-AUDIT: AudioTransportSource takes a CriticalSection shared with message-thread
                // setSource/setPosition. This pre-existing lock needs a separate fix.
                const __rtsan::ScopedDisabler disabler;
#endif
                mTransportSource.getNextAudioBlock(info);
            }
            offset += count;
        }
        hasfiledata = true;

        filePlaybackMeterSource.measureBlock(fileBuffer, 0, numSamples, fileChannels);

        int srcchans = fileChannels;

        if (sendfileaudio) {

            //add to main buffer for going out, mix as appropriate depending on how many channels being sent
            if (sendCh != 0 && voiceSendChannels == 1) {
                float fgain = srcchans > 0 ? (1.0f/std::max(1.0f, (float)(srcchans))): 1.0f;
                fgain *= mFilePlaybackChannelGroup.params.gain;
                auto lastfgain = _lastfplaygain;

                for (int channel = 0; channel < srcchans; ++channel) {
                    //sendWorkBuffer.addFrom(0, 0, fileBuffer, channel, 0, numSamples, fgain);
                    sendWorkBuffer.addFromWithRamp(0, 0, fileBuffer.getReadPointer(channel), numSamples, fgain, lastfgain);
                }

                _lastfplaygain = fgain;
            }
            else if (sendCh == 0 || voiceSendChannels > 2){
                // straight-thru

                // copy straight-thru
                // find file channels TODO
                auto filech = filestartch; // XXX
                //sendWorkBuffer.addFrom (filech, 0, fileBuffer, 0, 0, numSamples);
                auto fgain = mFilePlaybackChannelGroup.params.gain;
                auto lastfgain = _lastfplaygain;

                for (int channel = 0; channel < srcchans && filech < sendPanChannels; ++channel) {
                    //sendWorkBuffer.addFrom(filech, 0, fileBuffer, channel, 0, numSamples);
                    sendWorkBuffer.addFromWithRamp(filech, 0, fileBuffer.getReadPointer(channel), numSamples, fgain, lastfgain);
                    ++filech;
                }

                _lastfplaygain = fgain;
            }
            else if (voiceSendChannels == 2) {
                // change dest ch target
                int dstch = mFilePlaybackChannelGroup.params.panDestStartIndex;  // todo change dest ch target
                int dstcnt = jmin(voiceSendChannels, mFilePlaybackChannelGroup.params.panDestChannels);
                auto fgain = mFilePlaybackChannelGroup.params.gain;

                mFilePlaybackChannelGroup.processPan(fileBuffer, 0, sendWorkBuffer, dstch, dstcnt, numSamples, fgain);

                _lastfplaygain = fgain;
            }
        }

    }

    bool hassoundboarddata = soundboardChannelProcessor->processAudioBlock(numSamples);
    if (hassoundboarddata && sendsoundboardaudio) {
        int startChannel = sendfileaudio ? filestartch + fileChannels : filestartch;
        soundboardChannelProcessor->sendAudioBlock(sendWorkBuffer, numSamples, sendCh == 0 ? sendPanChannels : voiceSendChannels, startChannel);
    }

    // process metronome (rendered at unity reference level so remote peers are unaffected by local mute/gain)
    bool metenabled = mMetEnabled.get();
    float metgain = mMetGain.get();
    bool metmuted = mMetMuted.get();
    bool metsendtostream = mMetSendToStream.get();
    double mettempo = mMetTempo.get();
    bool metrecorded = mMetIsRecorded.get();
    bool dometfilesyncstart = syncmetplayback && mTransportWasPlaying != mTransportSource.isPlaying();
    bool syncmet = (syncmethost && hostPlaying) || (syncmetplayback && mTransportSource.isPlaying());

    if (dometfilesyncstart) {
        metenabled = mTransportSource.isPlaying();
        mMetEnabled = metenabled;
        // notify host
        mState.getParameter(paramMetEnabled)->setValueNotifyingHost(metenabled ? 1.0f : 0.0f);
    }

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
        double beattime = 0.0;
        if (syncmethost && hostPlaying && rposInfo->getPpqPosition()) {
            beattime = *rposInfo->getPpqPosition();
        }
        else if (syncmetplayback && mTransportSource.isPlaying()) {
            beattime = (mettempo / 60.0) * transportPos;
        }
        mMetronome->processMix(numSamples, metBuffer.getWritePointer(0), metBuffer.getWritePointer(mainBusOutputChannels > 1 ? 1 : 0), beattime, !syncmet);

        if (metenabled && hasMetMixBuffer) {
            metMixBuffer.copyFrom(0, 0, metBuffer, 0, 0, numSamples);
        }
    }
    mLastMetEnabled = metenabled;


    // process and mix in input reverb into sendworkbuffer (if sending mono or stereo)
    if (doinreverb) {

        if (inReverbEnabled != mLastInputReverbEnabled && inReverbEnabled) {
            mInputReverb.reset();
        }

        mInputReverb.process((float **)inputRevBuffer.getArrayOfWritePointers(), (float **)inputRevBuffer.getArrayOfWritePointers(), numSamples);

        if (inReverbEnabled != mLastInputReverbEnabled ) {
            float sgain = inReverbEnabled ? 0.0f : 1.0f;
            float egain = inReverbEnabled ? 1.0f : 0.0f;

            inputRevBuffer.applyGainRamp(0, numSamples, sgain, egain);
        }

        if (sendCh == 1 || sendCh == 2) {
            // mix it into send workbuffer (voice channels only, never the metronome channel)
            for (int channel = 0; channel < voiceSendChannels && channel < 2; ++channel) {
                sendWorkBuffer.addFrom(channel, 0, inputRevBuffer, channel, 0, numSamples);
            }
        }
    }

    mLastInputReverbEnabled = inReverbEnabled;


    // SonoRoom: sanitize outgoing send buffer before metering/encoding so NaN/Inf is never transmitted
    RoomSafetyGuard::sanitizeBlock(sendWorkBuffer.getArrayOfWritePointers(), sendWorkBuffer.getNumChannels(), numSamples);

    // send meter post panning (and post file/reverb, excluding the dedicated metronome send channel)
    sendMeterSource.measureBlock (sendWorkBuffer, 0, numSamples, sendPanChannels);

    // Add the dedicated metronome send channel after voice/send metering so the
    // unity-level metronome feed never covers or latches the user's input meter.
    if (hasMetBuffer && sendmet && metSendChannel >= 0 && metSendChannel < sendPanChannels) {
        sendWorkBuffer.addFrom(metSendChannel, 0, metBuffer, 0, 0, numSamples);
        float* metChanPtr = sendWorkBuffer.getWritePointer(metSendChannel);
        RoomSafetyGuard::sanitizeBlock(&metChanPtr, 1, numSamples);
    }


    bool hearlatencytest = mHearLatencyTest.get();

    bool anysoloed = mAnythingSoloed.get();
    float sharedWetLevel = 0.0f;
    bool sharedReverbReadyForMix = false;
    bool anyRemoteMet = false;


    // push data for going out
    {
        // SonoRoom: never block the RT audio thread on mCoreLock
        tempBuffer.clear(0, numSamples);
        const ScopedTryReadLock sl (mCoreLock);
        if (sl.isLocked()) {
        
        //mAooSource->process( buffer.getArrayOfReadPointers(), numSamples, t);
        
        anysoloed = hasActiveSolo();

        // SonoRoom RT fix: pre-clear sharedReverbBuffer before the peer loop so
        // pre-fader peers can accumulate directly into it before channel faders
        // are applied in-place, without any extra per-peer buffer allocation.
        const bool canProcessSharedReverb = numSamples > 0 && sharedReverbHost.isNotEmpty() && fits(sharedReverbBuffer, 2);
        const bool sharedReverbPreFaderGlobal = sharedReverbPreFader.get();
        if (canProcessSharedReverb)
            sharedReverbBuffer.clear(0, numSamples);
        
        int rindex = 0;
        
        for (auto & remote : mRemotePeers) 
        {
            remote->workBufferReady.store(false, std::memory_order_relaxed);
            const ScopedTryReadLock sinkSl (remote->sinkLock);
            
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
            if (remote->oursink->get_sourceoption(remote->endpoint, remote->remoteSourceId, aoo_opt_buffer_fill_ratio, &retratio, sizeof(retratio)) > 0) {
                remote->fillRatio.Z *= 0.95;
                remote->fillRatio.push(retratio);
                remote->fillRatioSlow.Z *= 0.99;
                remote->fillRatioSlow.push(retratio);
            }

            
            remote->oursink->process((float **)remote->workBuffer.getArrayOfWritePointers(), numSamples, t);
            remote->workBufferReady.store(true, std::memory_order_relaxed);

            // SonoRoom: extract any remote metronome channel into the shared local metronome
            // mix bus before peer gain/mute/insert/metering so every listener independently
            // controls mute, volume, and stream output for remote metronomes.
            for (auto cgi = 0; cgi < remote->numChanGroups; ++cgi) {
                const auto& cgParams = remote->chanGroups[cgi].params;
                if (!cgParams.isMetronome)
                    continue;
                anyRemoteMet = true;
                for (int c = 0; c < cgParams.numChannels; ++c) {
                    const int ch = cgParams.chanStartIndex + c;
                    if (ch >= 0 && ch < remote->workBuffer.getNumChannels()) {
                        if (!remote->resetSafetyMuted && !mMainRecvMute.get() && hasMetMixBuffer)
                            metMixBuffer.addFrom(0, 0, remote->workBuffer, ch, 0, numSamples);
                        remote->workBuffer.clear(ch, 0, numSamples);
                    }
                }
            }

            
            // record individual tracks pre-compressor/level/pan, ignoring muting/solo, raw material

            if (userwritingpossible) {
                const ScopedTryLock sl (writerLock);
                if (sl.isLocked() && remote->fileWriter)
                {
                    float *tmpbuf[MAX_PANNERS];
                    int numchan = remote->fileWriter->getWriter()->getNumChannels();
                    for (int i = 0; i < numchan && i < MAX_PANNERS; ++i) {
                        if (i < remote->recvChannels) {
                            tmpbuf[i] = remote->workBuffer.getWritePointer(i);
                        }
                        else {
                            tmpbuf[i] = silentBuffer.getWritePointer(0);
                        }
                    }
                    remote->fileWriter->write (tmpbuf, numSamples);
                }
            }

            // write out per-user output bus
            if (remote->recvActive && remote->recvChannels > 0) {
                if (auto userbus = getBus(false, OutUserBaseBusIndex + rindex)) {
                    if (userbus->isEnabled()) {
                        int index = getChannelIndexInProcessBlockBuffer(false, OutUserBaseBusIndex + rindex, 0);
                        int cnt = getChannelCountOfBus(false, OutUserBaseBusIndex + rindex);
                        for (int i=0; i < cnt; ++i) {
                            if (i < remote->recvChannels) {
                                buffer.copyFrom(index+i, 0, remote->workBuffer, i, 0, numSamples);
                            }
                            else {
                                // it should already be clear
                                //buffer.clear(index+i, 0, numSamples);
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
                const bool effectivePreFader = roomsharedreverb::isEffectivePreFader(sharedReverbPreFaderGlobal, tapMode);
                if (roomsharedreverb::shouldMixPeerPreFader(true, remote->groupName == sharedReverbRoom,
                        remote->recvAllow, remote->recvActive, remote->resetSafetyMuted,
                        mMainRecvMute.get(), effectivePreFader)) {
                    const int chans = jmin(remote->recvChannels, remote->workBuffer.getNumChannels());
                    for (int c = 0; c < chans; ++c)
                        sharedReverbBuffer.addFrom(c % 2, 0, remote->workBuffer, c, 0, numSamples);
                    if (chans == 1)
                        sharedReverbBuffer.addFrom(1, 0, remote->workBuffer, 0, 0, numSamples);
                }
            }

            // apply effects

            float usegain = remote->gain;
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

            bool anysubsolo = false;
            for (auto cgi = 0; cgi < remote->numChanGroups; ++cgi) {
                if (remote->chanGroups[cgi].params.soloed) {
                    anysubsolo = true;
                    break;
                }
            }

            for (auto cgi = 0; cgi < remote->numChanGroups; ++cgi) {
                remote->chanGroups[cgi].processBlock(remote->workBuffer, remote->workBuffer, remote->chanGroups[cgi].params.chanStartIndex,  remote->chanGroups[cgi].params.numChannels, silentBuffer, numSamples, usegain);
            }

            remote->_lastgain = usegain;


            remote->recvMeterSource.measureBlock (remote->workBuffer, 0, numSamples);
            const int workChans = remote->workBuffer.getNumChannels();
            const int activeChans = remote->recvChannels > 0 ? jmin(remote->recvChannels, workChans) : workChans;
            float peakL = 0.0f;
            float peakR = 0.0f;
            if (activeChans >= 2) {
                for (int ch = 0; ch < activeChans; ++ch) {
                    const float chPeak = remote->workBuffer.getMagnitude(ch, 0, numSamples);
                    if ((ch & 1) == 0)
                        peakL = jmax(peakL, chPeak);
                    else
                        peakR = jmax(peakR, chPeak);
                }
            } else if (activeChans == 1) {
                peakL = remote->workBuffer.getMagnitude(0, 0, numSamples);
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

            for (auto cgi = 0; cgi < remote->numChanGroups; ++cgi) {
                float redlev = 1.0f;
                if (remote->chanGroups[cgi].params.compressorParams.enabled && remote->chanGroups[cgi].compressorOutputLevel) {
                    redlev = jlimit(0.0f, 1.0f, Decibels::decibelsToGain(*remote->chanGroups[cgi].compressorOutputLevel));
                }
                for (auto j=0; j < remote->chanGroups[cgi].params.numChannels; ++j) {
                    int ch = remote->chanGroups[cgi].params.chanStartIndex + j;
                    remote->recvMeterSource.setReductionLevel(ch, redlev);
                }
            }

            ++rindex;
            
            if (wasSilent) continue; // can skip the rest, already fully muted/absent
            
            float tgain = mainBusOutputChannels == 1 && remote->recvChannels > 0 ? 1.0f/(float)remote->recvChannels : 1.0f;
            tgain *= usegain; // handles main solo


            remote->receiveInsert->withLocalAudio(remote->workBuffer, remote->recvChannels, numSamples, [&](auto& localAudio) {
                for (auto i = 0; i < remote->numChanGroups; ++i)
                {
                    // apply solo muting to the gain here
                    float adjgain = anysubsolo && !remote->chanGroups[i].params.soloed ? 0.0f : tgain;
                    // todo change dest ch target
                    int dstch = remote->chanGroups[i].params.panDestStartIndex;
                    int dstcnt = jmin(totalOutputChannels, remote->chanGroups[i].params.panDestChannels);
                    remote->chanGroups[i].processPan(localAudio, remote->chanGroups[i].params.chanStartIndex, tempBuffer, dstch, dstcnt, numSamples, adjgain);

                    if (doreverb) {
                        remote->chanGroups[i].processReverbSend(localAudio, remote->chanGroups[i].params.chanStartIndex, remote->chanGroups[i].params.numChannels, mainFxBuffer, 0, fxchannels, numSamples, mainReverbEnabled, false, adjgain);
                    }
                }
            });

        }
        
        
        
        // send out final outputs
        int i=0;
        for (auto & remote : mRemotePeers) 
        {
            if (remote->oursource && fits(workBuffer, jmax(1, remote->sendChannels))) {

                workBuffer.clear(0, numSamples);

                int sendchans = jmin(workBuffer.getNumChannels(), remote->sendChannels);

                for (int channel = 0; channel < remote->sendChannels && channel < sendWorkBuffer.getNumChannels() && channel < workBuffer.getNumChannels() ; ++channel) {
                    workBuffer.addFrom(channel, 0, sendWorkBuffer, channel, 0, numSamples);
                }

                // now add any cross-routed input
                int j=0;
                for (auto & crossremote : mRemotePeers) 
                {
                    if (mRemoteSendMatrix[j++][i]) {
                        const ScopedTryReadLock crossSinkSl (crossremote->sinkLock);
                        if (!crossSinkSl.isLocked() || !crossremote->workBufferReady.load(std::memory_order_relaxed))
                            continue;
                        for (int channel = 0; channel < sendchans; ++channel) {

                            // now apply panning

                            if (crossremote->recvChannels > 0 && remote->sendChannels > 1) {
                                for (int ch=0; ch < crossremote->recvChannels; ++ch) {
                                    const float pan = crossremote->recvChannels == 2 ? crossremote->recvStereoPan[ch] : crossremote->recvPan[ch];
                                    const float lastpan = crossremote->recvPanLast[ch];
                                    
                                    // apply pan law
                                    // -1 is left, 1 is right
                                    float pgain = channel == 0 ? (pan >= 0.0f ? (1.0f - pan) : 1.0f) : (pan >= 0.0f ? 1.0f : (1.0f+pan)) ;

                                    if (pan != lastpan) {
                                        float plastgain = channel == 0 ? (lastpan >= 0.0f ? (1.0f - lastpan) : 1.0f) : (lastpan >= 0.0f ? 1.0f : (1.0f+lastpan));
                                        
                                        workBuffer.addFromWithRamp(channel, 0, crossremote->workBuffer.getReadPointer(ch), numSamples, plastgain, pgain);
                                    } else {
                                        workBuffer.addFrom (channel, 0, crossremote->workBuffer, ch, 0, numSamples, pgain);                            
                                    }

                                    //remote->recvPanLast[ch] = pan;
                                }
                            } else if (channel < crossremote->workBuffer.getNumChannels()) {
                                
                                workBuffer.addFrom(channel, 0, crossremote->workBuffer, channel, 0, numSamples);
                            }
                            
                        }                        
                    }                    
                }
                
                
                remote->oursource->process((const float **)workBuffer.getArrayOfReadPointers(), numSamples, t);
                
                //remote->sendMeterSource.measureBlock (workBuffer);
                
                
                // now process echo and latency stuff
                const ScopedTryReadLock sinkLock(remote->sinkLock);
                if (!sinkLock.isLocked() || numSamples > remote->sharedWetSinkBlockSize) {
                    ++i;
                    continue;
                }
                
                workBuffer.clear(0, 0, numSamples);
                if (remote->echosink->process((float **)workBuffer.getArrayOfWritePointers(), numSamples, t)) {
                    //DBG("received something from our ECHO sink");
                    remote->echosource->process((const float **)workBuffer.getArrayOfReadPointers(), numSamples, t);
                }

                
                if (remote->activeLatencyTest && remote->latencyMeasurer) {
                    workBuffer.clear(0, 0, numSamples);
                    if (remote->latencysink->process((float **)workBuffer.getArrayOfWritePointers(), numSamples, t)) {
                        //DBG("received something from our latency sink");
                    }

                    // hear latency measure stuff (recv into right channel)
                    if (hearlatencytest) {
                        tempBuffer.addFrom(mainBusOutputChannels > 1 ? 1 : 0, 0, workBuffer, 0, 0, numSamples);
                    }

#if 1
                    remote->latencyMeasurer->processInput(workBuffer.getWritePointer(0), (int)lrint(getSampleRate()), numSamples);
                    remote->latencyMeasurer->processOutput(workBuffer.getWritePointer(0));
#else
                    remote->latencyProcessor->process(numSamples, workBuffer.getWritePointer(0), workBuffer.getWritePointer(0));
#endif

                    // hear latency measure stuff (send into left channel)
                    if (hearlatencytest) {
                        tempBuffer.addFrom(0, 0, workBuffer, 0, 0, numSamples);
                    }

                    
                    remote->latencysource->process((const float **)workBuffer.getArrayOfReadPointers(), numSamples, t);
                }
            }
            
            ++i;
        }

        // update last state
        for (auto & remote : mRemotePeers) 
        {
            for (int i=0; i < remote->recvChannels; ++i) {
                const float pan = remote->recvChannels == 2 ? remote->recvStereoPan[i] : remote->recvPan[i];

                remote->recvPanLast[i] = pan;
            }
        }

        if (numSamples > 0 && sharedReverbHost.isNotEmpty()) {
            // SonoRoom RT fix: never allocate here on the audio thread. The buffer is
            // pre-sized in ensureBuffers() and pre-cleared before the peer loop above.
            if (canProcessSharedReverb && sharedReverbHosting.load(std::memory_order_acquire)) {
                const roomsharedreverb::SendState state { true, mMainSendMute.get(), isSharedReverbSendMuted(), isSharedReverbBypassed() };
                const int hostMeterChannels = roomsharedreverb::hostMeterChannelCount(sendCh > 0 ? voiceSendChannels : realsendchans);
                if (state.mixHostInput())
                    sharedReverbHostMeter.measureBlock(sendWorkBuffer, 0, numSamples, hostMeterChannels);
                bool wetProcessed = false;
                if (!state.processPlugin()) {
                    // Bypassed: never run the plugin or leak dry audio into the wet return.
                    sharedReverbBuffer.clear(0, numSamples);
                } else {
                    auto addStereoFolded = [](AudioSampleBuffer& dest, const AudioSampleBuffer& src, int srcChans, int samples) {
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
                            for (auto* peer : mRemotePeers) {
                                const auto tapMode = static_cast<roomsharedreverb::SendTapMode>(
                                    peer->sharedReverbTapMode.load(std::memory_order_relaxed));
                                const roomsharedreverb::PeerMixContext mixCtx {
                                    true, peer->groupName == sharedReverbRoom,
                                    peer->recvAllow, peer->recvActive, peer->resetSafetyMuted,
                                    mMainRecvMute.get(),
                                    roomsharedreverb::isEffectivePreFader(sharedReverbPreFaderGlobal, tapMode)
                                };
                                if (!mixCtx.shouldMixPostFader())
                                    continue;
                                const ScopedTryReadLock sinkLock(peer->sinkLock);
                                if (!sinkLock.isLocked() || !peer->workBufferReady.load(std::memory_order_relaxed))
                                    continue;
                                addStereoFolded(sharedReverbBuffer, peer->workBuffer, peer->recvChannels, numSamples);
                            }
                            for (int offset = 0; offset < numSamples;) {
                                const int count = jmin(pluginBlockSize, numSamples - offset);
                                AudioBuffer<float> wet(sharedReverbBuffer.getArrayOfWritePointers(), 2, offset, count);
                                midi.clear();
                                plugin.processBlock(wet, midi);
                                offset += count;
                            }
                            if (state.sendWetAudio()) {
                                const float* channels[] { sharedReverbBuffer.getReadPointer(0), sharedReverbBuffer.getReadPointer(1) };
                                sharedReverbSource->process(channels, numSamples, t);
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
                for (auto* peer : mRemotePeers) {
                    if (peer->groupName == sharedReverbRoom && peer->userName == sharedReverbHost
                        && peer->recvAllow && !mMainRecvMute.get()) {
                        const ScopedTryReadLock sinkLock(peer->sinkLock);
                        if (sinkLock.isLocked() && numSamples <= peer->sharedWetSinkBlockSize) {
                            float* channels[] { sharedReverbBuffer.getWritePointer(0), sharedReverbBuffer.getWritePointer(1) };
                            peer->sharedWetSink->process(channels, numSamples, t);
                        }
                        break;
                    }
                }
            }
            if (canProcessSharedReverb) {
                sharedWetLevel = roomsharedreverb::localWetOutputGain(sharedReverbHearEnabled.get(), sharedReverbLevel.get());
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
        } // SonoRoom: end if (sl.isLocked())
        
        // end scoped lock
    }


    // BEGIN MAIN OUTPUT BUFFER WRITING


    bool inrevdirect = !(anysoloed && !mMainMonitorSolo.get()) && drynow == 0.0;
    bool dryrampit =  (fabsf(drynow - mLastDry) > 0.00001);

    // process monitoring


    clearOutput(0, numSamples);

    // EFFECTS


    // TODO other main FX
    if (mainReverbEnabled != mLastMainReverbEnabled) {

        float sgain = mainReverbEnabled ? 0.0f : 1.0f;
        float egain = mainReverbEnabled ? 1.0f : 0.0f;
        
        if (mainReverbEnabled) {
            mMainReverb->reset();
            mMReverb.reset();
            mZitaReverb.instanceClear();
        }

        /*
        for (int channel = 0; channel < mainBusOutputChannels; ++channel) {
            // others
            mainFxBuffer.addFromWithRamp(channel, 0, tempBuffer.getReadPointer(channel), numSamples, sgain, egain);

            // input
            if (inrevdirect) {
                mainFxBuffer.addFromWithRamp(channel, 0, inputBuffer.getReadPointer(channel), numSamples, sgain, egain);
            } else {
                mainFxBuffer.addFromWithRamp(channel, 0, buffer.getReadPointer(channel), numSamples, sgain, egain);                
            }
        }
         */
    }
    else if (mainReverbEnabled){

        /*
        for (int channel = 0; channel < mainBusOutputChannels; ++channel) {
            // others
            mainFxBuffer.addFrom(channel, 0, tempBuffer, channel, 0, numSamples);

            // input
            if (inrevdirect) {
                mainFxBuffer.addFrom(channel, 0, inputBuffer, channel, 0, numSamples);
            } else {
                mainFxBuffer.addFrom(channel, 0, buffer, channel, 0, numSamples);                
            }
        }
         */

    }
    
    
    // add from tempBuffer (audio from remote peers)
    for (int channel = 0; channel < totalOutputChannels; ++channel) {

        buffer.addFrom(channel, 0, tempBuffer, channel, 0, numSamples);
    }
    if (sharedReverbReadyForMix && (sharedWetLevel != 0.0f || mLastSharedReverbLevel != 0.0f)) {
        for (int channel = 0; channel < jmin(2, mainBusOutputChannels); ++channel)
            buffer.addFrom(channel, 0, sharedReverbBuffer, channel, 0, numSamples);
    }
    
    

    if (doreverb) {
        // assumes reverb is NO dry
        
        if (mReverbParamsChanged) {
            mMainReverb->setParameters(mMainReverbParams);
            mReverbParamsChanged = false;
        }
        
        if (mLastReverbModel != mMainReverbModel.get()) {
            mMReverb.reset();
            mMainReverb->reset();
            mZitaReverb.instanceClear();
        }
        
        if (mMainReverbModel.get() == ReverbModelMVerb) {
            if (mainBusOutputChannels > 1) {            
                mMReverb.process((float **)mainFxBuffer.getArrayOfWritePointers(), (float **)mainFxBuffer.getArrayOfWritePointers(), numSamples);
            } 
        }
        else if (mMainReverbModel.get() == ReverbModelZita) {
            if (mainBusOutputChannels > 1) {            
                mZitaReverb.compute(numSamples, (float **)mainFxBuffer.getArrayOfWritePointers(), (float **)mainFxBuffer.getArrayOfWritePointers());
            }
        }
        else {
            if (mainBusOutputChannels > 1) {            
                mMainReverb->processStereo(mainFxBuffer.getWritePointer(0), mainFxBuffer.getWritePointer(1), numSamples);
            } else {
                mMainReverb->processMono(mainFxBuffer.getWritePointer(0), numSamples);
            }            
        }
    }

    if (doreverb && mLastHasMainFx != hasmainfx) {
        float sgain = hasmainfx ? 0.0f : 1.0f;
        float egain = hasmainfx ? 1.0f : 0.0f;

        mainFxBuffer.applyGainRamp(0, numSamples, sgain, egain);
    } 

    mLastHasMainFx = hasmainfx;
    mLastMainReverbEnabled = mainReverbEnabled;
    mLastReverbModel = (ReverbModel) mMainReverbModel.get();
    
    // add from main FX
    if (hasmainfx) {
        for (int channel = 0; channel < mainBusOutputChannels; ++channel) {
            buffer.addFrom(channel, 0, mainFxBuffer, channel, 0, numSamples);
        }        
    }


    // add from file playback buffer
    if (hasfiledata) {

        int dstch = mFilePlaybackChannelGroup.params.monDestStartIndex;
        int dstcnt = jmin(totalOutputChannels, mFilePlaybackChannelGroup.params.monDestChannels);
        auto fgain = mFilePlaybackChannelGroup.params.gain;

        // process the monitor part of the metchannelgroup
        mFilePlaybackChannelGroup.processMonitor(fileBuffer, 0, buffer, dstch, dstcnt, numSamples, fgain);
    }

    if (hassoundboarddata) {
        soundboardChannelProcessor->processMonitor(buffer, numSamples, totalOutputChannels);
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
        const float* const* metChannels = metMixBuffer.getArrayOfReadPointers();
        metLoudnessMeter.processBlock(metChannels, 1, numSamples);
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

    if (!selfStreamOk) {
        selfStreamPeakL.store(0.0f, std::memory_order_relaxed);
        selfStreamPeakR.store(0.0f, std::memory_order_relaxed);
        selfStreamLoudnessMeter.processSilence(numSamples);
    }
    if (selfStreamOk) {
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

        const float sgain = selfStreamGain.load(std::memory_order_acquire);
        const float span = selfStreamPan.load(std::memory_order_acquire);
        const float panL = span >= 0.0f ? (1.0f - span) : 1.0f;
        const float panR = span >= 0.0f ? 1.0f : (1.0f + span);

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

    if (selfStreamOk) {
        const int streamChannels = jmin(2, totalOutputChannels);
        streamMixBuffer.clear(0, numSamples);
        for (int channel = 0; channel < streamChannels; ++channel)
            streamMixBuffer.copyFrom(channel, 0, buffer, channel, 0, numSamples);
        if (streamChannels == 1)
            streamMixBuffer.copyFrom(1, 0, streamMixBuffer, 0, 0, numSamples);
        if (!streamMuted) {
            for (int ch = 0; ch < 2; ++ch)
                streamMixBuffer.addFrom(ch, 0, selfStreamWorkBuffer, ch, 0, numSamples);
        }
        if (hasMetOut && metsendtostream) {
            const int metChannels = jmin(2, totalOutputChannels);
            for (int ch = 0; ch < metChannels; ++ch)
                streamMixBuffer.addFrom(ch, 0, metOutBuffer, ch, 0, numSamples);
            if (metChannels == 1)
                streamMixBuffer.addFrom(1, 0, metOutBuffer, 0, 0, numSamples);
        }
        applyOutputGain(streamMixBuffer, 2);
    }

    for (int channel = 0; channel < totalOutputChannels; ++channel) {
        if (dryrampit)
            buffer.addFromWithRamp(channel, 0, inputBuffer.getReadPointer(channel), numSamples, mLastDry, drynow);
        else
            buffer.addFrom(channel, 0, inputBuffer, channel, 0, numSamples, drynow);
        if (doinreverb && channel < jmin(2, mainBusOutputChannels)) {
            if (dryrampit)
                buffer.addFromWithRamp(channel, 0, inputRevBuffer.getReadPointer(channel), numSamples, mLastDry, drynow);
            else if (drynow > 0.0f || inrevdirect)
                buffer.addFrom(channel, 0, inputRevBuffer, channel, 0, numSamples, inrevdirect ? 1.0f : drynow);
        }
    }
    if (selfStreamOk && !streamMuted && audition && !micTestLoopback) {
        for (int ch = 0; ch < jmin(2, totalOutputChannels); ++ch)
            buffer.addFrom(ch, 0, selfStreamWorkBuffer, ch, 0, numSamples);
    }
    if (hasMetOut && !micTestLoopback) {
        for (int ch = 0; ch < totalOutputChannels; ++ch)
            buffer.addFrom(ch, 0, metOutBuffer, ch, 0, numSamples);
    }
    applyOutputGain(buffer, mainBusOutputChannels);

    
    // output to file writer if necessary
    if (writingpossible) {
        const ScopedTryLock sl (writerLock);
        if (sl.isLocked())
        {
            if ((activeMixWriter.load() != nullptr
                || activeMixMinusWriter.load() != nullptr
                || activeSelfWriters[0].load() != nullptr)
                && fits(workBuffer, totalRecordingChannels) && fits(tempBuffer, totalRecordingChannels)
                && (!hasmainfx || fits(mainFxBuffer, totalRecordingChannels)))
            {
                // write the raw (pre or post FX) input
                if (activeSelfWriters[0].load() != nullptr && (!mRecordInputPreFX || recordPreFX)) {
                    const auto& selfBuffer = recordPreFX ? inputPreBuffer : inputPostBuffer;
                    const float * const* inbufs = selfBuffer.getArrayOfReadPointers();
                    int chindex = 0;
                    for (int i=0; i < mInputChannelGroupCount; ++i) {
                        int chcnt = mInputChannelGroups[i].params.numChannels;
                        const bool silenceIns = mRecordInputSilenceWhenMuted && (inGain == 0.0f || mInputChannelGroups[i].params.muted);
                        if (activeSelfWriters[i].load() != nullptr) {
                            // we need to make sure the writer has at least all the inputs it expects
                            const float * useinbufs[MAX_PANNERS];
                            for (int j=0; j < mSelfRecordChans[i] && j < MAX_PANNERS; ++j) {
                                useinbufs[j] = (j < chcnt && chindex + j < selfBuffer.getNumChannels() && !silenceIns)
                                    ? inbufs[chindex+j] : silentBuffer.getReadPointer(0);
                            }
                            activeSelfWriters[i].load()->write (useinbufs, numSamples);
                        }
                        chindex += chcnt;
                    }
                }

                // we need to mix the input, audio from remote peers, and the file playback together here
                workBuffer.clear(0, numSamples);


                bool rampit =  (fabsf(wetnow - mLastWet) > 0.00001);
                
                for (int channel = 0; channel < totalRecordingChannels; ++channel) {
                    
                    // apply Main out gain to audio from remote peers and file playback (should we?)
                    if (rampit) {
                        workBuffer.addFromWithRamp(channel, 0, tempBuffer.getReadPointer(channel), numSamples, mLastWet, wetnow);
                        if (hasmainfx) {
                            workBuffer.addFromWithRamp(channel, 0, mainFxBuffer.getReadPointer(channel), numSamples, mLastWet, wetnow);
                        }
                   }
                    else {
                        workBuffer.addFrom(channel, 0, tempBuffer, channel, 0, numSamples, wetnow);

                        if (hasmainfx) {
                            workBuffer.addFrom(channel, 0, mainFxBuffer, channel, 0, numSamples, wetnow);
                        }
                    }
                }

                if (hasfiledata) {
                    int dstch = mRecFilePlaybackChannelGroup.params.monDestStartIndex;
                    int dstcnt = jmin(totalOutputChannels, mRecFilePlaybackChannelGroup.params.monDestChannels);
                    auto fgain = mRecFilePlaybackChannelGroup.params.gain * wetnow;
                    // process the monitor part of the metchannelgroup
                    mRecFilePlaybackChannelGroup.processMonitor(fileBuffer, 0, workBuffer, dstch, dstcnt, numSamples, fgain);
                }

                if (hassoundboarddata) {
                    soundboardChannelProcessor->processMonitor(workBuffer, numSamples, totalOutputChannels, wetnow);
                }

                if (hasAnyMet && !metmuted && metrecorded && hasMetMixBuffer) {
                    int dstch = mRecMetChannelGroup.params.monDestStartIndex;
                    int dstcnt = jmin(totalOutputChannels, mRecMetChannelGroup.params.monDestChannels);
                    auto fgain = mRecMetChannelGroup.params.gain * wetnow;

                    // process the monitor part of the metchannelgroup
                    mRecMetChannelGroup.processMonitor(metMixBuffer, 0, workBuffer, dstch, dstcnt, numSamples, fgain);
                }

                if (activeMixMinusWriter.load() != nullptr) {
                    activeMixMinusWriter.load()->write (workBuffer.getArrayOfReadPointers(), numSamples);
                }

                // mix in input
                for (int channel = 0; channel < totalRecordingChannels; ++channel) {
                    if (channel >= inputBuffer.getNumChannels()) continue;
                    //int usechan = channel < mainBusInputChannels ? channel : channel > 0 ? channel-1 : 0;
                    auto usechan = channel;

                    if (mDry.get() > 0.0f) {
                        // copy input with monitor gain if > 0
                        if (dryrampit) {
                            workBuffer.addFromWithRamp(channel, 0, inputBuffer.getReadPointer(usechan), numSamples, mLastDry, drynow);

                            if (doinreverb && channel < 2) {
                                workBuffer.addFromWithRamp(channel, 0, inputRevBuffer.getReadPointer(channel), numSamples, mLastDry, drynow);
                            }
                        }
                        else {
                            workBuffer.addFrom(channel, 0, inputBuffer.getReadPointer(usechan), numSamples, drynow);

                            if (doinreverb && channel < 2) {
                                workBuffer.addFrom(channel, 0, inputRevBuffer.getReadPointer(usechan), numSamples, drynow);
                            }
                        }
                    }
                    else if (!anysoloed || mMainMonitorSolo.get()) {
                        // monitoring is off, we just mix it into written file at full volume, as long as no one else is soloed
                        workBuffer.addFrom(channel, 0, inputBuffer.getReadPointer(usechan), numSamples);

                        if (doinreverb && channel < 2) {
                            workBuffer.addFrom(channel, 0, inputRevBuffer.getReadPointer(usechan), numSamples);
                        }
                    }

                }

                if (activeMixWriter.load() != nullptr) {
                    if (sharedReverbReadyForMix && (sharedWetLevel != 0.0f || mLastSharedReverbLevel != 0.0f)) {
                        for (int channel = 0; channel < jmin(2, jmin(mainBusOutputChannels, totalRecordingChannels)); ++channel)
                            workBuffer.addFrom(channel, 0, sharedReverbBuffer, channel, 0, numSamples);
                    }
                    // write out full mix
                    activeMixWriter.load()->write (workBuffer.getArrayOfReadPointers(), numSamples);
                }
                
            }
        }
    }

    if (writingpossible || userwritingpossible) {
        mElapsedRecordSamples += numSamples;
    }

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

    // SonoRoom: master bus DSP chain (pre-insert -> configurable soft limiter ->
    // post-insert -> non-finite guard), with selectable StreamMix / LocalOutput target.
    {
        const auto limiterParams = getMasterLimiterParams();
        const auto target = getMasterInsertTarget();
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
            const float prePeakDb = res.prePeakLinear > 0.0f
                ? jmax(-100.0f, 20.0f * std::log10(res.prePeakLinear))
                : -100.0f;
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

        if (target == MasterInsertTarget::StreamMix) {
            bool streamTelemetryUpdated = false;
            if (selfStreamOk) {
                processInsert(masterInsert, streamMixBuffer, 2, [](auto&) {});
                const auto streamRes = masterStreamSoftLimiter.processBlock(
                    streamMixBuffer.getArrayOfWritePointers(), 2, numSamples, limiterParams);
                processInsert(masterPostInsert, streamMixBuffer, 2, [](auto&) {});
                const auto streamSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(
                    streamMixBuffer.getArrayOfWritePointers(), 2, numSamples);
                updateMasterTelemetry(streamRes, streamMixBuffer, 2);
                accumulateSafety(streamRes, streamSanitized);
                streamTelemetryUpdated = true;
                streamMixReady.publish(numSamples);
            }
            if (isMasterMonitorStreamMixEnabled() && selfStreamOk && !micTestLoopback) {
                const int copyChannels = jmin(2, totalOutputChannels);
                for (int ch = 0; ch < copyChannels; ++ch)
                    buffer.copyFrom(ch, 0, streamMixBuffer, ch, 0, numSamples);
                for (int ch = copyChannels; ch < totalOutputChannels; ++ch)
                    buffer.clear(ch, 0, numSamples);
            } else {
                const auto localRes = masterLocalSoftLimiter.processBlock(
                    buffer.getArrayOfWritePointers(), totalOutputChannels, numSamples, limiterParams);
                const auto localSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(
                    buffer.getArrayOfWritePointers(), totalOutputChannels, numSamples);
                if (!streamTelemetryUpdated)
                    updateMasterTelemetry(localRes, buffer, totalOutputChannels);
                accumulateSafety(localRes, localSanitized);
            }
        } else {
            const bool useStereoScratch = localInsertChannels == 1
                && roomaudio::fits(masterWorkBuffer, 2, numSamples);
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
            const auto localRes = masterLocalSoftLimiter.processBlock(
                buffer.getArrayOfWritePointers(), totalOutputChannels, numSamples, limiterParams);
            processLocalInsert(masterPostInsert);
            const auto localSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(
                buffer.getArrayOfWritePointers(), totalOutputChannels, numSamples);
            updateMasterTelemetry(localRes, buffer, totalOutputChannels);
            accumulateSafety(localRes, localSanitized);
            if (selfStreamOk) {
                const auto streamRes = masterStreamSoftLimiter.processBlock(
                    streamMixBuffer.getArrayOfWritePointers(), 2, numSamples, limiterParams);
                const auto streamSanitized = RoomSafetyGuard::sanitizeNonFiniteBlock(
                    streamMixBuffer.getArrayOfWritePointers(), 2, numSamples);
                accumulateSafety(streamRes, streamSanitized);
                streamMixReady.publish(numSamples);
            }
        }
        if (!selfStreamOk)
            beginStreamOutputBlock();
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
    mAnythingSoloed =  anysoloed;

    mTransportWasPlaying = mTransportSource.isPlaying();
}

//==============================================================================
bool SonobusAudioProcessor::hasEditor() const
{
    return true; // (change this to false if you choose to not supply an editor)
}

AudioProcessorEditor* SonobusAudioProcessor::createEditor()
{
    return new SonobusAudioProcessorEditor (*this);
}

AudioProcessorValueTreeState& SonobusAudioProcessor::getValueTreeState()
{
    return mState;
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
    item.setProperty("timestamp", timestamp, nullptr);
    item.setProperty("groupIsPublic", groupIsPublic, nullptr);

    return item;
}

void AooServerConnectionInfo::setFromValueTree(const ValueTree & item)
{    
    userName = item.getProperty("userName", userName);
    userPassword = item.getProperty("userPassword", userPassword);
    groupName = item.getProperty("groupName", groupName);
    groupPassword = item.getProperty("groupPassword", groupPassword);
    serverHost = item.getProperty("serverHost", serverHost);
    serverPort = item.getProperty("serverPort", serverPort);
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

void SonobusAudioProcessor::VideoLinkInfo::setFromValueTree(const ValueTree & item)
{
    roomMode = item.getProperty(videoLinkRoomModeKey, roomMode);
    showNames = item.getProperty(videoLinkShowNamesKey, showNames);
    screenShareMode = item.getProperty(videoLinkScreenShareParamsKey, screenShareMode);
    extraParams = item.getProperty(videoLinkExtraParamsKey, extraParams);
    beDirector = item.getProperty(videoLinkBeDirectorKey, beDirector);
    largeShare = item.getProperty(videoLinkLargeShareKey, largeShare);
    pushViewMode = item.getProperty(videoLinkPushViewModeKey, pushViewMode);
}


void SonobusAudioProcessor::getStateInformationWithOptions(MemoryBlock& destData, bool includecache, bool includeInputGroups, bool xmlformat)
{
    // You should use this method to store your parameters in the memory block.
    // You could do that either as raw data, or use the XML or ValueTree classes
    // as intermediaries to make it easy to save and load complex data.
    suppressPersistentStateDirty.store(true, std::memory_order_release);
    MemoryOutputStream stream(destData, false);

    auto tempstate = mState.copyState();

    ValueTree recentsTree = tempstate.getOrCreateChildWithName(recentsCollectionKey, nullptr);

    if (includecache) {
        // update state with our recents info
        recentsTree.removeAllChildren(nullptr);
        for (auto & info : mRecentConnectionInfos) {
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
    extraTree.setProperty(recordSelfPreFxKey, mRecordInputPreFX, nullptr);
    extraTree.setProperty(recordSelfSilenceMutedKey, mRecordInputSilenceWhenMuted, nullptr);
    extraTree.setProperty(recordFinishOpenKey, mRecordFinishOpens, nullptr);

    if (mDefaultRecordDir.isLocalFile()) {
        // backwards compat
        extraTree.setProperty(defRecordDirKey, mDefaultRecordDir.getLocalFile().getFullPathName(), nullptr);
    }
    extraTree.setProperty(defRecordDirURLKey, mDefaultRecordDir.toString(false), nullptr);

    extraTree.setProperty(lastBrowseDirKey, mLastBrowseDir, nullptr);
    extraTree.setProperty(sliderSnapKey, mSliderSnapToMouse, nullptr);
    extraTree.setProperty(disableShortcutsKey, mDisableKeyboardShortcuts, nullptr);
    extraTree.setProperty(peerDisplayModeKey, var((int)mPeerDisplayMode), nullptr);
    extraTree.setProperty(lastChatWidthKey, var((int)mLastChatWidth), nullptr);
    extraTree.setProperty(lastChatShownKey, mLastChatShown, nullptr);
    extraTree.setProperty(chatFontSizeOffsetKey, var((int)mChatFontSizeOffset), nullptr);
    extraTree.setProperty(chatUseFixedWidthFontKey, mChatUseFixedWidthFont, nullptr);
    extraTree.setProperty(lastSoundboardWidthKey, var((int)mLastSoundboardWidth), nullptr);
    extraTree.setProperty(lastSoundboardShownKey, mLastSoundboardShown, nullptr);
    extraTree.setProperty(linkMonitoringDelayTimesKey, mLinkMonitoringDelayTimes, nullptr);
    extraTree.setProperty(lastUsernameKey, getCurrentUsername(), nullptr);
    extraTree.setProperty(roomServerAddressKey, getRoomServerAddress(), nullptr);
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
    {
        std::optional<roomeffectpresets::SlotSnapshot> snapshot;
        auto* mm = MessageManager::getInstanceWithoutCreating();
        AudioPluginInstance* instance = nullptr;
        if (!mm || mm->isThisTheMessageThread())
            instance = sharedReverbHostPlugin.getForEditorOnMessageThread();
        if (instance) {
            roomeffectpresets::SlotSnapshot live;
            live.description = instance->getPluginDescription();
            instance->getStateInformation(live.state);
            snapshot = live;
            const ScopedLock savedLock(sharedReverbSavedLock);
            savedSharedReverbPlugin = std::move(live);
        } else {
            const ScopedLock savedLock(sharedReverbSavedLock);
            snapshot = savedSharedReverbPlugin;
        }
        bool wroteSharedReverb = false;
        if (snapshot) {
            if (auto xml = roomeffectpresets::slotToXml(*snapshot, 0)) {
                extraTree.setProperty(sharedReverbPluginKey, xml->toString(), nullptr);
                wroteSharedReverb = true;
            }
        }
        if (!wroteSharedReverb)
            extraTree.removeProperty(sharedReverbPluginKey, nullptr);
    }
    {
        std::vector<roomeffectpresets::SlotSnapshot> selfSlots;
        auto* mm = MessageManager::getInstanceWithoutCreating();
        if (mm && mm->isThisTheMessageThread()) {
            if (selfStreamInsert) {
                auto captured = roomeffectpresets::captureInsert(*selfStreamInsert, {});
                selfSlots = captured.slots;
            }
            std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
            savedSelfStreamInsertSlots = selfSlots;
        } else {
            std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
            selfSlots = savedSelfStreamInsertSlots;
        }
        if (!selfSlots.empty()) {
            const auto xml = roomeffectpresets::slotsToXmlString(selfSlots, "SelfStreamInsert");
            if (xml.isNotEmpty())
                extraTree.setProperty(selfStreamInsertKey, xml, nullptr);
            else
                extraTree.removeProperty(selfStreamInsertKey, nullptr);
        } else {
            extraTree.removeProperty(selfStreamInsertKey, nullptr);
        }
    }
    {
        captureMasterInsertSnapshots();
        std::vector<roomeffectpresets::SlotSnapshot> preSlots;
        std::vector<roomeffectpresets::SlotSnapshot> postSlots;
        {
            std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
            preSlots = savedMasterPreInsertSlots;
            postSlots = savedMasterPostInsertSlots;
        }
        const auto writeSlots = [&](const String& key, const String& rootTag,
                                    const std::vector<roomeffectpresets::SlotSnapshot>& slots) {
            if (!slots.empty()) {
                const auto xml = roomeffectpresets::slotsToXmlString(slots, rootTag);
                if (xml.isNotEmpty())
                    extraTree.setProperty(key, xml, nullptr);
                else
                    extraTree.removeProperty(key, nullptr);
            } else {
                extraTree.removeProperty(key, nullptr);
            }
        };
        writeSlots(masterPreInsertKey, "MasterPreInsert", preSlots);
        writeSlots(masterPostInsertKey, "MasterPostInsert", postSlots);
    }
    extraTree.setProperty(langOverrideCodeKey, mLangOverrideCode, nullptr);
    extraTree.setProperty(uiScaleFactorKey, (double) mUiScaleFactor, nullptr);
    extraTree.setProperty(useUnivFontKey, mUseUniversalFont, nullptr);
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
    }
    else {
        tempstate.removeChild(inputChannelGroupsTree, nullptr);
    }

    
    ValueTree extraChannelGroupsTree = tempstate.getOrCreateChildWithName(extraChannelGroupsStateKey, nullptr);
    extraChannelGroupsTree.removeAllChildren(nullptr);
    
    auto fpcg = mFilePlaybackChannelGroup.params.getValueTree();
    fpcg.setProperty("chgID", "filepb", nullptr);
    extraChannelGroupsTree.appendChild(fpcg, nullptr);

    auto metcg = mMetChannelGroup.params.getValueTree();
    metcg.setProperty("chgID", "met", nullptr);
    extraChannelGroupsTree.appendChild(metcg, nullptr);

    auto sbcg = soundboardChannelProcessor->getChannelGroupParams().getValueTree();
    sbcg.setProperty("chgID", "soundboard", nullptr);
    extraChannelGroupsTree.appendChild(sbcg, nullptr);

    
    ValueTree peerCacheTree = tempstate.getOrCreateChildWithName(peerStateCacheMapKey, nullptr);
    if (includecache) {
        if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && mm->isThisTheMessageThread()) {
            const ScopedReadLock peersLock(mCoreLock);
            for (auto* peer : mRemotePeers) {
                if (peer && peer->userName.isNotEmpty())
                    commitCacheForPeer(peer);
            }
        }
        // update state with our recents info
        peerCacheTree.removeAllChildren(nullptr);
        std::vector<ValueTree> cacheTrees;
        {
            const ScopedLock cacheLock(mPeerStateCacheLock);
            for (auto & info : mPeerStateCacheMap)
                cacheTrees.push_back(info.second.getValueTree());
        }
        for (auto & tree : cacheTrees)
            peerCacheTree.appendChild(tree, nullptr);
    } else {
        tempstate.removeChild(peerCacheTree, nullptr);
    }

    if (xmlformat) {
        stream.writeString(tempstate.toXmlString());
    }
    else {
        tempstate.writeToStream (stream);
    }

    suppressPersistentStateDirty.store(false, std::memory_order_release);
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); !mm || mm->isThisTheMessageThread())
        resetPersistentStateTracking();
    DBG("GETSTATE: " << tempstate.toXmlString());
}


//==============================================================================
void SonobusAudioProcessor::getStateInformation (MemoryBlock& destData)
{
    getStateInformationWithOptions(destData, true);

}

void SonobusAudioProcessor::setStateInformationWithOptions (const void* data, int sizeInBytes, bool includecache, bool includeInputGroups, bool xmlformat, bool allowAutoReconnect)
{
    // You should use this method to restore your parameters from this memory block,
    // whose contents will have been created by the getStateInformation() call.
    suppressPersistentStateDirty.store(true, std::memory_order_release);
    ValueTree tree;

    if (xmlformat) {
        tree = ValueTree::fromXml(String::createStringFromData(data, sizeInBytes));
    }
    else {
        tree = ValueTree::readFromData (data, sizeInBytes);
    }

    if (tree.isValid()) {
        mState.state = tree;
        
        DBG("SETSTATE: " << mState.state.toXmlString());

        ValueTree extraTree = mState.state.getChildWithName(extraStateCollectionKey);
        setSharedReverbSendMuted((bool)extraTree.getProperty(sharedReverbSendMutedKey, false));
        setSharedReverbBypassed((bool)extraTree.getProperty(sharedReverbBypassedKey, false));
        setSharedReverbHearEnabled((bool)extraTree.getProperty(sharedReverbHearEnabledKey, true));
        sharedReverbLevel = jlimit(0.0f, 1.0f, (float)(double)extraTree.getProperty(sharedReverbLevelKey, 0.5));
        setSharedReverbWetOnlyConfirmed((bool)extraTree.getProperty(sharedReverbWetOnlyKey, false));
        setSharedReverbPreFader((bool)extraTree.getProperty(sharedReverbPreFaderKey, false));
        {
            const auto clamped = RoomSafetyGuard::SoftLimiter::clampParams({
                (bool)extraTree.getProperty(masterLimiterEnabledKey, true),
                (float)(double)extraTree.getProperty(masterLimiterThresholdDbKey, -1.0),
                (float)(double)extraTree.getProperty(masterLimiterCeilingDbKey, -0.2) });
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
                    savedSharedReverbPlugin = restored;
                }
                ++sharedReverbGeneration;
                if (sharedReverbHostPlugin.hasPlugin()
                    && sharedReverbHostPlugin.getIdentifier() == restored->description.createIdentifierString()) {
                    if (restored->state.getSize() > 0) {
                        auto alive = sharedReverbAlive;
                        auto stateCopy = restored->state;
                        const uint64_t expectedGen = sharedReverbGeneration.load();
                        const String expectedId = restored->description.createIdentifierString();
                        MessageManager::callAsync([this, alive, stateCopy, expectedGen, expectedId] {
                            if (alive->load()
                                && sharedReverbGeneration.load() == expectedGen
                                && sharedReverbHostPlugin.getIdentifier() == expectedId) {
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
                std::lock_guard<std::mutex> guard(selfStreamSnapshotMutex);
                savedSelfStreamInsertSlots = selfSlots;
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
                                                std::vector<roomeffectpresets::SlotSnapshot>& savedSlots) {
                std::vector<roomeffectpresets::SlotSnapshot> slots;
                const String xml = extraTree.getProperty(key, String()).toString();
                if (xml.isNotEmpty())
                    slots = roomeffectpresets::slotsFromXmlString(xml);
                {
                    std::lock_guard<std::mutex> guard(masterInsertSnapshotMutex);
                    savedSlots = slots;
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
            prepareMasterChain(masterPreInsertKey, masterInsert,
                               masterInsertGeneration, masterInsertRestoring,
                               savedMasterPreInsertSlots);
            prepareMasterChain(masterPostInsertKey, masterPostInsert,
                               masterPostInsertGeneration, masterPostInsertRestoring,
                               savedMasterPostInsertSlots);
            restoreSavedMasterInsertsIfReady(true);
        }
        if (includecache) {
            ValueTree recentsTree = mState.state.getChildWithName(recentsCollectionKey);
            if (recentsTree.isValid()) {
                const ScopedLock lock (mRecentsLock);
                mRecentConnectionInfos.clear();
                if (extraTree.hasProperty(roomServerAddressKey)) {
                    for (auto child : recentsTree) {
                        AooServerConnectionInfo info;
                        info.setFromValueTree(child);
                        mRecentConnectionInfos.add(info);
                    }
                }
            }
        }

        if (extraTree.isValid()) {
            int port = extraTree.getProperty(useSpecificUdpPortKey, mUseSpecificUdpPort);
            setUseSpecificUdpPort(port);

            bool chqual = extraTree.getProperty(changeQualForAllKey, mChangingDefaultAudioCodecChangesAll);
            setChangingDefaultAudioCodecSetsExisting(chqual);

            bool chrqual = extraTree.getProperty(changeRecvQualForAllKey, mChangingDefaultRecvAudioCodecChangesAll);
            setChangingDefaultRecvAudioCodecSetsExisting(chrqual);

            uint32 opts = (uint32)(int) extraTree.getProperty(defRecordOptionsKey, (int)mDefaultRecordingOptions);
            setDefaultRecordingOptions(opts);

            uint32 fmt = (uint32)(int) extraTree.getProperty(defRecordFormatKey, (int)mDefaultRecordingFormat);
            setDefaultRecordingFormat((RecordFileFormat)fmt);

            int bps = (uint32)(int) extraTree.getProperty(defRecordBitsKey, (int)mDefaultRecordingBitsPerSample);
            setDefaultRecordingBitsPerSample(bps);

            bool linkmon = extraTree.getProperty(linkMonitoringDelayTimesKey, mLinkMonitoringDelayTimes);
            setLinkMonitoringDelayTimes(linkmon);

            bool prefx = extraTree.getProperty(recordSelfPreFxKey, mRecordInputPreFX);
            setSelfRecordingPreFX(prefx);

            bool silmute = extraTree.getProperty(recordSelfSilenceMutedKey, mRecordInputSilenceWhenMuted);
            setSelfRecordingSilenceWhenMuted(silmute);


            setRecordFinishOpens(extraTree.getProperty(recordFinishOpenKey, mRecordFinishOpens));


#if !(JUCE_IOS)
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
#if ! JUCE_ANDROID
                // backward compat (but not on android)
                String filestr = extraTree.getProperty(defRecordDirKey, "");
                if (filestr.isNotEmpty()) {
                    File recdir = File(filestr);
                    setDefaultRecordingDirectory(URL(recdir));
                }
#endif
            }
#endif

#if !(JUCE_IOS || JUCE_ANDROID)
            setLastBrowseDirectory(extraTree.getProperty(lastBrowseDirKey, mLastBrowseDir));
#endif
            setSlidersSnapToMousePosition(extraTree.getProperty(sliderSnapKey, mSliderSnapToMouse));
            setMixerInsertWellHeight((int)extraTree.getProperty(mixerInsertWellHeightKey, mixerInsertWellHeight));
            setMixerInputBayCollapsed((bool)extraTree.getProperty(mixerInputBayCollapsedKey, mixerInputBayCollapsed));
            setMixerInputBayWidth((int)extraTree.getProperty(mixerInputBayWidthKey, mixerInputBayWidth));
            setMixerLiveSmoothEnabled((bool)extraTree.getProperty(mixerLiveSmoothEnabledKey, mixerLiveSmoothEnabled));
            setMixerLiveSmoothDurationMs((int)extraTree.getProperty(mixerLiveSmoothDurationMsKey, mixerLiveSmoothDurationMs));
            setDisableKeyboardShortcuts(extraTree.getProperty(disableShortcutsKey, mDisableKeyboardShortcuts));
            setPeerDisplayMode((PeerDisplayMode)(int)extraTree.getProperty(peerDisplayModeKey, (int)mPeerDisplayMode));
            setLastChatWidth((int)extraTree.getProperty(lastChatWidthKey, (int)mLastChatWidth));
            setLastChatShown(extraTree.getProperty(lastChatShownKey, mLastChatShown));
            setLastSoundboardWidth((int)extraTree.getProperty(lastSoundboardWidthKey, (int)mLastSoundboardWidth));
            setLastSoundboardShown(extraTree.getProperty(lastSoundboardShownKey, mLastSoundboardShown));
            {
                const ScopedLock lock (mCurrentUsernameLock);
                mCurrentUsername = extraTree.getProperty(lastUsernameKey, mCurrentUsername);
                mRoomServerAddress = extraTree.getProperty(roomServerAddressKey, mRoomServerAddress);
            }
            mLangOverrideCode = extraTree.getProperty(langOverrideCodeKey, mLangOverrideCode);
            mUiScaleFactor = jlimit(0.75f, 2.0f, (float) extraTree.getProperty(uiScaleFactorKey, (double) mUiScaleFactor));
            mUseUniversalFont = extraTree.getProperty(useUnivFontKey, mUseUniversalFont);
            setChatFontSizeOffset((int) extraTree.getProperty(chatFontSizeOffsetKey, (int)mChatFontSizeOffset));
            setChatUseFixedWidthFont(extraTree.getProperty(chatUseFixedWidthFontKey, mChatUseFixedWidthFont));;

            setLastPluginBounds(juce::Rectangle<int>(0, 0, extraTree.getProperty(lastWindowWidthKey, (int)mPluginWindowWidth),
                                                     extraTree.getProperty(lastWindowHeightKey, (int)mPluginWindowHeight)));

            setAutoresizeBufferDropRateThreshold(extraTree.getProperty(autoresizeDropRateThreshKey, (float)mAutoresizeDropRateThresh));

            setReconnectAfterServerLoss(extraTree.getProperty(reconnectServerLossKey, mReconnectAfterServerLoss.get()));

            
            ValueTree videoinfo = extraTree.getChildWithName(videoLinkInfoKey);
            if (videoinfo.isValid()) {
                mVideoLinkInfo.setFromValueTree(videoinfo);
            }
        }

        if (includeInputGroups) {
            ValueTree inputChannelGroupsTree = mState.state.getChildWithName(inputChannelGroupsStateKey);
            if (inputChannelGroupsTree.isValid()) {
                
                mInputChannelGroupCount = inputChannelGroupsTree.getProperty(numChanGroupsKey, (int)mInputChannelGroupCount);
                
                int i = 0;
                for (auto channelGroupTree : inputChannelGroupsTree) {
                    if (!channelGroupTree.isValid()) continue;
                    if (i >= MAX_CHANGROUPS) break;
                    
                    mInputChannelGroups[i].params.setFromValueTree(channelGroupTree);
                    
                    ++i;
                }
                
            }
        }

        ValueTree extraChannelGroupsTree = mState.state.getChildWithName(extraChannelGroupsStateKey);
        if (extraChannelGroupsTree.isValid()) {
            
            for (auto channelGroupTree : extraChannelGroupsTree) {
                if (!channelGroupTree.isValid()) continue;
                
                auto cid = channelGroupTree.getProperty("chgID");

                ChannelGroupParams params;
                params.setFromValueTree(channelGroupTree);

                if (cid == "filepb") {
                    params.numChannels = mPlaybackChannels.load();
                    mFilePlaybackChannelGroup.params = params;
                    mFilePlaybackChannelGroup.commitAllParams();
                    mRecFilePlaybackChannelGroup.params = params;
                    mRecFilePlaybackChannelGroup.commitAllParams();
                }
                else if (cid == "met") {
                    mMetChannelGroup.params = params;
                    mMetChannelGroup.commitAllParams();
                    mRecMetChannelGroup.params = params;
                    mRecMetChannelGroup.commitAllParams();
                } else if (cid == "soundboard") {
                    soundboardChannelProcessor->setChannelGroupParams(params);
                }
            }
        }

        
        if (includecache) {
            loadPeerCacheFromState();
        }
        
        // don't recover the metronome enable state, always default it to off
        mState.getParameter(paramMetEnabled)->setValueNotifyingHost(0.0f);

        // don't recover the recv mute either (actually recover it after all)
        //mState.getParameter(paramMainRecvMute)->setValueNotifyingHost(0.0f);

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
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); !mm || mm->isThisTheMessageThread())
        resetPersistentStateTracking();
}

void SonobusAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    setStateInformationWithOptions(data, sizeInBytes, true, true);
}


bool SonobusAudioProcessor::saveCurrentAsDefaultPluginSettings()
{
    MemoryBlock data;
    // as xml, with no cache, and no channel group stuff
    getStateInformationWithOptions(data, false, false, true);
    File defFile = getSupportDir().getChildFile("PluginDefault.xml");
    
    return defFile.replaceWithData (data.getData(), data.getSize());
}

bool SonobusAudioProcessor::loadDefaultPluginSettings()
{
    File defFile = getSupportDir().getChildFile("PluginDefault.xml");
    MemoryBlock data;
    if (defFile.loadFileAsData (data)) {
        // no cache, no channel group, xml
        setStateInformationWithOptions (data.getData(), (int) data.getSize(), false, false, true);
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
    item.setProperty(peerLastUsedTimeKey, lastUsedTimeMs, nullptr);
    if (!receiveInsertSlots.empty()) {
        const auto xml = roomeffectpresets::slotsToXmlString(receiveInsertSlots, "ReceiveInsert");
        if (xml.isNotEmpty())
            item.setProperty(peerReceiveInsertKey, xml, nullptr);
    }

    return item;
}

void SonobusAudioProcessor::PeerStateCache::setFromValueTree(const ValueTree & item)
{    
    name = item.getProperty(peerNameKey, name);
    netbuf = item.getProperty(peerNetbufKey, netbuf);
    netbufauto = item.getProperty(peerNetbufAutoKey, netbufauto);
    sendFormat = item.getProperty(peerSendFormatKey, sendFormat);
    numChanGroups = std::max(0, std::min((int) (MAX_CHANGROUPS-1), (int)item.getProperty(numChanGroupsKey, numChanGroups)));

    mainGain = item.getProperty(peerLevelKey, mainGain);
    orderPriority = item.getProperty(peerOrderPriorityKey, orderPriority);

    // backwards compat
    channelGroupParams[0].pan[0] = item.getProperty(peerMonoPanKey, channelGroupParams[0].pan[0]);
    channelGroupParams[0].panStereo[0] = item.getProperty(peerPan1Key, channelGroupParams[0].panStereo[0]);
    channelGroupParams[0].panStereo[1] = item.getProperty(peerPan2Key, channelGroupParams[0].panStereo[1]);
    channelGroupParams[0].panStereoHalfWidth = (channelGroupParams[0].panStereo[1] - channelGroupParams[0].panStereo[0]) * 0.5f;

    ValueTree compressorTree = item.getChildWithName(compressorStateKey);
    if (compressorTree.isValid()) {
        channelGroupParams[0].compressorParams.setFromValueTree(compressorTree);
    }
    // end backwards compat

    // new state
    ValueTree channelGroupsTree = item.getChildWithName(channelGroupsStateKey);
    if (channelGroupsTree.isValid()) {

        int i = 0;
        for (auto channelGroupTree : channelGroupsTree) {
            if (!channelGroupTree.isValid()) continue;
            if (i >= MAX_CHANGROUPS) break;

            channelGroupParams[i].setFromValueTree(channelGroupTree);
            ++i;
        }
    }

    // multistate
    numMultiChanGroups = std::max(0, std::min((int) (MAX_CHANGROUPS-1), (int)item.getProperty(numMultiChanGroupsKey, numMultiChanGroups)));
    modifiedChanGroups = item.getProperty(modifiedChanGroupsKey, modifiedChanGroups);

    ValueTree channelGroupsMultiTree = item.getChildWithName(channelGroupsMultiStateKey);
    if (!channelGroupsMultiTree.isValid())
        channelGroupsMultiTree = item.getChildWithName(channelGroupsStateKey);
    if (channelGroupsMultiTree.isValid()) {

        int i = 0;
        for (auto channelGroupTree : channelGroupsMultiTree) {
            if (!channelGroupTree.isValid()) continue;
            if (i >= MAX_CHANGROUPS) break;

            channelGroupMultiParams[i].setFromValueTree(channelGroupTree);
            ++i;
        }
    }

    sharedReverbTapMode = (int)item.getProperty(peerSharedReverbTapModeKey, sharedReverbTapMode);
    lastUsedTimeMs = (int64)item.getProperty(peerLastUsedTimeKey, lastUsedTimeMs);
    receiveInsertSlots.clear();
    const String insertXml = item.getProperty(peerReceiveInsertKey, String()).toString();
    if (insertXml.isNotEmpty())
        receiveInsertSlots = roomeffectpresets::slotsFromXmlString(insertXml);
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
        roomeffectpresets::evictLeastRecentlyUsed(mPeerStateCacheMap, 64,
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
        for (auto & info : mPeerStateCacheMap)
            cacheTrees.push_back(info.second.getValueTree());
    }
    for (auto & tree : cacheTrees)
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

bool SonobusAudioProcessor::isAddressBlocked(const String & ipaddr) const
{
    auto blocklist = mGlobalState.getChildWithName(blockedAddressesKey);
    if (!blocklist.isValid()) return false;
    
    for (const auto & child : blocklist) {
        auto prop = child.getProperty(addressValueKey);
        if (prop.isString() && ipaddr == prop.toString()) {
            // is blocked
            return true;
        }
    }
    
    return false;
}

void SonobusAudioProcessor::addBlockedAddress(const String & ipaddr)
{
    auto blocklist = mGlobalState.getOrCreateChildWithName(blockedAddressesKey, nullptr);
    
    auto newchild = ValueTree(addressKey);
    newchild.setProperty(addressValueKey, ipaddr, nullptr);
    
    for (const auto & child : blocklist) {
        auto prop = child.getProperty(addressValueKey);
        if (prop.isString() && ipaddr == prop.toString()) {
            // already exists
            return;
        }
    }
    
    blocklist.appendChild(newchild, nullptr);
    
    storeGlobalState();
}

void SonobusAudioProcessor::removeBlockedAddress(const String & ipaddr)
{
    auto blocklist = mGlobalState.getOrCreateChildWithName(blockedAddressesKey, nullptr);

    if (blocklist.isValid()) {
        bool gotit = false;
        for (const auto & child : blocklist) {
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
        for (const auto & child : blocklist) {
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


bool SonobusAudioProcessor::startRecordingToFile(const URL & recordLocationUrl, const String & filename, URL & mainreturl, uint32 recordOptions, RecordFileFormat fileformat)
{
    if (!recordingThread) {
        recordingThread = std::make_unique<TimeSliceThread>("Recording Thread");
        recordingThread->startThread();        
    }
    
    stopRecordingToFile();

    bool ret = false;
    
    // Now create a WAV writer object that writes to our output stream...
    //WavAudioFormat audioFormat;
    std::unique_ptr<AudioFormat> audioFormat;
    std::unique_ptr<AudioFormat> wavAudioFormat;

    int qualindex = 0;
    
    int bitsPerSample = mDefaultRecordingBitsPerSample;

    if (getSampleRate() <= 0)
    {
        return false;
    }
    
    // just put a bogus directory in it, we'll be using only the filename part
    File usefile = File::getCurrentWorkingDirectory().getChildFile(filename);
    String mimetype;
    
    if (fileformat == FileFormatDefault) {
        fileformat = mDefaultRecordingFormat;
    }
    
    if (recordOptions == RecordDefaultOptions) {
        recordOptions = mDefaultRecordingOptions;
    }

    totalRecordingChannels = getMainBusNumOutputChannels();
    if (totalRecordingChannels == 0) {
        totalRecordingChannels = 2;
    }

    if (fileformat == FileFormatFLAC && totalRecordingChannels > 8) {
        // flac doesn't support > 8 channels
        fileformat = FileFormatWAV;
    }

    if (fileformat == FileFormatFLAC || (fileformat == FileFormatAuto && usefile.getFileExtension().toLowerCase() == ".flac")) {
        audioFormat = std::make_unique<FlacAudioFormat>();
        usefile = usefile.withFileExtension(".flac");
        mimetype = "audio/flac" ;
    }
    else if (fileformat == FileFormatWAV || (fileformat == FileFormatAuto && usefile.getFileExtension().toLowerCase() == ".wav")) {
        audioFormat = std::make_unique<WavAudioFormat>();
        usefile = usefile.withFileExtension(".wav");
        mimetype = "audio/wav" ;
    }
    else if (fileformat == FileFormatOGG || (fileformat == FileFormatAuto && usefile.getFileExtension().toLowerCase() == ".ogg")) {
        audioFormat = std::make_unique<OggVorbisAudioFormat>();
        qualindex = 8; // 256k
        usefile = usefile.withFileExtension(".ogg");
        mimetype = "audio/ogg" ;
    }
    else {
        mLastError = TRANS("Could not find format for filename");
        DBG(mLastError);
        return false;
    }

    bool userwriting = false;

    
#if JUCE_ANDROID

    auto makeStream = [this,mimetype](const URL & parent, String & name, URL & returl) {
        auto parentTree = AndroidDocument::fromDocument(parent);
        if (!parentTree.hasValue() && parent.isLocalFile()) {
            parentTree = AndroidDocument::fromFile(parent.getLocalFile());
        }
        if (parentTree.hasValue()) {
            auto fileurl = parent.getChildURL(name);
            //auto doc = AndroidDocument::fromDocument(fileurl);
            auto bname = File::getCurrentWorkingDirectory().getChildFile(name).getFileNameWithoutExtension();
            auto doc = parentTree.createChildDocumentWithTypeAndName(mimetype, bname);
            if (!doc.hasValue()) {
                // fall back to file ops
                DBG("creating fallback file stream");

                if (fileurl.isLocalFile()) {
                    auto file = fileurl.getLocalFile().getNonexistentSibling();
                    name = file.getFileName();
                    returl = URL(file);
                    return std::unique_ptr<OutputStream> (file.createOutputStream());
                }
            }
            else {
                // TODO, prevent creating existing filename
                DBG("creating doc stream: " << doc.getUrl().toString(false));
                returl = doc.getUrl();
                return doc.createOutputStream();
            }
        }
        return std::unique_ptr<OutputStream>();
    };

    auto deleteExisting = [this,mimetype](const URL & parent, String name) {
        auto childurl = parent.getChildURL(name);
        auto doc = AndroidDocument::fromDocument(childurl);
        
        if (doc.hasValue()) {
            DBG("deleting doc: " << doc.getUrl().toString(false));
            return doc.deleteDocument();
        }
        else if (childurl.isLocalFile()) {
            return childurl.getLocalFile().deleteFile();
        }

        return false;
    };

    auto makeReturnUrl = [this,mimetype](const URL & parent, String name) {
        auto childurl = parent.getChildURL(name);
        return childurl;
    };
    
    
    auto makeChildDirUrl = [this](const URL & parent, String name) {
        auto parentTree = AndroidDocument::fromDocument(parent);
        if (!parentTree.hasValue() && parent.isLocalFile()) {
            parentTree = AndroidDocument::fromFile(parent.getLocalFile());
        }
        if (parentTree.hasValue()) {
            auto childDir = parentTree.createChildDirectory(name);
            // TODO, create unique name
            if (childDir.hasValue()) {
                DBG("Created child dir: " << childDir.getUrl().toString(false));
                return childDir.getUrl();
            }
        }
        else {
            auto recdirurl = parent.getChildURL(name);
            if (recdirurl.isLocalFile()) {
                File recdir = recdirurl.getLocalFile().getNonexistentSibling();
                if (recdir.createDirectory()) {
                    DBG("Created child dir as file: " << name);
                    return URL(recdir);
                }
            }
        }
            
        return URL();
    };

    
#else
    
    auto makeStream = [this](const URL & parent, String & name, URL & returl) {
        URL fileurl = parent.getChildURL(name);
        if (fileurl.isLocalFile()) {
            auto file = fileurl.getLocalFile().getNonexistentSibling();
            name = file.getFileName();
            returl = URL(file);
            return std::unique_ptr<OutputStream> (file.createOutputStream());
        }
        return std::unique_ptr<OutputStream>();
    };

    auto deleteExisting = [this](const URL & parent, String name) {
        URL fileurl = parent.getChildURL(name);
        if (fileurl.isLocalFile()) {
            return fileurl.getLocalFile().deleteFile();
        }
        return false;
    };

    auto makeReturnUrl = [this](const URL & parent, String name) {
        return parent.getChildURL(name);
    };
    
    
    auto makeChildDirUrl = [this](const URL & parent, String name) {
        auto recdirurl = parent.getChildURL(name);
        if (recdirurl.isLocalFile()) {
            File recdir = recdirurl.getLocalFile().getNonexistentSibling();
            if (recdir.createDirectory()) {
                return URL(recdir);
            }
        }
            
        return URL();
    };

#endif
    
    
    
    if (recordOptions == RecordMix) {

        // Create an OutputStream to write to our destination file...
        deleteExisting(recordLocationUrl, usefile.getFileName());
        
        String filename = usefile.getFileName();
        URL returl;
        
        if (auto fileStream = makeStream(recordLocationUrl, filename, returl))
        {
            if (auto writer = audioFormat->createWriterFor (fileStream.get(), getSampleRate(), totalRecordingChannels, bitsPerSample, {}, qualindex))
            {
                fileStream.release(); // (passes responsibility for deleting the stream to the writer object that is now using it)
                
                // Now we'll create one of these helper objects which will act as a FIFO buffer, and will
                // write the data to disk on our background thread.
                threadedMixWriter.reset (new AudioFormatWriter::ThreadedWriter (writer, *recordingThread, 32768));
                
                DBG("Started recording only mix file " << returl.toString(false));

                mainreturl = returl;
                ret = true;
            } else {
                mLastError.clear();
                mLastError << TRANS("Error creating writer for ") << returl.toString(false);
                DBG(mLastError);
            }
        } else {
            auto returl = makeReturnUrl(recordLocationUrl, filename);
            mLastError.clear();
            mLastError << TRANS("Error creating output file: ") << returl.toString(false);
            DBG(mLastError);
        }
        
    }
    else {
        // make directory from the filename
        auto recdir = makeChildDirUrl(recordLocationUrl, usefile.getFileNameWithoutExtension());
        
        if (recdir.isEmpty()) {
            mLastError.clear();
            mLastError << TRANS("Error creating directory for recording: ") << makeReturnUrl(recordLocationUrl, usefile.getFileNameWithoutExtension()).toString(false);
            DBG(mLastError);
            return false;
        }

        // create writers for all appropriate things

        if (recordOptions & RecordMixMinusSelf) {
            String filename = usefile.getFileNameWithoutExtension() + "-MIXMINUS" + usefile.getFileExtension();
            filename = File::createLegalFileName(filename);
            
            URL returl;
            
            if (auto fileStream = makeStream(recdir, filename, returl))
            {
                if (auto writer = audioFormat->createWriterFor (fileStream.get(), getSampleRate(), totalRecordingChannels, bitsPerSample, {}, qualindex))
                {
                    fileStream.release(); // (passes responsibility for deleting the stream to the writer object that is now using it)
                    
                    // Now we'll create one of these helper objects which will act as a FIFO buffer, and will
                    // write the data to disk on our background thread.
                    threadedMixMinusWriter.reset (new AudioFormatWriter::ThreadedWriter (writer, *recordingThread, 32768));

                    DBG("Created mix minus output file: " << returl.toString(false));
             
                    mainreturl = returl;
                    ret = true;
                } else {
                    DBG("Error creating mix minus writer for " << returl.toString(false));
                }
            } else {
                DBG("Error creating mix minus output file: " << makeReturnUrl(recdir, filename).toString(false));
            }
        }
        
        if (recordOptions & RecordSelf) {
            mSelfRecordChannels = mActiveInputChannels;

            for (int i=0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
                int chans = mInputChannelGroups[i].params.numChannels;
                mSelfRecordChans[i] = chans;
                String inname = mInputChannelGroups[i].params.name;
                String filename = usefile.getFileNameWithoutExtension() + (inname.isEmpty() ? "-SELF" : ("-SELF-" + inname)) + usefile.getFileExtension();
                filename = File::createLegalFileName(filename);
                
                URL returl;

                if (auto fileStream = makeStream(recdir, filename, returl))
                {
                    if (auto writer = audioFormat->createWriterFor (fileStream.get(), getSampleRate(), chans, bitsPerSample, {}, qualindex))
                    {
                        fileStream.release(); // (passes responsibility for deleting the stream to the writer object that is now using it)

                        // Now we'll create one of these helper objects which will act as a FIFO buffer, and will
                        // write the data to disk on our background thread.
                        threadedSelfWriters.add (new AudioFormatWriter::ThreadedWriter (writer, *recordingThread, 32768));

                        DBG("Created self output file: " << returl.toString(false));

                        mainreturl = returl;
                        ret = true;

                    } else {
                        DBG("Error creating self writer for " << returl.toString(false));
                    }
                } else {
                    DBG("Error creating self output file: " << makeReturnUrl(recdir, filename).toString(false));
                }
            }
        }

        if (recordOptions & RecordMix) {
            String filename = usefile.getFileNameWithoutExtension() + "-MIX" + usefile.getFileExtension();
            filename = File::createLegalFileName(filename);
            
            URL returl;

            if (auto fileStream = makeStream(recdir, filename, returl))
            {

                if (auto writer = audioFormat->createWriterFor (fileStream.get(), getSampleRate(), totalRecordingChannels, bitsPerSample, {}, qualindex))
                {
                    fileStream.release(); // (passes responsibility for deleting the stream to the writer object that is now using it)
                    
                    // Now we'll create one of these helper objects which will act as a FIFO buffer, and will
                    // write the data to disk on our background thread.
                    threadedMixWriter.reset (new AudioFormatWriter::ThreadedWriter (writer, *recordingThread, 32768));

                    DBG("Created mix output file: " << returl.toString(false));

                    mainreturl = returl;
                    ret = true;
                } else {
                    DBG("Error creating mix writer for " << returl.toString(false));
                }
            } else {
                DBG("Error creating mix output file: " << makeReturnUrl(recdir, filename).toString(false));
            }
        }

        
       

        
        if (recordOptions & RecordIndividualUsers) {
            const ScopedReadLock sl (mCoreLock);        

            for (auto & remote : mRemotePeers) {

                int numchan = remote->recvChannels;
                if (numchan == 0) {
                    // assume there will be something eventually
                    numchan = 2;
                }
                AudioFormat * useformat = audioFormat.get();
                String fileext = usefile.getFileExtension();

                if (fileformat == FileFormatFLAC && numchan > 8) {
                    if (!wavAudioFormat) {
                        wavAudioFormat = std::make_unique<WavAudioFormat>();
                    }
                    useformat = wavAudioFormat.get();
                    fileext = ".wav";
                }

                String userfilename = usefile.getFileNameWithoutExtension() + "-" + remote->userName + fileext;
                userfilename = File::createLegalFileName(userfilename);

                URL returl;

                if (auto fileStream = makeStream(recdir, userfilename, returl))
                {
                    if (auto writer = useformat->createWriterFor (fileStream.get(), getSampleRate(), numchan, bitsPerSample, {}, qualindex))
                    {
                        fileStream.release(); // (passes responsibility for deleting the stream to the writer object that is now using it)
                        
                        // Now we'll create one of these helper objects which will act as a FIFO buffer, and will
                        // write the data to disk on our background thread.
                        remote->fileWriter = std::make_unique<AudioFormatWriter::ThreadedWriter>(writer, *recordingThread, 32768);

                        DBG("Created user output file: " << returl.toString(false));
                        ret = true;
                        userwriting = true;
                    } else {
                        DBG("Error user writer for " << returl.toString(false));
                    }
                } else {
                    DBG("Error creating user output file: " << makeReturnUrl(recdir, filename).toString(false));
                }
            }
        }
    }
    
    if (ret) {
        // And now, swap over our active writer pointers so that the audio callback will start using it..
        const ScopedLock sl (writerLock);
        mElapsedRecordSamples = 0;
        activeMixWriter = threadedMixWriter.get();
        activeMixMinusWriter = threadedMixMinusWriter.get();

        for (int i=0; i < MAX_CHANGROUPS; ++i) {
            if (i < threadedSelfWriters.size()) {
                activeSelfWriters[i] = threadedSelfWriters.getUnchecked(i);
            }
            else {
                activeSelfWriters[i] = nullptr;
            }
        }

        writingPossible.store(activeMixWriter || threadedSelfWriters.size() || activeMixMinusWriter);

        userWritingPossible.store(userwriting);

        //DBG("Started recording file " << usefile.getFullPathName());
    }

    sendRemotePeerInfoUpdate();

    return ret;
}

bool SonobusAudioProcessor::stopRecordingToFile()
{
    // First, clear this pointer to stop the audio callback from using our writer object..

    OwnedArray<AudioFormatWriter::ThreadedWriter> userwriters;
    userwriters.ensureStorageAllocated(mRemotePeers.size());

    {
        const ScopedReadLock scl (mCoreLock);

        const ScopedLock sl (writerLock);
        activeMixWriter = nullptr;
        activeMixMinusWriter = nullptr;
        for (int i=0; i < MAX_CHANGROUPS; ++i) {
            activeSelfWriters[i] = nullptr;
        }

        writingPossible.store(false);
        userWritingPossible.store(false);

        // transfer ownership of writers to our temporary OwnedArray to be cleared below
        for (auto & remote : mRemotePeers) {
            if (remote->fileWriter) {
                userwriters.add(std::move(remote->fileWriter));
            }
        }

    }
    
    bool didit = false;
    
    if (threadedMixWriter) {
        
        // Now we can delete the writer object. It's done in this order because the deletion could
        // take a little time while remaining data gets flushed to disk, and we can't be blocking
        // the audio callback while this happens.
        threadedMixWriter.reset();
        
        DBG("Stopped recording mix file");
        didit = true;
    }

    if (!threadedSelfWriters.isEmpty()) {
        threadedSelfWriters.clearQuick(true);
        DBG("Stopped recording self file(s)");
        didit = true;
    }

    if (threadedMixMinusWriter) {
        threadedMixMinusWriter.reset();
        
        DBG("Stopped recording mix-minus file");
        didit = true;
    }

    // cleanup any user writers
    if (!userwriters.isEmpty()) {
        userwriters.clear();
        DBG("Stopped recording user files");
        didit = true;
    }

    sendRemotePeerInfoUpdate();

    return didit;
}

bool SonobusAudioProcessor::isRecordingToFile()
{
    return (activeMixWriter.load() != nullptr 
            || threadedSelfWriters.size() > 0
            || activeMixMinusWriter.load() != nullptr 
            || userWritingPossible.load()
            );
}

void SonobusAudioProcessor::clearTransportURL()
{
    // unload the previous file source and delete it..
    mTransportSource.stop();
    {
        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        mPlaybackLoaded = false;
        mPlaybackChannels.store(2, std::memory_order_relaxed);
    }
    mTransportSource.setSource (nullptr);
    mCurrentAudioFileSource.reset();
    mCurrTransportURL = URL();
}

bool SonobusAudioProcessor::loadURLIntoTransport (const URL& audioURL)
{
    if (!mDiskThread.isThreadRunning()) {
        mDiskThread.startThread (Thread::Priority::normal);
    }

    // unload the previous file source and delete it..
    clearTransportURL();
    
    AudioFormatReader* reader = nullptr;
    
#if ! (JUCE_IOS || JUCE_ANDROID)
    if (audioURL.isLocalFile())
    {
        reader = mFormatManager.createReaderFor (audioURL.getLocalFile());
    }
    else
#endif
    {
        if (reader == nullptr) {
#if JUCE_ANDROID
            auto doc = AndroidDocument::fromDocument(audioURL);
            if (!doc.hasValue()) {
                DBG("Fallback to from file for audiourl: " << audioURL.toString(false));
                doc = AndroidDocument::fromFile(audioURL.getLocalFile());
            }

            if (doc.hasValue()) {
                if (doc.getInfo().canRead()) {

                    DBG("Opening Android doc: " << doc.getUrl().toString(false));
                    if (auto istr = doc.createInputStream()) {
                        reader = mFormatManager.createReaderFor (std::move(istr));
                    }
                }
                else {
                    DBG("No permission to read android doc with URL: " << audioURL.toString(false));
                }
            }
#else
            reader = mFormatManager.createReaderFor (audioURL.createInputStream(URL::InputStreamOptions(URL::ParameterHandling::inAddress)));
#endif
        }
    }


    if (reader != nullptr)
    {
        mCurrTransportURL = URL(audioURL);

        mCurrentAudioFileSource.reset (new AudioFormatReaderSource (reader, true));

        const int channels = jmin(MAX_CHANNELS, static_cast<int>(reader->numChannels));

        // ..and plug it into our transport source
        mTransportSource.setSource (mCurrentAudioFileSource.get(),
                                    65536,                   // tells it to buffer this many samples ahead
                                    &mDiskThread,                 // this is the background thread to use for reading-ahead
                                    reader->sampleRate,     // allows for sample rate correction
                                    channels);

        const SpinLock::ScopedLockType bufferLock(mAudioBufferLock);
        mPlaybackChannels.store(channels, std::memory_order_relaxed);
        mFilePlaybackChannelGroup.params.numChannels = channels;
        mFilePlaybackChannelGroup.commitMonitorDelayParams();
        mRecFilePlaybackChannelGroup.params.numChannels = channels;
        mRecFilePlaybackChannelGroup.commitMonitorDelayParams();
        mPlaybackLoaded = reader->lengthInSamples > 0;

        return true;
    }

    return false;
}


#pragma Effects

void SonobusAudioProcessor::setMainReverbEnabled(bool flag)
{    
    mMainReverbEnabled = flag;
    mState.getParameter(paramMainReverbEnabled)->setValueNotifyingHost(flag ? 1.0f : 0.0f);
}

void  SonobusAudioProcessor::setMainReverbDryLevel(float level)
{
    // not used
    mMainReverbParams.dryLevel = jlimit(0.0f, 1.0f, level);
    mMainReverb->setParameters(mMainReverbParams);    
}

float SonobusAudioProcessor::getMainReverbDryLevel() const
{
    // not used
    return mMainReverbParams.dryLevel;
}

void  SonobusAudioProcessor::setMainReverbWetLevel(float level)
{
    mState.getParameter(paramMainReverbLevel)->setValueNotifyingHost(level);

   // mMainReverbParams.wetLevel = jlimit(0.0f, 1.0f, level);
   // mMainReverb->setParameters(mMainReverbParams);
}


void  SonobusAudioProcessor::setMainReverbSize(float value)
{
    //mMainReverbParams.roomSize = jlimit(0.0f, 1.0f, value);
    //mMainReverb->setParameters(mMainReverbParams);    
    mState.getParameter(paramMainReverbSize)->setValueNotifyingHost(value);
}

void  SonobusAudioProcessor::setMainReverbPreDelay(float valuemsec)
{
    mState.getParameter(paramMainReverbPreDelay)->setValueNotifyingHost(mState.getParameter(paramMainReverbPreDelay)->convertTo0to1(valuemsec));
}

void  SonobusAudioProcessor::setInputReverbWetLevel(float level)
{
    mState.getParameter(paramInputReverbLevel)->setValueNotifyingHost(level);
}


void  SonobusAudioProcessor::setInputReverbSize(float value)
{
    mState.getParameter(paramInputReverbSize)->setValueNotifyingHost(value);
}

void  SonobusAudioProcessor::setInputReverbPreDelay(float valuemsec)
{
    mState.getParameter(paramInputReverbPreDelay)->setValueNotifyingHost(mState.getParameter(paramInputReverbPreDelay)->convertTo0to1(valuemsec));
}



void SonobusAudioProcessor::setMainReverbModel(ReverbModel flag) 
{ 
    mMainReverbModel = flag; 
    mState.getParameter(paramMainReverbModel)->setValueNotifyingHost(mState.getParameter(paramMainReverbModel)->convertTo0to1(flag));
}

double SonobusAudioProcessor::getMonitoringDelayTimeFromAvgPeerLatency(float scalar)
{
    double deltimems = 0.0f;
    int cnt = 0;

    for (int i = 0; i < mRemotePeers.size(); ++i) {
        LatencyInfo info;
        if (getRemotePeerLatencyInfo(i, info)) {
            if (info.isreal) {
                deltimems += info.outgoingMs;
                ++cnt;
            }
        }
    }

    if (cnt > 0) {
        deltimems = (deltimems / cnt);
    }

    DBG("Set monitoring delay avg: " << deltimems << " * " << scalar << " = " << deltimems*scalar);

    deltimems *= scalar;

    return deltimems;
    //setMonitoringDelayTimeMs(deltimems);
}



//==============================================================================
// This creates new instances of the plugin..
AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SonobusAudioProcessor();
}
