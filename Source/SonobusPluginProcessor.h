// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell



#pragma once

#include "JuceHeader.h"

#include "aoo/aoo.hpp"
#include "aoo/aoo_net.hpp"

#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>

#include "EffectParams.h"
#include "ChannelGroup.h"

#include "RoomServerAddress.h"
#include "RoomPeerDispatchIndex.h"
#include "RoomPeerReceiveInsert.h"
#include "RoomPeerRoster.h"
#include "RoomSharedReverbHost.h"
#include "RoomSharedReverbSync.h"
#include "RoomSharedAuxBus.h"
#include "RoomEffectPresets.h"
#include "RoomInputMute.h"
#include "RoomInputGain.h"
#include "RoomInputDynamics.h"
#include "RoomStreamMix.h"
#include "RoomSessionMode.h"
#include "RoomTitle.h"
#include "RoomLoudnessMeter.h"
#include "RoomReconnectState.h"
#include "RoomSafetyGuard.h"
#include "RoomVcaGroup.h"
#include "RoomMultitrackRecorder.h"
#include "RoomLockState.h"
#include "RoomMixSnapshot.h"
#include "RoomBackingTrackPlayer.h"
#include "RoomBackingPlaylist.h"
#include "RoomPersistentState.h"
#include "RoomEndpointTable.h"
#include "RoomTapTempo.h"
#include "Metronome.h"

#define MAX_PEERS 32
#define MAX_CHANGROUPS 64
#define DEFAULT_SERVER_PORT RoomServerAddress::defaultPort


struct AooServerConnectionInfo
{
    AooServerConnectionInfo() {}

    static constexpr int maxNicknameLength = 64;
    static constexpr int maxRoomNameLength = 128;

    ValueTree getValueTree() const;
    void setFromValueTree(const ValueTree & val);

    String userName;
    String userPassword;
    String groupName;
    String groupPassword;
    bool   groupIsPublic = false;
    String serverHost;
    int    serverPort = DEFAULT_SERVER_PORT;
    String roomTitle;

    int64 timestamp = 0; // milliseconds since 1970
};

struct AooPublicGroupInfo
{
    AooPublicGroupInfo() {}

    String groupName;
    int    activeCount = 0;

    int64 timestamp = 0; // milliseconds since 1970
};


struct SBChatEvent
{
    enum EventType {
        SelfType=0,
        UserType,
        SystemType
    };

    SBChatEvent() {};
    SBChatEvent(EventType type_, const String & group_,  const String & from_, const String &targets_, const String & tags_, const String & mesg_) :
    type(type_), group(group_), from(from_), targets(targets_), tags(tags_), message(mesg_)
    {}

    EventType type = UserType;
    String group;
    String from;
    String targets;
    String tags;
    String message;
};

// chat message storage, thread-safe
typedef Array<SBChatEvent, CriticalSection> SBChatEventList;



inline bool operator==(const AooServerConnectionInfo& lhs, const AooServerConnectionInfo& rhs) {
    // compare all except timestamp
     return (lhs.userName == rhs.userName
             && lhs.userPassword == rhs.userPassword
             && lhs.groupName == rhs.groupName
             && lhs.groupPassword == rhs.groupPassword
             && lhs.serverHost == rhs.serverHost
             && lhs.serverPort == rhs.serverPort
             );
}

inline bool operator!=(const AooServerConnectionInfo& lhs, const AooServerConnectionInfo& rhs){ return !(lhs == rhs); }

inline bool operator<(const AooServerConnectionInfo& lhs, const AooServerConnectionInfo& rhs)
{
    // default sorting most recent first
    return (lhs.timestamp > rhs.timestamp);
}


namespace roompeerreceive { class Insert; }

//==============================================================================
/**
*/
class SonobusAudioProcessor : public AudioProcessor, public AudioProcessorValueTreeState::Listener, private Timer
{
public:
    //==============================================================================
    SonobusAudioProcessor();
    ~SonobusAudioProcessor();

    enum AutoNetBufferMode {
        AutoNetBufferModeOff = 0,
        AutoNetBufferModeAutoIncreaseOnly,
        AutoNetBufferModeAutoFull,
        AutoNetBufferModeInitAuto
    };

    enum AudioCodecFormatCodec { CodecPCM = 0, CodecOpus };

    // treated as bitmask options
    enum RecordFileOptions {
        RecordDefaultOptions = 0,
        RecordMix = 1,
        RecordSelf = 2,
        RecordMixMinusSelf = 4,
        RecordIndividualUsers = 8,
        RecordSharedAux1 = 16,
        RecordSharedAux2 = 32
    };

    enum RecordFileFormat {
        FileFormatDefault = 0,
        FileFormatAuto,
        FileFormatFLAC,
        FileFormatWAV,
        FileFormatOGG
    };

    enum PeerDisplayMode {
        PeerDisplayModeFull = 0,
        PeerDisplayModeMinimal
    };

    struct AudioCodecFormatInfo {
        AudioCodecFormatInfo() {}
        AudioCodecFormatInfo(int bitdepth_) : codec(CodecPCM), bitdepth(bitdepth_), min_preferred_blocksize(16)  { computeName(); }
        AudioCodecFormatInfo(int bitrate_, int complexity_, int signaltype, int minblocksize=120) :  codec(CodecOpus), bitrate(bitrate_), complexity(complexity_), signal_type(signaltype), min_preferred_blocksize(minblocksize) { computeName(); }
        void computeName();
        bool hasBassDropoutRisk() const
        {
            return codec == CodecOpus ? bitrate < 96000 : bitdepth == 4;
        }

        String name;
        AudioCodecFormatCodec codec;
        // PCM options
        int bitdepth = 2; // bytes
        // opus options
        int bitrate = 0;
        int complexity = 0;
        int signal_type = 0;
        int min_preferred_blocksize = 120;
    };

    struct LatInfo {
        String sourceName;
        String destName;
        float latencyMs = 0.0f; // one way latency from source->dest in ms
    };

    int32 getCurrSamplesPerBlock() const { return currSamplesPerBlock; }
    // SonoRoom: audio thread heartbeat and safety telemetry
    std::int64_t getLastProcessBlockMs() const noexcept { return mLastProcessBlockMs.load(std::memory_order_relaxed); }
    std::uint64_t getSafetyNonFiniteCount() const noexcept { return mSafetyNonFiniteCount.load(std::memory_order_relaxed); }
    std::uint64_t getSafetySoftClipCount() const noexcept
    {
        return mSafetySoftClipCount.load(std::memory_order_relaxed);
    }

    static BusesProperties getDefaultLayout();

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

   #ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
   #endif

    void processBlock (AudioBuffer<float>&, MidiBuffer&) override;

    //==============================================================================
    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    //==============================================================================
    const String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    //==============================================================================
    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const String getProgramName (int index) override;
    void changeProgramName (int index, const String& newName) override;

    //bool canAddBus    (bool isInput) const override   { return (! isInput && getBusCount (false) < 10); }
    //bool canRemoveBus (bool isInput) const override   { return (! isInput && getBusCount (false) > 1); }

    //==============================================================================
    void getStateInformation (MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;


    void parameterChanged (const String &parameterID, float newValue) override;

    using PersistentStateDirtyLayer = roompersistentstate::DirtyLayer;
    using SlotSnapshotListPtr = std::shared_ptr<const std::vector<roomeffectpresets::SlotSnapshot>>;
    using SlotSnapshotPtr = std::shared_ptr<const roomeffectpresets::SlotSnapshot>;

    struct PersistentStateSnapshot {
        struct Data;
        std::shared_ptr<const Data> data;

        bool isValid() const noexcept { return data != nullptr; }
        ValueTree materializeValueTree() const;
        String
        toXmlString(const XmlElement::TextFormat& format = XmlElement::TextFormat().singleLine().withoutHeader()) const;
    };

    PersistentStateSnapshot capturePersistentStateSnapshot(bool includecache = true, bool includeInputGroups = true,
                                                           bool forceLivePluginCapture = false);
    void getStateInformationWithOptions(MemoryBlock& destData, bool includecache = true, bool includeInputGroups = true,
                                        bool xmlformat = false, bool forceLivePluginCapture = true);
    void setStateInformationWithOptions (const void* data, int sizeInBytes, bool includecache=true, bool includeInputGroups = true, bool xmlformat=false, bool allowAutoReconnect=true);

    bool saveCurrentAsDefaultPluginSettings();
    void resetDefaultPluginSettings();
    bool loadDefaultPluginSettings();

    AudioProcessorValueTreeState& getValueTreeState();

    static String paramInGain;
    static String paramInMonitorMonoPan;
    static String paramInMonitorPan1;
    static String paramInMonitorPan2;
    static String paramDry;
    static String paramWet;
    static String paramSendChannels;
    static String paramBufferTime;
    static String paramDefaultAutoNetbuf;
    static String paramDefaultNetbufMs;
    static String paramDefaultSendQual;
    static String paramMainSendMute;
    static String paramMainRecvMute;
    static String paramMetEnabled;
    static String paramMetGain;
    static String paramMetTempo;
    static String paramMetTimeSig;
    static String paramMetSound;
    static String paramMetSubdivision;
    static String paramSendMetAudio;
    static String paramMetMuted;
    static String paramMetSendToStream;
    static String paramMetIsRecorded;
    static String paramBackingTrackGain;
    static String paramBackingTrackSendGain;
    static String paramBackingTrackMuted;
    static String paramBackingTrackSendToRoom;
    static String paramBackingTrackSendToStream;
    static String paramDynamicResampling;
    static String paramMainInMute;
    static String paramMainMonitorSolo;
    static String paramAutoReconnectLast;
    static String paramDefaultPeerLevel;
    static String paramSyncMetToHost;

    struct EndpointState;
    struct RemoteSink;
    struct RemoteSource;
    struct RemotePeer;

    int32_t handleSourceEvents(const aoo_event ** events, int32_t n, int32_t sourceId);
    int32_t handleSinkEvents(const aoo_event ** events, int32_t n, int32_t sinkId);
    int32_t handleServerEvents(const aoo_event ** events, int32_t n);
    int32_t handleClientEvents(const aoo_event ** events, int32_t n);

    // server stuff
    void startAooServer();
    void stopAooServer();
    void setAooServerEnabled(bool enabled);
    bool isAooServerEnabled() const noexcept { return mAooServerEnabled.load(std::memory_order_acquire); }
    bool isAooServerRunning() const;

    // client stuff

    // if value is 0, the system will choose any available UDP port (default)
    void setUseSpecificUdpPort(int port);
    int getUseSpecificUdpPort() const { return mUseSpecificUdpPort; }

    bool connectToServer(const String & host, int port, const String & username, const String & passwd="");
    bool connectAndJoinRoom(const AooServerConnectionInfo & info);
    bool isConnectedToServer() const;
    bool isRetryingServerConnection() const { return mRecoveringFromServerLoss.get(); }
    bool disconnectFromServer();
    bool getActiveRoomConnectionInfo(AooServerConnectionInfo& out) const;
    bool beginInPlaceRoomRebuild(const AooServerConnectionInfo& info);
    void cancelInPlaceRoomRebuild();
    bool isInPlaceRoomRebuildActive() const noexcept { return mInPlaceRoomRebuildActive.load(std::memory_order_acquire); }
    double getElapsedConnectedTime() const { return mSessionConnectionStamp > 0 ? (Time::getMillisecondCounterHiRes() - mSessionConnectionStamp) * 1e-3 : 0.0; }

    void setAutoconnectToGroupPeers(bool flag);
    bool getAutoconnectToGroupPeers() const { return mAutoconnectGroupPeers; }

    bool joinServerGroup(const String & group, const String & groupsecret = "", bool isPublic=false);
    bool leaveServerGroup(const String & group);
    String getCurrentJoinedGroup() const ;
    bool isSharedReverbAvailable() const;
    bool isSharedReverbHosting() const { return sharedReverbHosting.load(std::memory_order_acquire); }
    bool isSharedReverbActive() const { return isSharedReverbHosting() || getSharedReverbHost().isNotEmpty(); }
    String getSharedReverbHost() const;
    void requestSharedReverb(bool enable);
    bool setSharedReverbPlugin(std::unique_ptr<AudioPluginInstance> plugin, const MemoryBlock* savedState = nullptr);
    void clearSharedReverbPlugin();
    void restoreSharedReverbSnapshotAsync(const std::optional<roomeffectpresets::SlotSnapshot>& snapshot);
    AudioPluginInstance* getSharedReverbPlugin() const { return sharedReverbHostPlugin.getForEditorOnMessageThread(); }
    bool hasSharedReverbPlugin() const;
    String getSharedReverbPluginName() const;
    String getSharedReverbPluginIdentifier() const;
    int getSharedReverbLatencySamples() const;
    bool isSharedReverbPluginRestoring() const { return sharedReverbRestoring.load(); }
    void showSharedReverbPluginEditor(const std::function<std::unique_ptr<DocumentWindow>(AudioPluginInstance&)>& create);
    void closeSharedReverbPluginEditor() { sharedReverbPluginEditor.reset(); }
    void setSharedReverbSendMuted(bool muted);
    bool isSharedReverbSendMuted() const { return sharedReverbSendMuted.get(); }
    void setSharedReverbBypassed(bool bypassed);
    bool isSharedReverbBypassed() const { return sharedReverbBypassed.get(); }
    void setSharedReverbHearEnabled(bool enabled) { sharedReverbHearEnabled = enabled; markPersistentStateDirty(); }
    bool isSharedReverbHearEnabled() const { return sharedReverbHearEnabled.get(); }
    void setSharedReverbWetOnlyConfirmed(bool confirmed) { sharedReverbWetOnly = confirmed; markPersistentStateDirty(); }
    bool isSharedReverbWetOnlyConfirmed() const { return sharedReverbWetOnly.get(); }
    void setSharedReverbPreFader(bool preFader) { sharedReverbPreFader = preFader; markPersistentStateDirty(); }
    bool isSharedReverbPreFader() const { return sharedReverbPreFader.get(); }
    foleys::LevelMeterSource& getSharedReverbHostMeterSource() { return sharedReverbHostMeter; }
    foleys::LevelMeterSource& getSharedReverbSendMeterSource() { return sharedReverbSendMeter; }
    foleys::LevelMeterSource& getSharedReverbReturnMeterSource() { return sharedReverbReturnMeter; }
    Atomic<float> sharedReverbLevel { 0.5f };
    Atomic<bool> sharedReverbHearEnabled { true };

    // SonoRoom P4-2: Aux 2 (Shared Delay / Glue Bus) controls.
    std::weak_ptr<roompeerreceive::Insert> getSharedAux2Insert() const { return mSharedAux2Rack; }
    void setSharedAux2ReturnGain(float g)
    {
        sharedAux2ReturnGain.store(roomsharedaux::clampReturnGain(g), std::memory_order_release);
        markPersistentStateDirty();
    }
    float getSharedAux2ReturnGain() const noexcept { return sharedAux2ReturnGain.load(std::memory_order_acquire); }
    void setSharedAux2Muted(bool m)
    {
        sharedAux2Muted.store(m, std::memory_order_release);
        markPersistentStateDirty();
    }
    bool isSharedAux2Muted() const noexcept { return sharedAux2Muted.load(std::memory_order_acquire); }
    void setSharedAux2Soloed(bool s)
    {
        sharedAux2Soloed.store(s, std::memory_order_release);
        markPersistentStateDirty();
    }
    bool isSharedAux2Soloed() const noexcept { return sharedAux2Soloed.load(std::memory_order_acquire); }
    void setSharedAux2Bypassed(bool b)
    {
        sharedAux2Bypassed.store(b, std::memory_order_release);
        markPersistentStateDirty();
    }
    bool isSharedAux2Bypassed() const noexcept { return sharedAux2Bypassed.load(std::memory_order_acquire); }
    void setSharedAux2ToMonitor(bool e)
    {
        sharedAux2ToMonitor.store(e, std::memory_order_release);
        markPersistentStateDirty();
    }
    bool isSharedAux2ToMonitor() const noexcept { return sharedAux2ToMonitor.load(std::memory_order_acquire); }
    void setSharedAux2ToStream(bool e)
    {
        sharedAux2ToStream.store(e, std::memory_order_release);
        markPersistentStateDirty();
    }
    bool isSharedAux2ToStream() const noexcept { return sharedAux2ToStream.load(std::memory_order_acquire); }
    void setSelfSharedAux2SendGain(float g)
    {
        selfSharedAux2SendGain.store(roomsharedaux::clampSendGain(g), std::memory_order_release);
        markPersistentStateDirty();
    }
    float getSelfSharedAux2SendGain() const noexcept { return selfSharedAux2SendGain.load(std::memory_order_acquire); }
    void setSharedAux2Name(const String& rawName)
    {
        const auto clean = roomsharedaux::sanitizeLabel(rawName.toStdString(), roomsharedaux::kDefaultAux2Label);
        {
            std::lock_guard<std::mutex> guard(sharedAux2MetaMutex);
            sharedAux2Name = String(clean);
        }
        markPersistentStateDirty();
    }
    String getSharedAux2Name() const
    {
        std::lock_guard<std::mutex> guard(sharedAux2MetaMutex);
        return sharedAux2Name;
    }
    void getSharedAux2Peaks(float& left, float& right) const noexcept
    {
        left = sharedAux2PeakL.exchange(0.0f, std::memory_order_relaxed);
        right = sharedAux2PeakR.exchange(0.0f, std::memory_order_relaxed);
    }
    float getSharedAux2IntegratedLufs() const { return sharedAux2LoudnessMeter.getIntegratedLufs(); }
    void resetSharedAux2Loudness() { sharedAux2LoudnessMeter.requestReset(); }
    foleys::LevelMeterSource& getSharedAux2ReturnMeterSource() { return sharedAux2ReturnMeter; }
    void restoreSharedAux2InsertIfReady(bool forceReplace = false);
    bool setWatchPublicGroups(bool flag);
    bool getWatchPublicGroups() const { return mWatchPublicGroups; }
    bool hasPublicGroupSnapshot() const { return mPublicGroupSnapshotReady.load(); }

    int getPublicGroupInfos(Array<AooPublicGroupInfo> & retarray);

    static constexpr int maxRecentServerConnectionInfos = 20;
    static constexpr int64 recentServerConnectionMaxAgeMs = 7LL * 24LL * 60LL * 60LL * 1000LL;

    void addRecentServerConnectionInfo(const AooServerConnectionInfo & cinfo);
    void removeRecentServerConnectionInfo(int index);
    int getRecentServerConnectionInfos(Array<AooServerConnectionInfo> & retarray);
    void clearRecentServerConnectionInfos();
    void pruneExpiredRecentServerConnectionInfos();

    bool setCurrentUsername(const String & name);
    String getCurrentUsername() const
    {
        const ScopedLock lock (mCurrentUsernameLock);
        return mCurrentUsername;
    }
    void setRoomServerAddress(const String& address)
    {
        const ScopedLock lock (mCurrentUsernameLock);
        mRoomServerAddress = address;
    }
    String getRoomServerAddress() const
    {
        const ScopedLock lock (mCurrentUsernameLock);
        return mRoomServerAddress;
    }

    // peer stuff

    EndpointState* findRawEndpoint(const struct sockaddr* rawaddr, int64_t relayId = 0);
    EndpointState* findOrAddEndpoint(const String& host, int port, int64_t relayId = 0);
    EndpointState* findOrAddRawEndpoint(void* rawaddr, int64_t relayId = 0);

    int getUdpLocalPort() const { return mUdpLocalPort; }
    IPAddress getLocalIPAddress() const { return mLocalIPAddress; }

    int getSendChannels() const { return mSendChannels.get(); }

    int connectRemotePeer(const String & host, int port, const String & username = "", const String & groupname = "",  bool reciprocate=true);
    bool disconnectRemotePeer(const String & host, int port, int32_t sourceId);
    bool disconnectRemotePeer(int index);
    bool removeRemotePeer(int index, bool sendblock=false);
    bool reconnectRemotePeer(int index);

    // SonoRoom: manual peer transport override (Auto / Direct / Relay)
    int32_t getRemotePeerTransportMode(int index) const;
    bool setRemotePeerTransportMode(int index, int32_t mode);
    bool isRemotePeerRelayAvailable(int index) const;
    bool isRemotePeerTransportModeFailed(int index) const;

    bool removeAllRemotePeers();

    int getNumberRemotePeers() const;

    void setRemotePeerLevelGain(int index, float levelgain);
    float getRemotePeerLevelGain(int index) const;

    void setRemotePeerChannelGain(int index, int changroup, float levelgain);
    float getRemotePeerChannelGain(int index, int changroup) const;

    void setRemotePeerChannelPan(int index, int changroup, int chan, float pan, bool preserveStereoWidth = false);
    float getRemotePeerChannelPan(int index, int changroup, int chan) const;

    void setRemotePeerChannelMuted(int index, int changroup, bool muted);
    bool getRemotePeerChannelMuted(int index, int changroup) const;

    void setRemotePeerChannelSoloed(int index, int changroup, bool soloed);
    bool getRemotePeerChannelSoloed(int index, int changroup) const;

    void setRemotePeerPolarityInvert(int index, int changroup, bool invert);
    bool getRemotePeerPolarityInvert(int index, int changroup);


    bool isRemotePeerUserInGroup(const String & name) const;

    void setRemotePeerUserName(int index, const String & name);
    String getRemotePeerUserName(int index) const;
    bool getRemotePeerRelayed(int index) const;
    String getRemotePeerDisplayName(int index) const;
    std::weak_ptr<roompeerreceive::Insert> getRemotePeerReceiveInsert(int index, String& displayName) const;
    struct MixerPeer
    {
        std::weak_ptr<roompeerreceive::Insert> insert;
        String name;
        float gain, pan, peak;
        bool canPan, muted, soloed;
        bool reverbPreFader = false;
        bool reverbPreFaderOverridden = false;
        float peakR = 0.0f;
        int numChannels = 0;
        float integratedLufs = -std::numeric_limits<float>::infinity();
        int vcaGroup = roomvca::kUnassigned;
        float sharedAux2SendGain = 0.0f;
    };
    enum class MixerControl { gain, pan, mute, solo, reverbPreFader, vcaGroup, sharedAux2Send };
    std::vector<MixerPeer> getMixerPeers() const;
    void forEachMixerPeerPeak(const std::function<void(const std::weak_ptr<roompeerreceive::Insert>&, float peakL,
                                                       float peakR, int numChannels)>& fn) const;
    void setMixerPeerControl(const std::weak_ptr<roompeerreceive::Insert>& target, MixerControl control, double value);
    void resetMixerPeerLoudness(const std::weak_ptr<roompeerreceive::Insert>& target);

    // SonoRoom: persist the self stream-output insert chain & shared reverb across restarts.
    std::function<void()> onPersistentStateChanged;
    void markPersistentStateDirty(PersistentStateDirtyLayer layer = PersistentStateDirtyLayer::Params);
    void notifyPersistentStateChanged() { markPersistentStateDirty(PersistentStateDirtyLayer::Params); }
    void notifyPluginStateChanged() { markPersistentStateDirty(PersistentStateDirtyLayer::Plugins); }
    PersistentStateDirtyLayer getPersistentStateDirtyLayers() const noexcept { return persistentDirtyTracker.peek(); }
    bool hasPendingPluginStateDirty() const noexcept { return persistentDirtyTracker.hasPluginsDirty(); }
    uint64_t getPersistentStateRevision() const noexcept { return persistentDirtyTracker.revision(); }
    bool pollPersistentStateDirty();
    void resetPersistentStateTracking();

    // SonoRoom: dedicated self stream-output insert chain & mixer controls.
    // This chain processes our own send (mic/file/met) signal so the stream
    // output (OBS virtual device) can carry an effected voice that is
    // independent from what remote peers hear.
    std::weak_ptr<roompeerreceive::Insert> getSelfStreamInsert() { return selfStreamInsert; }
    // SonoRoom: Master track insert chain (stereo Main Out, pre-fader).
    std::weak_ptr<roompeerreceive::Insert> getMasterInsert() { return masterInsert; }
    float getSelfStreamGain() const { return selfStreamGain.load(std::memory_order_acquire); }
    void setSelfStreamGain(float v) { selfStreamGain.store(juce::jlimit(0.0f, 2.0f, v), std::memory_order_release); markPersistentStateDirty(); }
    float getSelfStreamPan() const { return selfStreamPan.load(std::memory_order_acquire); }
    void setSelfStreamPan(float v) { selfStreamPan.store(juce::jlimit(-1.0f, 1.0f, v), std::memory_order_release); markPersistentStateDirty(); }
    bool getSelfStreamMuted() const { return selfStreamMuted.load(std::memory_order_acquire); }
    void setSelfStreamMuted(bool v) { selfStreamMuted.store(v, std::memory_order_release); markPersistentStateDirty(); }
    bool getSelfStreamAudition() const { return selfStreamAudition.load(std::memory_order_acquire); }
    void setSelfStreamAudition(bool v) { selfStreamAudition.store(v, std::memory_order_release); markPersistentStateDirty(); }
    void getSelfStreamPeaks(float& left, float& right) const
    {
        left  = selfStreamPeakL.exchange(0.0f, std::memory_order_relaxed);
        right = selfStreamPeakR.exchange(0.0f, std::memory_order_relaxed);
    }
    float getSelfStreamIntegratedLufs() const { return selfStreamLoudnessMeter.getIntegratedLufs(); }
    void resetSelfStreamLoudness() { selfStreamLoudnessMeter.requestReset(); }
    void beginStreamOutputBlock(bool externalConsumerActive = false) noexcept
    {
        streamMixReady.reset();
        externalStreamConsumerActive.store(externalConsumerActive, std::memory_order_release);
    }
    bool isExternalStreamConsumerActive() const noexcept
    {
        return externalStreamConsumerActive.load(std::memory_order_acquire);
    }

    // SonoRoom: master bus insert chains, configurable soft limiter, and telemetry.
    enum class MasterInsertTarget : int { StreamMix = 0, LocalOutput = 1 };

    std::shared_ptr<roompeerreceive::Insert> getMasterPreInsert() const { return masterInsert; }
    std::shared_ptr<roompeerreceive::Insert> getMasterPostInsert() const { return masterPostInsert; }
    void notifyMasterInsertStateChanged();

    bool isMasterLimiterEnabled() const { return masterLimiterEnabled.load(std::memory_order_acquire); }
    void setMasterLimiterEnabled(bool enabled)
    {
        masterLimiterEnabled.store(enabled, std::memory_order_release);
        notifyPersistentStateChanged();
    }
    float getMasterLimiterThresholdDb() const { return masterLimiterThresholdDb.load(std::memory_order_acquire); }
    void setMasterLimiterThresholdDb(float db)
    {
        const auto clamped = RoomSafetyGuard::SoftLimiter::clampParams(
            { isMasterLimiterEnabled(), db, getMasterLimiterCeilingDb() });
        masterLimiterThresholdDb.store(clamped.thresholdDb, std::memory_order_release);
        masterLimiterCeilingDb.store(clamped.ceilingDb, std::memory_order_release);
        notifyPersistentStateChanged();
    }
    float getMasterLimiterCeilingDb() const { return masterLimiterCeilingDb.load(std::memory_order_acquire); }
    void setMasterLimiterCeilingDb(float db)
    {
        const auto clamped = RoomSafetyGuard::SoftLimiter::clampParams(
            { isMasterLimiterEnabled(), getMasterLimiterThresholdDb(), db });
        masterLimiterThresholdDb.store(clamped.thresholdDb, std::memory_order_release);
        masterLimiterCeilingDb.store(clamped.ceilingDb, std::memory_order_release);
        notifyPersistentStateChanged();
    }
    RoomSafetyGuard::SoftLimiterParams getMasterLimiterParams() const
    {
        return RoomSafetyGuard::SoftLimiter::clampParams(
            { isMasterLimiterEnabled(), getMasterLimiterThresholdDb(), getMasterLimiterCeilingDb() });
    }
    MasterInsertTarget getMasterInsertTarget() const
    {
        return masterInsertTarget.load(std::memory_order_acquire) == static_cast<int>(MasterInsertTarget::LocalOutput)
            ? MasterInsertTarget::LocalOutput : MasterInsertTarget::StreamMix;
    }
    void setMasterInsertTarget(MasterInsertTarget target)
    {
        masterInsertTarget.store(static_cast<int>(target), std::memory_order_release);
        notifyPersistentStateChanged();
    }
    bool isMasterMonitorStreamMixEnabled() const { return masterMonitorStreamMix.load(std::memory_order_acquire); }
    void setMasterMonitorStreamMixEnabled(bool enabled)
    {
        masterMonitorStreamMix.store(enabled, std::memory_order_release);
        notifyPersistentStateChanged();
    }

    // SonoRoom: P4-1 VCA group faders (A/B/C/D) — lock-free & RT-safe.
    float getVcaGroupGain(int groupIndex) const noexcept { return vcaBank.getGain(groupIndex); }
    void setVcaGroupGain(int groupIndex, float linearGain)
    {
        vcaBank.setGain(groupIndex, linearGain);
        notifyPersistentStateChanged();
    }
    bool isVcaGroupMuted(int groupIndex) const noexcept { return vcaBank.isMuted(groupIndex); }
    void setVcaGroupMuted(int groupIndex, bool muted)
    {
        vcaBank.setMuted(groupIndex, muted);
        notifyPersistentStateChanged();
    }
    int getSelfStreamVcaGroup() const noexcept { return selfStreamVcaGroup.load(std::memory_order_acquire); }
    void setSelfStreamVcaGroup(int groupIndex)
    {
        selfStreamVcaGroup.store(roomvca::clampGroupIndex(groupIndex), std::memory_order_release);
        notifyPersistentStateChanged();
    }

    // SonoRoom: P4-1 Independent Cue Mix (personal headphone monitor trim independent of stream mix).
    bool isCueMixModeEnabled() const noexcept { return cueMixModeEnabled.load(std::memory_order_acquire); }
    void setCueMixModeEnabled(bool enabled)
    {
        cueMixModeEnabled.store(enabled, std::memory_order_release);
        notifyPersistentStateChanged();
    }
    float getCueMasterOffsetGain() const noexcept { return cueMasterOffsetGain.load(std::memory_order_acquire); }
    void setCueMasterOffsetGain(float gain)
    {
        cueMasterOffsetGain.store(juce::jlimit(0.0f, 2.0f, gain), std::memory_order_release);
        notifyPersistentStateChanged();
    }
    float getMasterPrePeakDb() const { return masterPrePeakDb.load(std::memory_order_acquire); }
    float getMasterGainReductionDb() const { return masterGainReductionDb.load(std::memory_order_acquire); }
    bool getMasterClipLatched() const { return masterClipLatched.load(std::memory_order_acquire); }
    void resetMasterClipLatched() { masterClipLatched.store(false, std::memory_order_release); }
    bool isMasterLimiterEngaged() const { return getMasterGainReductionDb() > 0.05f; }

    template <typename Consume>
    bool consumeStreamMix(int numSamples, Consume&& consume) noexcept
    {
        const SpinLock::ScopedTryLockType lock(mAudioBufferLock);
        if (!lock.isLocked() || !streamMixReady.take(numSamples))
            return false;
        consume(streamMixBuffer.getArrayOfWritePointers());
        return true;
    }
    bool isRemotePeerAwaitingRoomRoster(int index) const;
    bool isRemotePeerRetrying(int index) const;


    int getRemotePeerChannelGroupCount(int index) const;
    void setRemotePeerChannelGroupCount(int index, int count);

    int getRemotePeerRecvChannelCount(int index) const;

    //int getRemotePeerChannelGroupChannelCount(int index, int changroup) const;
    //void setRemotePeerChannelGroupChannelCount(int index, int changroup, int count);

    void setRemotePeerChannelGroupStartAndCount(int index, int changroup, int start, int count);
    bool getRemotePeerChannelGroupStartAndCount(int index, int changroup, int & retstart, int & retcount);

    void setRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int start, int count);
    bool getRemotePeerChannelGroupDestStartAndCount(int index, int changroup, int & retstart, int & retcount);

    void setRemotePeerChannelGroupSendMainMix(int index, int changroup, bool mainmix);
    bool getRemotePeerChannelGroupSendMainMix(int index, int changroup);

    bool insertRemotePeerChannelGroup(int index, int atgroup, int chstart, int chcount);
    bool removeRemotePeerChannelGroup(int index, int atgroup);

    bool copyRemotePeerChannelGroup(int index, int fromgroup, int togroup);

    String getRemotePeerChannelGroupName(int index, int changroup) const;
    void setRemotePeerChannelGroupName(int index, int changroup, const String & name);


    int getRemotePeerNominalSendChannelCount(int index) const;
    void setRemotePeerNominalSendChannelCount(int index, int numchans);

    int getRemotePeerOverrideSendChannelCount(int index) const;
    void setRemotePeerOverrideSendChannelCount(int index, int numchans);

    int getRemotePeerActualSendChannelCount(int index) const;

    bool getRemotePeerViewExpanded(int index) const;
    void setRemotePeerViewExpanded(int index, bool expanded);

    bool getLayoutFormatChangedForRemotePeer(int index) const;
    void restoreLayoutFormatForRemotePeer(int index);


    void setRemotePeerBufferTime(int index, float bufferMs);
    float getMinimumRemotePeerBufferTime() const;
    void setDeviceLatencyMs(float inputMs, float outputMs)
    {
        deviceInputLatencyMs = inputMs;
        deviceOutputLatencyMs = outputMs;
    }
    float getRemotePeerBufferTime(int index) const;

    void setRemotePeerAutoresizeBufferMode(int index, AutoNetBufferMode flag);
    AutoNetBufferMode getRemotePeerAutoresizeBufferMode(int index, bool & initCompleted) const;

    // acceptable limit for drop rate in dropinstance/second, above which it will adjust the jitter buffer in Auto modes
    void setAutoresizeBufferDropRateThreshold(float);
    float getAutoresizeBufferDropRateThreshold() const { return mAutoresizeDropRateThresh; }


    bool getRemotePeerReceiveBufferFillRatio(int index, float & retratio, float & retstddev) const;

    void setRemotePeerSendActive(int index, bool active);
    bool getRemotePeerSendActive(int index) const;

    void setRemotePeerRecvActive(int index, bool active);
    bool getRemotePeerRecvActive(int index) const;

    void setRemotePeerSendAllow(int index, bool allow);
    bool getRemotePeerSendAllow(int index) const;

    void setRemotePeerRecvAllow(int index, bool allow, bool cached=false);
    bool getRemotePeerRecvAllow(int index, bool cached=false) const;

    void setRemotePeerSoloed(int index, bool soloed);
    bool getRemotePeerSoloed(int index) const;

    int64_t getRemotePeerPacketsReceived(int index) const;
    int64_t getRemotePeerPacketsSent(int index) const;

    int64_t getRemotePeerBytesReceived(int index) const;
    int64_t getRemotePeerBytesSent(int index) const;

    int64_t getRemotePeerPacketsDropped(int index) const;
    int64_t getRemotePeerPacketsResent(int index) const;
    void    resetRemotePeerPacketStats(int index);

    bool getRemotePeerSafetyMuted(int index) const;
    bool getRemotePeerBlockedUs(int index) const;

    struct LatencyInfo
    {
        float pingMs = 0.0f;
        float totalRoundtripMs = 0.0f;
        float outgoingMs = 0.0f;
        float incomingMs = 0.0f;
        float jitterMs = 0.0f;
        bool isreal = false;
        bool estimated = false;
        bool legacy = false;
    };

    bool getRemotePeerLatencyInfo(int index, LatencyInfo& retinfo) const;

    bool isAnyRemotePeerRecording() const;
    bool isRemotePeerRecording(int index) const;

    // input channel group stuff

    void setInputGroupCount(int count);
    int getInputGroupCount() const { return mInputChannelGroupCount; }

    void setInputGroupChannelStartAndCount(int changroup, int start, int count);
    bool getInputGroupChannelStartAndCount(int changroup, int & retstart, int & retcount);

    void setInputGroupChannelDestStartAndCount(int changroup, int start, int count);
    bool getInputGroupChannelDestStartAndCount(int changroup, int & retstart, int & retcount);


    // input monitor delay stuff
    void setInputMonitorDelayParams(int changroup, SonoAudio::DelayParams & params);
    bool getInputMonitorDelayParams(int changroup, SonoAudio::DelayParams & retparams);


    // pushes existing groups around
    bool insertInputChannelGroup(int atgroup, int chstart, int chcount);
    bool removeInputChannelGroup(int atgroup);
    bool moveInputChannelGroupTo(int atgroup, int togroup);

    void setInputGroupName(int changroup, const String & name);
    String getInputGroupName(int changroup);

    void setInputChannelPan(int changroup, int chan, float pan);
    float getInputChannelPan(int changroup, int chan);

    void setInputGroupGain(int changroup, float gain);
    float getInputGroupGain(int changroup);

    void setInputMonitor(int changroup, float mgain);
    float getInputMonitor(int changroup);

    void setInputGroupMuted(int changroup, bool muted);
    bool getInputGroupMuted(int changroup);

    void setInputGroupSoloed(int changroup, bool muted);
    bool getInputGroupSoloed(int changroup);

    void setInputPolarityInvert(int changroup, bool invert);
    bool getInputPolarityInvert(int changroup);

    bool getInputEffectsActive(int changroup) const
    {
        if (changroup < 0 || changroup >= MAX_CHANGROUPS)
            return inputDynamics.isAnyEnabled();
        return mInputChannelGroups[changroup].params.invertPolarity || inputDynamics.isAnyEnabled();
    }

    bool getInputMonitorEffectsActive(int changroup) const
    {
        return mInputChannelGroups[changroup].params.monitorDelayParams.enabled;
    }

    int getNumberAudioCodecFormats() const {  return mAudioFormats.size(); }

    void setDefaultAudioCodecFormat(int formatIndex);
    void applyDefaultSendFormatToPeers();
    int getDefaultAudioCodecFormat() const { return mDefaultAudioFormatIndex; }
    void setAutomaticSafeCodec(bool enabled);

    void setChangingDefaultAudioCodecSetsExisting(bool flag) { mChangingDefaultAudioCodecChangesAll = flag; }
    bool getChangingDefaultAudioCodecSetsExisting() const { return mChangingDefaultAudioCodecChangesAll;}

    void setChangingDefaultRecvAudioCodecSetsExisting(bool flag) { mChangingDefaultRecvAudioCodecChangesAll = flag; }
    bool getChangingDefaultRecvAudioCodecSetsExisting() const { return mChangingDefaultRecvAudioCodecChangesAll;}

    String getAudioCodeFormatName(int formatIndex) const;
    bool getAudioCodeFormatInfo(int formatIndex, AudioCodecFormatInfo & retinfo) const;

    void setDefaultAutoresizeBufferMode(AutoNetBufferMode flag);
    AutoNetBufferMode getDefaultAutoresizeBufferMode() const { return (AutoNetBufferMode) defaultAutoNetbufMode; }

    // SonoRoom: session mode (LowLatency / Chat). Always starts in LowLatency.
    RoomSessionMode::Mode getSessionMode() const noexcept
    {
        return RoomSessionMode::modeFromInt(mSessionMode.load(std::memory_order_relaxed));
    }
    void setSessionMode(RoomSessionMode::Mode mode, bool broadcastToPeers = true);
    uint32_t getSessionModeRevision() const noexcept
    {
        return mSessionModeRevision.load(std::memory_order_relaxed);
    }

    String getRoomTitle() const;
    void setRoomTitle(const String& title, bool broadcastToPeers = true);
    uint32_t getRoomTitleRevision() const noexcept
    {
        return mRoomTitleRevision.load(std::memory_order_acquire);
    }

    // SonoRoom P3-1: Room Lock (host-controlled admission lock).
    bool setRoomLocked(bool locked);
    bool isRoomLocked() const;
    String getRoomLockHost() const;
    bool canToggleRoomLock() const;
    bool allowUserIntoLockedRoom(const String& userName);
    StringArray getRoomLockAllowedUsers() const;

    // SonoRoom P3-1: Member Mix Ratio Snapshots.
    roommixsnapshot::MixSnapshotData captureMixSnapshot(const String& name) const;
    int applyMixSnapshot(const roommixsnapshot::MixSnapshotData& snapshot, bool includeSelfAndBuses = true);
    StringArray listMixSnapshots() const;
    bool saveMixSnapshotToFile(const roommixsnapshot::MixSnapshotData& snapshot);
    bool loadMixSnapshotFromFile(const String& name, roommixsnapshot::MixSnapshotData& outSnapshot) const;
    bool deleteMixSnapshotFile(const String& name);

    bool getAutoReconnectToLast() const { return mAutoReconnectLast.get(); }

    bool getSyncMetToHost() const { return mSyncMetToHost.get(); }

    // SonoRoom: Lock-free single-track backing track player controls
    bool loadBackingTrackFile(const File& file);
    void clearBackingTrack();
    void playBackingTrack() noexcept;
    void pauseBackingTrack() noexcept;
    void stopBackingTrack() noexcept;
    void toggleBackingTrackPlayPause() noexcept;
    void seekBackingTrackSeconds(double seconds) noexcept;
    void seekBackingTrackNormalized(double norm) noexcept;
    void setBackingTrackLooping(bool loop) noexcept;
    bool isBackingTrackLooping() const noexcept;
    bool isBackingTrackPlaying() const noexcept;
    bool hasBackingTrack() const noexcept;
    double getBackingTrackCurrentSeconds() const noexcept;
    double getBackingTrackDurationSeconds() const noexcept;
    double getBackingTrackProgressNormalized() const noexcept;
    String getBackingTrackName() const;
    String getBackingTrackErrorMessage() const;
    String getBackingTrackWildcardFilters() const;
    void getBackingTrackPeaks(float& outLeft, float& outRight) const noexcept;
    float getBackingTrackSendGain() const noexcept { return mBackingTrackSendGain.get(); }
    void setBackingTrackSendGain(float gain);

    // SonoRoom PR4: local backing playlist + stage mini player / drawer support.
    bool loadBackingTrackFileAndPlay(const File& file);
    uint64_t getBackingTrackEosGeneration() const noexcept;
    void setBackingTrackGain(float gain);
    roombacking::BackingPlaylistModel& getBackingPlaylist() noexcept { return mBackingPlaylist; }
    const roombacking::BackingPlaylistModel& getBackingPlaylist() const noexcept { return mBackingPlaylist; }
    void saveBackingPlaylist();
    void addBackingPlaylistFiles(const StringArray& paths);
    void playBackingPlaylistTrack(int index);
    void selectBackingPlaylistTrack(int index);
    void removeBackingPlaylistTrack(int index);
    void moveBackingPlaylistTrack(int fromIndex, int toIndex);
    void moveBackingPlaylistTrackUp(int index);
    void moveBackingPlaylistTrackDown(int index);
    void clearBackingPlaylist();
    void setBackingPlaylistMode(roombacking::BackingPlaybackMode mode);
    void setBackingPlaylistVolume(double volume);

    // misc settings
    bool getSlidersSnapToMousePosition() const { return mSliderSnapToMouse; }
    void setSlidersSnapToMousePosition(bool flag) {  mSliderSnapToMouse = flag; }

    // SonoRoom: Console Mixer UI preferences (persisted in ExtraState).
    int getMixerInsertWellHeight() const { return mixerInsertWellHeight; }
    void setMixerInsertWellHeight(int h)
    {
        h = juce::jlimit(108, 420, h);
        if (h == mixerInsertWellHeight)
            return;
        mixerInsertWellHeight = h;
        notifyPersistentStateChanged();
    }
    bool isMixerInputBayCollapsed() const { return mixerInputBayCollapsed; }
    void setMixerInputBayCollapsed(bool collapsed)
    {
        if (collapsed == mixerInputBayCollapsed)
            return;
        mixerInputBayCollapsed = collapsed;
        notifyPersistentStateChanged();
    }
    int getMixerInputBayWidth() const { return mixerInputBayWidth; }
    void setMixerInputBayWidth(int w)
    {
        w = juce::jlimit(68, 320, w);
        if (w == mixerInputBayWidth)
            return;
        mixerInputBayWidth = w;
        notifyPersistentStateChanged();
    }
    bool isMixerLiveSmoothEnabled() const { return mixerLiveSmoothEnabled; }
    void setMixerLiveSmoothEnabled(bool enabled)
    {
        if (enabled == mixerLiveSmoothEnabled)
            return;
        mixerLiveSmoothEnabled = enabled;
        notifyPersistentStateChanged();
    }
    int getMixerLiveSmoothDurationMs() const { return mixerLiveSmoothDurationMs; }

    // SonoRoom: persistent privacy/Live mode preference (persisted in ExtraState).
    bool isLiveModeEnabled() const { return liveModeEnabled.load(std::memory_order_relaxed); }
    void setLiveModeEnabled(bool enabled)
    {
        if (enabled == liveModeEnabled.load(std::memory_order_relaxed))
            return;
        liveModeEnabled.store(enabled, std::memory_order_relaxed);
        notifyPersistentStateChanged();
    }
    void setMixerLiveSmoothDurationMs(int ms)
    {
        ms = juce::jlimit(250, 5000, ms);
        if (ms == mixerLiveSmoothDurationMs)
            return;
        mixerLiveSmoothDurationMs = ms;
        notifyPersistentStateChanged();
    }
    // SonoRoom: one-time self-avatar coach mark flag (persisted in ExtraState).
    bool isAvatarCoachSeen() const { return avatarCoachSeen; }
    void setAvatarCoachSeen(bool seen)
    {
        if (seen == avatarCoachSeen)
            return;
        avatarCoachSeen = seen;
        notifyPersistentStateChanged();
    }
    bool isMixerMetronomeModuleVisible() const { return mixerMetronomeModuleVisible; }
    void setMixerMetronomeModuleVisible(bool visible)
    {
        if (visible == mixerMetronomeModuleVisible)
            return;
        mixerMetronomeModuleVisible = visible;
        notifyPersistentStateChanged();
    }
    bool isMixerBackingModuleVisible() const { return mixerBackingModuleVisible; }
    void setMixerBackingModuleVisible(bool visible)
    {
        if (visible == mixerBackingModuleVisible)
            return;
        mixerBackingModuleVisible = visible;
        notifyPersistentStateChanged();
    }
    bool isMixerSharedReverbModuleVisible() const
    {
        return mixerSharedReverbModuleExplicit ? mixerSharedReverbModuleVisible : isSharedReverbActive();
    }
    void setMixerSharedReverbModuleVisible(bool visible)
    {
        const bool wasExplicit = mixerSharedReverbModuleExplicit;
        const bool wasEffective = isMixerSharedReverbModuleVisible();
        mixerSharedReverbModuleExplicit = true;
        mixerSharedReverbModuleVisible = visible;
        if (!wasExplicit || wasEffective != visible)
            notifyPersistentStateChanged();
    }
    bool isMixerAux2ModuleVisible() const { return mixerAux2ModuleVisible; }
    void setMixerAux2ModuleVisible(bool visible)
    {
        if (visible == mixerAux2ModuleVisible)
            return;
        mixerAux2ModuleVisible = visible;
        notifyPersistentStateChanged();
    }
    bool isMixerModulesCoachSeen() const { return mixerModulesCoachSeen; }
    void setMixerModulesCoachSeen(bool seen)
    {
        if (seen == mixerModulesCoachSeen)
            return;
        mixerModulesCoachSeen = seen;
        notifyPersistentStateChanged();
    }

    juce::UndoManager& getUndoManager() { return mUndoManager; }

    struct VideoLinkInfo
    {
        ValueTree getValueTree() const;
        void setFromValueTree(const ValueTree & val);

        enum {
            PushAndView = 0,
            PushOnly = 1,
            ViewOnly =2
        };


        bool roomMode = true;
        bool showNames = true;
        bool beDirector = false;
        bool screenShareMode = false;
        bool largeShare = false;
        int pushViewMode = PushAndView;
        String extraParams;
    };

    VideoLinkInfo & getVideoLinkInfo() { return mVideoLinkInfo; }


    // sets and gets the format we send out
    void setRemotePeerAudioCodecFormat(int index, int formatIndex);
    int getRemotePeerAudioCodecFormat(int index) const;

    // gets and requests the format that we are receiving from the remote end
    bool getRemotePeerReceiveAudioCodecFormat(int index, AudioCodecFormatInfo & retinfo) const;
    bool setRequestRemotePeerSendAudioCodecFormat(int index, int formatIndex);
    int getRequestRemotePeerSendAudioCodecFormat(int index) const; // -1 is no preferences

    int getRemotePeerSendPacketsize(int index) const;
    void setRemotePeerSendPacketsize(int index, int psize);

    int getRemotePeerOrderPriority(int index) const;
    void setRemotePeerOrderPriority(int index, int priority);

    // select by index or by peer, or don't specify for all
    void updateRemotePeerUserFormat(int index=-1, RemotePeer * onlypeer=nullptr);

    // SonoRoom: session mode helpers (caller must hold mCoreLock when touching peers)
    void applySessionModeProfileToPeer(RemotePeer* peer, const RoomSessionMode::Profile& profile,
                                       bool enteringChat, bool forceLowLatencyReset, bool reapplySourceFormat);
    void sendSessionModeToPeer(RemotePeer* peer, RoomSessionMode::Mode mode);
    void broadcastSessionMode(RoomSessionMode::Mode mode);
    void sendRoomTitleToPeer(RemotePeer* peer, const String& title);
    void broadcastRoomTitle(const String& title);
    void sendRoomLockToEndpoint(EndpointState* endpoint, bool locked, const String& hostName, uint64_t revision,
                                const String& encodedAllowedUsers, bool rejected);
    void sendRoomLockToPeer(RemotePeer* peer);
    void broadcastRoomLock();
    void resetRoomLock(bool notifyListeners = true);

    // danger
    foleys::LevelMeterSource * getRemotePeerRecvMeterSource(int index);
    foleys::LevelMeterSource * getRemotePeerSendMeterSource(int index);
    float consumeRemotePeerRecvPeak(int index);

    void setRemotePeerConnected(int index, bool active);
    bool getRemotePeerConnected(int index) const;

    bool getRemotePeerAddressInfo(int index, String & rethost, int & retport) const;

    int getActiveSendChannelCount() const { return mActiveSendChannels.get(); }

    // Per-input channel output mute (console mixer). Audio-thread safe.
    int getMixerInputChannelCount() const { return juce::jlimit(0, roominput::maxChannels, getTotalNumInputChannels()); }
    bool isInputChannelMuted(int ch) const { return inputChannelMute.isMuted(ch); }
    void setInputChannelMuted(int ch, bool muted) { inputChannelMute.setMuted(ch, muted); }
    void toggleInputChannelMuted(int ch) { inputChannelMute.toggleMuted(ch); }
    bool isInputChannelOnlyUnmuted(int ch) const { return inputChannelMute.isOnlyUnmuted(ch, getMixerInputChannelCount()); }
    void toggleInputChannelOnly(int ch) { inputChannelMute.toggleOnlyChannel(ch, getMixerInputChannelCount()); }
    void unmuteAllInputChannels() { inputChannelMute.unmuteAll(); }
    bool hasAnyInputChannelMuted() const { return inputChannelMute.anyMuted(getMixerInputChannelCount()); }
    int getActiveUnmutedInputChannelCount() const { return inputChannelMute.countActive(getMixerInputChannelCount()); }

    // Per-input channel gain (single-group binds to group gain; multi-input supports per-channel trim).
    float getInputChannelGain(int ch) const;
    void setInputChannelGain(int ch, float gain);
    void resetAllInputChannelGains();

    // Built-in zero-latency JUCE DSP input dynamics (Noise Gate + Compressor).
    roominput::InputDynamicsParams getInputDynamicsParams() const noexcept { return inputDynamics.getParams(); }
    void setInputDynamicsParams(const roominput::InputDynamicsParams& params);
    void applyInputDynamicsPreset(roominput::InputDynamicsPreset preset);
    bool isInputDynamicsActive() const noexcept { return inputDynamics.isAnyEnabled(); }
    float getInputDynamicsGainReductionDb() const noexcept { return inputDynamics.getGainReductionDb(); }
    static constexpr int getInputDynamicsLatencySamples() noexcept
    {
        return roominput::InputDynamicsProcessor::getLatencySamples();
    }
    juce::String getInputChannelCustomName(int ch) const
    {
        for (int i = 0; i < mInputChannelGroupCount && i < MAX_CHANGROUPS; ++i) {
            const auto& params = mInputChannelGroups[i].params;
            if (params.numChannels == 1 && params.chanStartIndex == ch && params.name.isNotEmpty())
                return params.name;
        }
        return {};
    }

    foleys::LevelMeterSource & getInputMeterSource() { return inputMeterSource; }
    void setMicTestLoopback(bool enabled) { mMicTestLoopback = enabled; }
    bool getMicTestLoopback() const noexcept { return mMicTestLoopback.get(); }
    foleys::LevelMeterSource & getPostInputMeterSource() { return postinputMeterSource; }
    foleys::LevelMeterSource & getSendMeterSource() { return sendMeterSource; }
    foleys::LevelMeterSource & getOutputMeterSource() { return outputMeterSource; }

    foleys::LevelMeterSource & getMetronomeMeterSource() { return metMeterSource; }
    float getMetronomeIntegratedLufs() const { return metLoudnessMeter.getIntegratedLufs(); }
    void resetMetronomeLoudness() { metLoudnessMeter.requestReset(); }
    float getOutputIntegratedLufs() const { return outputLoudnessMeter.getIntegratedLufs(); }
    void resetOutputLoudness() { outputLoudnessMeter.requestReset(); }
    // preFaderSend = true reads the 2ch pre-fader 100% wet send; false reads the 2ch post-fader wet return.
    float getSharedReverbIntegratedLufs(bool preFaderSend) const
    {
        return preFaderSend ? sharedReverbHostLoudnessMeter.getIntegratedLufs()
                            : sharedReverbReturnLoudnessMeter.getIntegratedLufs();
    }
    void resetSharedReverbLoudness(bool preFaderSend)
    {
        if (preFaderSend)
            sharedReverbHostLoudnessMeter.requestReset();
        else
            sharedReverbReturnLoudnessMeter.requestReset();
    }

    bool isAnythingRoutedToPeer(int index) const;

    bool isAnythingSoloed() const { return mAnythingSoloed.get(); }

    // IP block list
    bool isAddressBlocked(const String& ipaddr) const;
    bool isRawAddressBlocked(const struct sockaddr* sa) const;
    void addBlockedAddress(const String & ipaddr);
    void removeBlockedAddress(const String & ipaddr);
    StringArray getAllBlockedAddresses() const;

    class ClientListener {
    public:
        virtual ~ClientListener() {}
        virtual void aooClientConnected(SonobusAudioProcessor *comp, bool success, const String & errmesg, bool reconnecting) {}
        virtual void aooClientDisconnected(SonobusAudioProcessor *comp, bool success, const String & errmesg="") {}
        virtual void aooClientLoginResult(SonobusAudioProcessor *comp, bool success, const String & errmesg="") {}
        virtual void aooClientGroupJoined(SonobusAudioProcessor *comp, bool success, const String & group,  const String & errmesg="") {}
        virtual void aooClientGroupLeft(SonobusAudioProcessor *comp, bool success, const String & group, const String & errmesg="") {}
        virtual void aooClientPublicGroupModified(SonobusAudioProcessor *comp, const String & group, int count, const String & errmesg="") {}
        virtual void aooClientPublicGroupDeleted(SonobusAudioProcessor *comp, const String & group,  const String & errmesg="") {}
        virtual void aooClientPublicGroupWatchReply(SonobusAudioProcessor *comp) {}
        virtual void aooClientPeerPendingJoin(SonobusAudioProcessor *comp, const String & group, const String & user) {}
        virtual void aooClientPeerJoined(SonobusAudioProcessor *comp, const String & group, const String & user) {}
        virtual void aooClientPeerJoinFailed(SonobusAudioProcessor *comp, const String & group, const String & user) {}
        virtual void aooClientPeerJoinBlocked(SonobusAudioProcessor *comp, const String & group, const String & user, const String & address, int port) {}
        virtual void aooClientPeerLeft(SonobusAudioProcessor *comp, const String & group, const String & user) {}
        virtual void aooClientError(SonobusAudioProcessor *comp, const String & errmesg) {}
        virtual void aooClientPeerChangedState(SonobusAudioProcessor *comp, const String & mesg) {}
        virtual void sbChatEventReceived(SonobusAudioProcessor *comp, const SBChatEvent & chatevent) {}
        virtual void peerRequestedLatencyMatch(SonobusAudioProcessor *comp, const String & username, float latency) {}
        virtual void peerBlockedInfoChanged(SonobusAudioProcessor *comp, const String & username, bool blocked) {}
        virtual void peerSuggestedNewGroup(SonobusAudioProcessor *comp, const String & username, const String & newgroup, const String & grouppass, bool isPublic, const StringArray & others) {}
        virtual void roomLockStateChanged(SonobusAudioProcessor* /*comp*/, bool /*locked*/, const String& /*hostName*/)
        {
        }
        virtual void roomLockBlockedJoin(SonobusAudioProcessor* /*comp*/, const String& /*userName*/,
                                         bool /*isLocalBlocked*/)
        {
        }
        virtual void recordingAutoStopped(SonobusAudioProcessor* /*comp*/, int /*stemCount*/,
                                          const juce::File& /*directory*/)
        {
        }
    };

    void addClientListener(ClientListener * l) {
        clientListeners.add(l);
    }
    void removeClientListener(ClientListener* l) { clientListeners.remove(l); }

    void setMetronomeMonitorDelayParams(SonoAudio::DelayParams & params);
    bool getMetronomeMonitorDelayParams(SonoAudio::DelayParams & retparams);
    void setMetronomeChannelDestStartAndCount(int start, int count);
    bool getMetronomeChannelDestStartAndCount(int & retstart, int & retcount);
    void setMetronomePan(float pan);
    float getMetronomePan() const;
    void setMetronomeGain(float gain);
    float getMetronomeGain() const;
    void setMetronomeMonitor(float mgain);
    float getMetronomeMonitor() const;

    bool isMetronomeEnabled() const { return mMetEnabled.get(); }
    double getMetronomeTempo() const { return mMetTempo.get(); }
    bool getMetronomeMuted() const { return mMetMuted.get(); }
    bool getMetronomeSendToStream() const { return mMetSendToStream.get(); }
    int getMetronomeTimeSignatureIndex() const { return mMetTimeSig.get(); }
    int getMetronomeSoundIndex() const { return mMetSound.get(); }
    int getMetronomeSubdivisionIndex() const { return mMetSubdivision.get(); }
    SonoAudio::MetronomeBeatState getMetronomeBeatVisualState() const noexcept;
    std::optional<double> tapMetronomeTempo(double nowMs = Time::getMillisecondCounterHiRes());
    void resetMetronomeTapTempo();
    bool hasRemoteMetronome() const { return mHasRemoteMetronome.load(std::memory_order_relaxed); }
    bool isMetronomeActiveForUser() const { return mMetEnabled.get() || hasRemoteMetronome(); }

    void setLinkMonitoringDelayTimes(bool flag) { mLinkMonitoringDelayTimes = flag; }
    bool getLinkMonitoringDelayTimes() const { return mLinkMonitoringDelayTimes; }

    double getMonitoringDelayTimeFromAvgPeerLatency(float scalar=1.0f);


    // recording stuff, if record options are RecordMixOnly, or RecordSelf  (only) the file refers to the name of the file
    //   otherwise it refers to a directory where the files will be recorded (and also the prefix for the recorded files)
    bool startRecordingToFile(const URL & recordLocation, const String & filename, URL & mainreturl, uint32 recordOptions=RecordDefaultOptions, RecordFileFormat fileformat=FileFormatDefault);
    bool startOneClickRecording();
    bool stopRecordingToFile();
    bool stopRecordingForSessionEnd();
    bool isRecordingToFile() const;
    double getElapsedRecordTime() const;
    juce::File getLastRecordingDirectory() const;
    uint64_t getRecordingDroppedSamples() const;
    int getActiveRecordingStemCount() const;
    String getLastErrorMessage() const { return mLastError; }

    void setDefaultRecordingDirectory(const URL & recdir)  { mDefaultRecordDir = recdir; }
    URL getDefaultRecordingDirectory() const { return mDefaultRecordDir; }

    void setLastBrowseDirectory(String recdir)  { mLastBrowseDir = recdir; }
    String getLastBrowseDirectory() const { return mLastBrowseDir; }

    uint32 getDefaultRecordingOptions() const { return mDefaultRecordingOptions; }
    void setDefaultRecordingOptions(uint32 opts) { mDefaultRecordingOptions = opts; }

    RecordFileFormat getDefaultRecordingFormat() const { return mDefaultRecordingFormat; }
    void setDefaultRecordingFormat(RecordFileFormat fmt) { mDefaultRecordingFormat = fmt; }

    int getDefaultRecordingBitsPerSample() const { return mDefaultRecordingBitsPerSample; }
    void setDefaultRecordingBitsPerSample(int fmt) { mDefaultRecordingBitsPerSample = fmt; }

    bool getSelfRecordingPreFX() const { return mRecordInputPreFX.load(std::memory_order_relaxed); }
    void setSelfRecordingPreFX(bool flag) { mRecordInputPreFX.store(flag, std::memory_order_relaxed); }

    bool getSelfRecordingSilenceWhenMuted() const
    {
        return mRecordInputSilenceWhenMuted.load(std::memory_order_relaxed);
    }
    void setSelfRecordingSilenceWhenMuted(bool flag)
    {
        mRecordInputSilenceWhenMuted.store(flag, std::memory_order_relaxed);
    }

    bool getRecordFinishOpens() const { return mRecordFinishOpens; }
    void setRecordFinishOpens(bool flag) { mRecordFinishOpens = flag; }

    bool getReconnectAfterServerLoss() const { return mReconnectAfterServerLoss.get(); }
    void setReconnectAfterServerLoss(bool flag) { mReconnectAfterServerLoss = flag; }

    bool getAllowDirectBlindInvites() const noexcept
    {
        return mAllowDirectBlindInvites.load(std::memory_order_relaxed);
    }
    void setAllowDirectBlindInvites(bool flag) noexcept
    {
        mAllowDirectBlindInvites.store(flag, std::memory_order_relaxed);
    }

    PeerDisplayMode getPeerDisplayMode() const { return mPeerDisplayMode; }
    void setPeerDisplayMode(PeerDisplayMode mode) { mPeerDisplayMode = mode; }

    // latency match stuff
    void beginLatencyMatchProcedure();
    bool isLatencyMatchProcedureReady();
    void sendLatencyMatchToAll(float latency);
    void getLatencyInfoList(Array<LatInfo> & retlist);
    void commitLatencyMatch(float latency);

    // invite peers to new group stuff
    void suggestNewGroupToPeers(const String & group, const String & groupPass, const StringArray & peernames, bool ispublic=false);

    void sendBlockedInfoMessage(EndpointState *endpoint, bool blocked);

    // chat
    bool sendChatEvent(const SBChatEvent & event);
    void setLastChatWidth(int width) { mLastChatWidth = width;}
    int getLastChatWidth() const { return mLastChatWidth; }
    void setLastChatShown(bool shown) { mLastChatShown = shown; }
    bool getLastChatShown() const { return mLastChatShown; }
    void setChatUseFixedWidthFont(bool shown) { mChatUseFixedWidthFont = shown; }
    bool getChatUseFixedWidthFont() const { return mChatUseFixedWidthFont; }
    void setChatFontSizeOffset(int offset) { mChatFontSizeOffset = offset;}
    int getChatFontSizeOffset() const { return mChatFontSizeOffset; }
    Array<SBChatEvent, CriticalSection> & getAllChatEvents() { return mAllChatEvents; }

    void setLastPluginBounds(juce::Rectangle<int> bounds) { mPluginWindowWidth = bounds.getWidth(); mPluginWindowHeight = bounds.getHeight();}
    juce::Rectangle<int> getLastPluginBounds() const { return juce::Rectangle<int>(0,0,mPluginWindowWidth, mPluginWindowHeight); }

    // support dir path
    File getSupportDir() const { return mSupportDir; }

    // language
    void setLanguageOverrideCode(const String & code) { mLangOverrideCode = code; }
    String getLanguageOverrideCode() const { return mLangOverrideCode; }

    // ui scale factor (persisted, clamped)
    void setUiScaleFactor(float scale) { mUiScaleFactor = jlimit(0.75f, 2.0f, scale); }
    float getUiScaleFactor() const { return mUiScaleFactor; }

private:
    //==============================================================================
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SonobusAudioProcessor)

    struct PeerStateCache
    {
        PeerStateCache();
        ValueTree getValueTree() const;
        void setFromValueTree(const ValueTree & val);

        String name;
        float netbuf = 10.0f;
        int   netbufauto;
        int   sendFormat = 4;

        float mainGain = 1.0f;
        SonoAudio::ChannelGroupParams channelGroupParams[MAX_CHANGROUPS];
        int numChanGroups = 1;
        SonoAudio::ChannelGroupParams channelGroupMultiParams[MAX_CHANGROUPS];
        int numMultiChanGroups = 0;
        bool modifiedChanGroups = false;
        int orderPriority = -1;
        int sharedReverbTapMode = 0;
        float sharedAux2SendGain = 0.0f;
        int vcaGroup = roomvca::kUnassigned;
        int64 lastUsedTimeMs = 0;
        SlotSnapshotListPtr receiveInsertSlots;
    };

    // key is peer name
    typedef std::map<String, PeerStateCache>  PeerStateCacheMap;

    void initializeAoo(int udpPort=0);
    void cleanupAoo();
    void resetAooClientEngine(bool preserveMetronome);
    void configurePeerAooStreams(RemotePeer& peer);

    void doReceiveData();
    void doSendData();
    void handleEvents();

    struct AuthorizedOscPeer {
        String userName;
        String groupName;
        String currentGroup;
    };

    bool resolveAuthorizedOscPeer(EndpointState* endpoint, AuthorizedOscPeer& outPeer, bool requireJoinedGroup = false);
    bool handleOtherMessage(EndpointState* endpoint, const char* msg, int32_t n);
    static bool canHandleUnknownEndpointOscMessage(const char* msg, int32_t n);

    int32_t sendPeerMessage(RemotePeer * peer, const char *msg, int32_t n);

    void handleRemotePeerInfoUpdate(RemotePeer * peer, const juce::var & infodata);
    void sendRemotePeerInfoUpdate(int peerindex = -1, RemotePeer * topeer = nullptr);


    void handlePingEvent(EndpointState * endpoint, uint64_t tt1, uint64_t tt2, uint64_t tt3);

    void sendPingEvent(RemotePeer * peer);

    void updateSafetyMuting(RemotePeer * peer);

    void setupSourceFormat(RemotePeer * peer, aoo::isource * source, bool latencymode=false);
    void applyPeerSourceFormat(RemotePeer* peer);
    bool formatInfoToAooFormat(const AudioCodecFormatInfo & info, int channels, aoo_format_storage & retformat);

    void setupSourceUserFormat(RemotePeer * peer, aoo::isource * source);

    RemotePeer* findRemotePeer(EndpointState* endpoint, int32_t ourId);
    RemotePeer *  findRemotePeerByRemoteSourceId(EndpointState * endpoint, int32_t sourceId);
    RemotePeer *  findRemotePeerByRemoteSinkId(EndpointState * endpoint, int32_t sinkId);
    RemotePeer *  doAddRemotePeerIfNecessary(EndpointState * endpoint, int32_t ourId=AOO_ID_NONE, const String & username={}, const String & groupname={});
    bool doRemoveRemotePeerIfNecessary(EndpointState * endpoint, int32_t ourId);
    void setRemoteSendSink(RemotePeer& peer, EndpointState* endpoint, int32_t id, int32_t flags);
    void detachRemoteReceiveSource(RemotePeer& peer, EndpointState* endpoint, int32_t id);
    bool hasActiveSolo() const;
    void publishAudioPeerRoster();

    void commitInputMonitoringParams(int changroup);

    void updateDynamicResampling();

    void updateRemotePeerSendChannels(int index, RemotePeer * remote);

    void setupSourceFormatsForAll();
    ValueTree getSendUserFormatLayoutTree();

    void applyLayoutFormatToPeer(RemotePeer * remote, const ValueTree & valtree);
    void applySourceSinkFormat(RemotePeer * peer, void * sourceEndpoint, int32_t sourceId, aoo_format_storage & f);
    void resyncReceiveInserts();
    void restoreLayoutFormatForPeer(RemotePeer * remote, bool resetmulti=false);


    int connectRemotePeerRaw(void * sockaddr, const String & username = "", const String & groupname = "",
                             bool reciprocate = true, int64_t relayId = 0);

    int findFormatIndex(AudioCodecFormatCodec codec, int bitrate, int bitdepth) const;

    void ensureBuffers(int samples);
    void ensureBuffersAfterLayoutChange();
    void timerCallback() override;

    void commitCacheForPeer(RemotePeer* peer, bool captureLivePluginState = true);
    bool findAndLoadCacheForPeer(RemotePeer * peer);
    void captureReceiveInsertSnapshot(RemotePeer * peer);
    SlotSnapshotListPtr getPeerReceiveInsertSnapshot(RemotePeer* peer) const;
    std::shared_ptr<AudioPluginFormatManager> getPluginRestoreFormatsFor(const PluginDescription& description);
    void restoreInsertChainAsync(std::weak_ptr<roompeerreceive::Insert> weakInsert,
                                 std::vector<roomeffectpresets::SlotSnapshot> slots,
                                 std::shared_ptr<std::atomic<bool>> alive,
                                 std::shared_ptr<std::atomic<uint64_t>> generation,
                                 std::shared_ptr<std::atomic<bool>> inFlight);
    void restoreSelfStreamInsertIfReady(bool forceReplace = false);
    void captureMasterInsertSnapshots();
    void restoreSavedMasterInsertsIfReady(bool forceReplace = false);
    void clearSharedReverbHostPluginOnMessageThread();
    uint64_t computeInsertFingerprint() const;
    uint64_t computeParamFingerprint() const;
    void capturePersistentInsertSnapshots();

    void loadPeerCacheFromState();
    void storePeerCacheToState();

    void loadGlobalState();
    bool storeGlobalState();

    // Cover the full latency mesh at the peer cap: (MAX_PEERS + 1) sources x MAX_PEERS destinations.
    static constexpr int kMaxLatInfoTotalEntries = (MAX_PEERS + 1) * MAX_PEERS;
    static constexpr int kMaxLatInfoEntriesPerMessage = 256;

    void handleLatInfo(const juce::var& obj, const String& expectedDestName);
    void applyLatInfoEntriesLocked(const juce::var& infolist, const String& expectedDestName, int peerCount);
    juce::var getAllLatInfo();
    float estimateIncomingLatencyMs(const RemotePeer& peer, float bufferTimeMs) const;
    void sendReqLatInfoToAll();

    void moveOldMisplacedFiles();

    bool reconnectToMostRecent();
    bool sendServerConnect(const String & host, int port, const String & username, const String & passwd);
    bool sendServerGroupJoin(const String & group, const String & password, bool isPublic);

    ListenerList<ClientListener> clientListeners;

    AudioSampleBuffer tempBuffer;
    AudioSampleBuffer mixBuffer;
    AudioSampleBuffer workBuffer;
    AudioSampleBuffer inputBuffer;
    AudioSampleBuffer monitorBuffer;
    AudioSampleBuffer sendWorkBuffer;
    AudioSampleBuffer inputPostBuffer;
    AudioSampleBuffer inputPreBuffer;
    AudioSampleBuffer metBuffer;
    AudioSampleBuffer metMixBuffer;
    AudioSampleBuffer metOutBuffer;
    AudioSampleBuffer backingTrackBuffer;
    AudioSampleBuffer backingSendWorkBuffer;
    roombacking::RoomBackingTrackPlayer mBackingTrackPlayer;
    mutable std::atomic<float> mBackingTrackPeakL{0.0f};
    mutable std::atomic<float> mBackingTrackPeakR{0.0f};
    // Message-thread-only backing playlist state (never touched by prepare/processBlock).
    roombacking::BackingPlaylistModel mBackingPlaylist;
    std::string mBackingPlaylistStoragePath;
    uint64_t mLastBackingEosGeneration = 0;
    double mPendingBackingAdvanceAtMs = 0.0;
    int mPendingBackingAdvanceIndex = -1;
    bool mBackingPlaylistInitDone = false;
    AudioSampleBuffer sharedReverbBuffer;
    AudioSampleBuffer sharedAux2BusBuffer;
    std::shared_ptr<roompeerreceive::Insert> mSharedAux2Rack = std::make_shared<roompeerreceive::Insert>();
    std::atomic<float> sharedAux2ReturnGain{1.0f};
    std::atomic<bool> sharedAux2Muted{false};
    std::atomic<bool> sharedAux2Soloed{false};
    std::atomic<bool> sharedAux2Bypassed{false};
    std::atomic<bool> sharedAux2ToMonitor{true};
    std::atomic<bool> sharedAux2ToStream{true};
    std::atomic<float> selfSharedAux2SendGain{0.0f};
    mutable std::mutex sharedAux2MetaMutex;
    String sharedAux2Name{roomsharedaux::kDefaultAux2Label};
    mutable std::atomic<float> sharedAux2PeakL{0.0f};
    mutable std::atomic<float> sharedAux2PeakR{0.0f};
    float mLastSharedAux2ReturnGain = 0.0f;
    foleys::LevelMeterSource sharedAux2ReturnMeter;
    mutable roomloudness::IntegratedLoudnessMeter sharedAux2LoudnessMeter;
    mutable std::mutex sharedAux2SnapshotMutex;
    SlotSnapshotListPtr savedSharedAux2Slots;
    std::shared_ptr<std::atomic<uint64_t>> sharedAux2Generation = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> sharedAux2Restoring = std::make_shared<std::atomic<bool>>(false);
    // SonoRoom: self stream-output chain state. Buffers are pre-allocated in
    // ensureBuffers(); processBlock() never resizes them.
    std::shared_ptr<roompeerreceive::Insert> selfStreamInsert = std::make_shared<roompeerreceive::Insert>();
    std::atomic<float> selfStreamGain { 1.0f };
    std::atomic<float> selfStreamPan { 0.0f };
    std::atomic<bool> selfStreamMuted { false };
    std::atomic<bool> selfStreamAudition { false };
    std::atomic<bool> persistentFingerprintInitialized { false };
    std::atomic<bool> suppressPersistentStateDirty { false };
    roompersistentstate::DirtyTracker persistentDirtyTracker;
    uint64_t lastInsertFingerprint = 0;
    uint64_t lastParamFingerprint = 0;
    int persistentPollCounter = 0;
    mutable std::mutex selfStreamSnapshotMutex;
    SlotSnapshotListPtr savedSelfStreamInsertSlots;
    std::shared_ptr<std::atomic<uint64_t>> selfStreamInsertGeneration = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> selfStreamInsertRestoring = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> pluginRestoreAlive = std::make_shared<std::atomic<bool>>(true);
    mutable std::atomic<float> selfStreamPeakL { 0.0f };
    mutable std::atomic<float> selfStreamPeakR { 0.0f };
    mutable roomloudness::IntegratedLoudnessMeter selfStreamLoudnessMeter;
    juce::AudioBuffer<float> selfStreamWorkBuffer;
    juce::AudioBuffer<float> masterWorkBuffer;
    juce::AudioBuffer<float> streamMixBuffer;
    // SonoRoom: master pre/post insert chains, soft limiter settings, and telemetry.
    std::shared_ptr<roompeerreceive::Insert> masterInsert = std::make_shared<roompeerreceive::Insert>();
    std::shared_ptr<roompeerreceive::Insert> masterPostInsert = std::make_shared<roompeerreceive::Insert>();
    std::atomic<bool> masterLimiterEnabled { true };
    std::atomic<float> masterLimiterThresholdDb { -1.0f };
    std::atomic<float> masterLimiterCeilingDb { -0.2f };
    std::atomic<int> masterInsertTarget { 0 };
    std::atomic<bool> masterMonitorStreamMix { false };
    roomvca::VcaBank vcaBank;
    std::atomic<int> selfStreamVcaGroup{roomvca::kUnassigned};
    std::atomic<bool> cueMixModeEnabled{false};
    std::atomic<float> cueMasterOffsetGain{1.0f};
    mutable std::atomic<float> masterPrePeakDb { -100.0f };
    mutable std::atomic<float> masterGainReductionDb { 0.0f };
    mutable std::atomic<bool> masterClipLatched { false };
    RoomSafetyGuard::SoftLimiter masterStreamSoftLimiter;
    RoomSafetyGuard::SoftLimiter masterLocalSoftLimiter;
    mutable std::mutex masterInsertSnapshotMutex;
    SlotSnapshotListPtr savedMasterPreInsertSlots;
    SlotSnapshotListPtr savedMasterPostInsertSlots;
    std::shared_ptr<std::atomic<uint64_t>> masterInsertGeneration = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> masterInsertRestoring = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<uint64_t>> masterPostInsertGeneration = std::make_shared<std::atomic<uint64_t>>(0);
    std::shared_ptr<std::atomic<bool>> masterPostInsertRestoring = std::make_shared<std::atomic<bool>>(false);
    roomstream::FreshMix streamMixReady;
    std::atomic<bool> externalStreamConsumerActive{false};
    roomstream::StreamDemandTracker mStreamDemandTracker;
    roomsharedreverb::PluginHost sharedReverbHostPlugin;
    std::unique_ptr<DocumentWindow> sharedReverbPluginEditor;
    aoo::isource::pointer sharedReverbSource;
    std::atomic<aoo::isource*> sharedReverbSourceAudio{nullptr};
    std::vector<std::pair<EndpointState*, int32_t>> sharedReverbDestinations;
    roomsharedreverb::DestinationDirtyFlag sharedReverbDestinationsDirty{true};
    String sharedReverbRoom, sharedReverbHost;
    std::atomic<bool> sharedReverbAvailable { false };
    std::atomic<bool> sharedReverbHosting { false };
    std::atomic<bool> sharedReverbHasHost{false};
    bool sharedReverbSourceRunning = false;
    Atomic<bool> sharedReverbSendMuted { false };
    Atomic<bool> sharedReverbBypassed { false };
    Atomic<bool> sharedReverbWetOnly { false };
    Atomic<bool> sharedReverbPreFader { false };
    CriticalSection sharedReverbSavedLock;
    SlotSnapshotPtr savedSharedReverbPlugin;
    std::shared_ptr<AudioPluginFormatManager> sharedReverbFormats;
    std::shared_ptr<std::atomic<bool>> sharedReverbAlive = std::make_shared<std::atomic<bool>>(true);
    std::atomic<bool> sharedReverbRestoring { false };
    std::atomic<uint64_t> sharedReverbGeneration { 0 };
    foleys::LevelMeterSource sharedReverbHostMeter, sharedReverbSendMeter, sharedReverbReturnMeter;
    roomloudness::IntegratedLoudnessMeter sharedReverbHostLoudnessMeter;
    roomloudness::IntegratedLoudnessMeter sharedReverbReturnLoudnessMeter;
    void setSharedReverbStatus(const String& room, const String& host);
    void markSharedReverbDestinationsDirty() noexcept { sharedReverbDestinationsDirty.markDirty(); }
    bool canSendSharedReverbTo(const RemotePeer& peer) const;
    void updatePeerSharedReverbCache(RemotePeer& peer) noexcept;
    void updateSharedReverbDestinations();
    void setupSharedReverbSource(double sampleRate, int blockSize);
    void prepareSharedReverbPlugin(double sampleRate, int blockSize);
    void restoreSavedSharedReverbPluginIfReady();
    AudioSampleBuffer silentBuffer; // only ever has one channel
    SpinLock mAudioBufferLock;
    std::atomic<bool> mBuffersResizeNeeded { false };
    std::atomic<int> mRequestedBufferSamples{0};

    Atomic<float>   mInGain    { 1.0 };
    Atomic<float>   mInMonMonoPan    {   0.0 };
    Atomic<float>   mInMonPan1    {   -1.0 };
    Atomic<float>   mInMonPan2    {   1.0 };
    Atomic<float>   mDry    { 0.0 };
    Atomic<float>   mWet    {   1.0 };
    Atomic<double>   mBufferTime     { 0.001 };
    Atomic<double>   mMaxBufferTime     { 1.0 };
    Atomic<bool>   mMainSendMute    {   false };
    Atomic<bool>   mMainRecvMute    {   false };
    Atomic<bool>   mMainInMute    {   false };
    Atomic<bool>   mMainMonitorSolo    {   false };
    Atomic<bool>   mMetEnabled  { false };
    Atomic<bool>   mSendMet  { false };
    Atomic<bool>   mMetMuted  { false };
    Atomic<bool>   mMetSendToStream  { false };
    std::atomic<bool> mHasRemoteMetronome { false };
    Atomic<int>   mSendChannels  { 1 }; // 0 is match inputs, 1 is 1, etc
    Atomic<float>   mMetGain    { 0.5f };
    Atomic<double>   mMetTempo    { 100.0f };
    Atomic<int> mMetTimeSig{3}; // 4/4 (SonoAudio::Metronome::defaultTimeSignatureIndex)
    Atomic<int> mMetSound{0};   // Classic Click (SonoAudio::Metronome::defaultSoundPresetIndex)
    Atomic<int> mMetSubdivision{0}; // 1x / Off (SonoAudio::Metronome::defaultSubdivisionIndex)
    Atomic<bool> mMetIsRecorded{true};
    Atomic<float> mBackingTrackGain{0.8f};
    Atomic<float> mBackingTrackSendGain{0.8f};
    Atomic<bool> mBackingTrackMuted{false};
    Atomic<bool> mBackingTrackSendToRoom{false};
    Atomic<bool> mBackingTrackSendToStream{false};
    Atomic<bool>   mDynamicResampling  { true }; // SonoRoom: default ON to prevent clock-drift glitches
    Atomic<bool>   mAutoReconnectLast  { false };
    Atomic<float>   mDefUserLevel    { 1.0f };
    Atomic<bool> mSyncMetToHost{false};
    Atomic<bool>   mReconnectAfterServerLoss  { true };
    std::atomic<bool> mAllowDirectBlindInvites{false};

    float mLastInputGain    = 0.0f;
    float mLastDry    = 0.0f;
    float mLastWet    = 0.0f;
    float mLastSelfStreamGain = 1.0f;
    float mLastSelfStreamPanL = 1.0f;
    float mLastSelfStreamPanR = 1.0f;
    float mLastSharedReverbLevel = 0.0f;
    float mLastMetGain = 0.0f;
    float mLastBackingTrackMonitorGain = 0.0f;
    float mLastBackingTrackStreamGain = 0.0f;
    float mLastBackingTrackSendGain = 0.0f;
    float mLastBackingTrackRecGain = 0.0f;
    float mLastInMonMonoPan = 0.0f;
    float mLastInMonPan1 = -1.0f;
    float mLastInMonPan2 = 1.0f;
    bool mLastMetEnabled = false;
    bool mFreshInit = true;

    Atomic<bool>   mAnythingSoloed  { false };


    int defaultAutoNetbufMode = AutoNetBufferModeAutoFull;

    bool mChangingDefaultAudioCodecChangesAll = false;
    bool mChangingDefaultRecvAudioCodecChangesAll = false;

    RangedAudioParameter * mDefaultAutoNetbufModeParam;
    RangedAudioParameter * mTempoParameter;
    std::atomic<float> mPendingHostTempo{0.0f};
    std::atomic<bool> mPendingHostTempoDirty{false};

    int mUseSpecificUdpPort = 0;

    bool mLinkMonitoringDelayTimes = true;

    // acceptable limit for drop rate in dropinstance/second
    // above which it will adjust the jitter buffer in Auto modes
    float mAutoresizeDropRateThresh = 0.5f;

    bool hasInitializedInMonPanners = false;

    int maxBlockSize = 4096;

    int mSinkBlocksize = 1024;
    int mSourceBlocksize = 1024;

    std::atomic<int> currSamplesPerBlock { 256 };
    int lastSamplesPerBlock = 256;

    int blocksizeCounter = -1;
    Atomic<bool> mNeedsSampleSetup  { false };

    float meterRmsWindow = 0.0f;

    int lastInputChannels = 0;
    int lastOutputChannels = 0;

    int mLastChatWidth = 250;
    bool mLastChatShown = false;
    bool mChatUseFixedWidthFont = false;
    int mChatFontSizeOffset = 0;
    // chat message storage, thread-safe
    SBChatEventList mAllChatEvents;

    int mPluginWindowWidth = 800;
    int mPluginWindowHeight = 600;


    Atomic<int> mActiveSendChannels { 0 };

    PeerDisplayMode mPeerDisplayMode = PeerDisplayModeFull;

    PeerStateCacheMap mPeerStateCacheMap;
    mutable CriticalSection mPeerStateCacheLock;
    using RoomPeerKey = std::tuple<String, int, String, String>;
    std::set<RoomPeerKey> mSendDisabledRoomPeers;
    RoomPeerKey getRoomPeerKey(const RemotePeer& peer) const;
    int32_t mNextPeerId = 1;
    RoomReconnectState::RoomRebuildPreserver<std::shared_ptr<roompeerreceive::Insert>> mPreservedPeerRebuildStates;
    String mRebuildSharedReverbRoom;

    // top level meter sources
    foleys::LevelMeterSource inputMeterSource;
    foleys::LevelMeterSource postinputMeterSource;
    foleys::LevelMeterSource sendMeterSource;
    foleys::LevelMeterSource outputMeterSource;
    foleys::LevelMeterSource metMeterSource;
    roomloudness::IntegratedLoudnessMeter metLoudnessMeter;
    roomloudness::IntegratedLoudnessMeter outputLoudnessMeter;

    // Per-input channel output mute, gain, and built-in input dynamics (control + audio thread).
    roominput::ChannelMuteController inputChannelMute;
    roominput::ChannelGainController inputChannelGain;
    roominput::InputDynamicsProcessor inputDynamics;

    // AOO stuff
    aoo::isource::pointer mAooDummySource;

    aoo::net::iserver::pointer mAooServer;
    std::atomic<bool> mAooServerEnabled{false};
    aoo::net::iclient::pointer mAooClient;

    std::unique_ptr<EndpointState> mServerEndpoint;

    bool mAutoconnectGroupPeers = true;
    bool mIsConnectedToServer = false;
    String mCurrentJoinedGroup;
    double mSessionConnectionStamp = 0.0;
    std::atomic<bool> mWatchPublicGroups { false };
    std::atomic<bool> mPublicGroupSnapshotReady { false };
    mutable CriticalSection mCurrentUsernameLock;
    String mCurrentUsername;
    String mRoomServerAddress;

    double mPrevSampleRate = 0.0;

    // we will add sinks for any peer we invite, as part of a RemoteSource

    std::unique_ptr<DatagramSocket> mUdpSocket;
    int mUdpLocalPort;
    IPAddress mLocalIPAddress;

    class SendThread;
    class RecvThread;
    class EventThread;
    class ServerThread;
    class ClientThread;

    CriticalSection  mEndpointsLock;
    ReadWriteLock    mCoreLock;
    mutable CriticalSection  mClientLock;
    CriticalSection  mSourceFormatLock;

    using EndpointKey = roomnet::EndpointKey;
    using EndpointKeyHash = roomnet::EndpointKeyHash;

    std::shared_ptr<EndpointState> findRawEndpointShared(const struct sockaddr* rawaddr, int64_t relayId = 0);
    std::shared_ptr<EndpointState> findEndpointShared(const String& host, int port, int64_t relayId = 0);
    std::shared_ptr<EndpointState> findOrAddRawEndpointShared(const void* rawaddr, int64_t relayId = 0,
                                                              bool isAuthoritative = true);
    std::shared_ptr<EndpointState> findOrAddEndpointShared(const String& host, int port, int64_t relayId = 0,
                                                           bool isAuthoritative = true);
    bool isEndpointProtectedLocked(const EndpointState* ep) const;

    roomnet::BoundedEndpointTable<EndpointState> mEndpointTable;

    struct KnownGroupPeerInfo {
        String groupName;
        String userName;
    };

    OwnedArray<RemotePeer> mRemotePeers;
    roomnet::PeerDispatchIndex<RemotePeer, EndpointState> mPeerDispatchIndex;
    std::unordered_map<EndpointState*, KnownGroupPeerInfo> mKnownGroupPeerEndpoints;
    roomaudio::PeerRoster<RemotePeer> mAudioPeerRoster;

    Array<AooServerConnectionInfo> mRecentConnectionInfos;
    CriticalSection  mRecentsLock;

    AooServerConnectionInfo mPendingReconnectInfo;
    std::atomic<bool> mPendingReconnect { false };
    std::atomic<bool> mCancellingReconnect { false };
    AooServerConnectionInfo mActiveConnectionInfo {};
    AooServerConnectionInfo mJoinedConnectionInfo {};
    Atomic<bool> mRecoveringFromServerLoss { false };
    Atomic<bool> mMicTestLoopback { false };
    Atomic<float> deviceInputLatencyMs { 0.0f };
    Atomic<float> deviceOutputLatencyMs { 0.0f };

    class ServerReconnectTimer : public Timer
    {
    public:
        ServerReconnectTimer(SonobusAudioProcessor & proc) : processor(proc) {
        }

        void timerCallback() override;
        int nextDelayMs = 1000;

        SonobusAudioProcessor & processor;
    };

    ServerReconnectTimer mReconnectTimer;

    CriticalSection  mRemotesLock;

    std::map<String,AooPublicGroupInfo> mPublicGroupInfos;
    CriticalSection  mPublicGroupsLock;

    Array<AudioCodecFormatInfo> mAudioFormats;
    int mDefaultAudioFormatIndex = 5; // Opus 128 kbps/ch
    Atomic<bool> automaticSafeCodec { false };
    // SonoRoom: session mode is runtime-only; never persisted, always starts LowLatency.
    std::atomic<int> mSessionMode { static_cast<int>(RoomSessionMode::Mode::LowLatency) };
    std::atomic<uint32_t> mSessionModeRevision { 0 };
    mutable CriticalSection mRoomTitleLock;
    String mRoomTitle;
    std::atomic<uint32_t> mRoomTitleRevision { 0 };
    mutable CriticalSection mRoomLockMutex;
    roomlock::RoomLockController mRoomLock;
    std::atomic<bool> mInPlaceRoomRebuildActive { false };
    std::atomic<bool> mAutoStopRecordingInProgress{false};
    int getSafeCodecFormat(int formatIndex) const;
    // SonoRoom: RT heartbeat and safety telemetry
    std::atomic<std::int64_t> mLastProcessBlockMs { 0 };
    std::atomic<std::uint64_t> mSafetyNonFiniteCount { 0 };
    std::atomic<std::uint64_t> mSafetySoftClipCount { 0 };

    RangedAudioParameter * mDefaultAudioFormatParam;




    CriticalSection  mLatInfoLock;
    Array<LatInfo> mLatInfoList;


    void initFormats();

    void notifySendThread();
    void notifyEventThread();

    WaitableEvent  mSendWaitable;
    WaitableEvent mEventWaitable;
    Atomic<int>   mNeedSendSentinel  { 0 };


    std::unique_ptr<SendThread> mSendThread;
    std::unique_ptr<RecvThread> mRecvThread;
    std::unique_ptr<EventThread> mEventThread;
    std::unique_ptr<ServerThread> mServerThread;
    std::unique_ptr<ClientThread> mClientThread;


    // Input channelgroups
    SonoAudio::ChannelGroup mInputChannelGroups[MAX_CHANGROUPS];
    int mInputChannelGroupCount = 0;

    // met channel groups
    SonoAudio::ChannelGroup mMetChannelGroup;

    // and a replicant one for recording purposes
    SonoAudio::ChannelGroup mRecMetChannelGroup;

    // recording stuff
    bool registerPeerRecorderStem(uint64_t recorderId, const String& userName, int recvChannels);
    void unregisterPeerRecorderStem(uint64_t recorderId);

    uint32 mDefaultRecordingOptions =
        RecordMix | RecordSelf | RecordIndividualUsers | RecordSharedAux1 | RecordSharedAux2;
    RecordFileFormat mDefaultRecordingFormat = FileFormatWAV;
    int mDefaultRecordingBitsPerSample = 24;
    std::atomic<bool> mRecordInputPreFX{true};
    std::atomic<bool> mRecordInputSilenceWhenMuted{true};
    bool mRecordFinishOpens = true;
    URL mDefaultRecordDir;
    String mLastError;
    int mSelfRecordChannels = 2;
    std::atomic<int> mActiveInputChannels { 2 };
    String mLastBrowseDir;

    int totalRecordingChannels = 2;
    int mSelfRecordChans[MAX_CHANGROUPS]{0};
    std::atomic<uint64_t> mNextPeerRecorderId{1};
    roomrecorder::MultitrackRecorderEngine mRecorderEngine;

    mutable std::mutex mRecordingMetaMutex;
    juce::File mLastRecordingDir;
    URL mActiveRecordDirUrl;
    RecordFileFormat mActiveRecordFormat = FileFormatWAV;
    int mActiveRecordBitsPerSample = 24;
    int mActiveRecordQualityIndex = 0;
    double mActiveRecordSampleRate = 48000.0;
    uint32 mActiveRecordOptions = 0;
    String mActiveRecordExt{".wav"};
    String mActiveRecordMime{"audio/wav"};
    std::unordered_set<std::string> mActiveRecordUsedNames;

    // metronome
    std::unique_ptr<SonoAudio::Metronome> mMetronome;
    roomtaptempo::TapTempoCalculator mTapTempo;
    struct MetronomeSoundUpdater : public AsyncUpdater {
        explicit MetronomeSoundUpdater(SonobusAudioProcessor& p) : owner(p) {}
        void handleAsyncUpdate() override { owner.applyMetronomeSoundPresetNow(); }
        SonobusAudioProcessor& owner;
    };
    MetronomeSoundUpdater mMetSoundUpdater{*this};
    void applyMetronomeSoundPresetNow();
    void applyMetronomeSoundPresetOnMessageThread();

    // Backing playlist helpers (Message Thread only; never called from the audio callback).
    void pollBackingPlaylistOnTimer();
    void startBackingPlaylistTrack(int index, bool play);
    void handleBackingTrackEos();

    // misc
    bool mSliderSnapToMouse = true;
    int mixerInsertWellHeight = 164;
    bool mixerInputBayCollapsed = false;
    int mixerInputBayWidth = 138;
    bool mixerLiveSmoothEnabled = false;
    int mixerLiveSmoothDurationMs = 1500;
    std::atomic<bool> liveModeEnabled{false};
    bool avatarCoachSeen = false;
    bool mixerMetronomeModuleVisible = false;
    bool mixerBackingModuleVisible = false;
    bool mixerSharedReverbModuleVisible = false;
    bool mixerSharedReverbModuleExplicit = false;
    bool mixerAux2ModuleVisible = false;
    bool mixerModulesCoachSeen = false;
    VideoLinkInfo mVideoLinkInfo;

    File mSupportDir;

    // global config
    ValueTree   mGlobalState;

    String mLangOverrideCode;
    float mUiScaleFactor = 1.0f;

    // main state
    AudioProcessorValueTreeState mState;
    UndoManager                  mUndoManager;

    friend struct OscChatSecurityTestAccess;
};


inline bool operator==(const SonobusAudioProcessor::LatInfo& lhs, const SonobusAudioProcessor::LatInfo& rhs) {
    // compare all except timestamp
     return (lhs.sourceName == rhs.sourceName
             && lhs.destName == rhs.destName
             );
}

inline bool operator!=(const SonobusAudioProcessor::LatInfo& lhs, const SonobusAudioProcessor::LatInfo& rhs){ return !(lhs == rhs); }

inline bool operator<(const SonobusAudioProcessor::LatInfo& lhs, const SonobusAudioProcessor::LatInfo& rhs)
{
    // default sorting alpha
    return (lhs.sourceName.compareIgnoreCase(rhs.sourceName) < 0);
}
