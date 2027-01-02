// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#pragma once

#include <JuceHeader.h>

#include "SonobusPluginProcessor.h"
#include "SonoLookAndFeel.h"
#include "RoomPendingPeers.h"
#include "RoomReconnectState.h"
#include "RoomStatusAction.h"
#include "RoomStatusPolicy.h"

class RoomLobbyView;
class SharedReverbWindow;

// Room-level undo/redo commands (SonobusTypes.h is shared with upstream code).
namespace SonoRoomCommandIDs
{
enum : juce::CommandID { Undo = 0x2001, Redo = 0x2002, TogglePiP = 0x2104 };
}

//==============================================================================
/**
    The SonoRoom editor: hosts the Simple Room surface (including native side
    drawers such as RoomLobbyView), the shared-reverb window and the standalone
    app hooks.
*/
class SonobusAudioProcessorEditor : public AudioProcessorEditor,
                                    public MultiTimer,
                                    public AudioProcessorValueTreeState::Listener,
                                    public SonobusAudioProcessor::ClientListener,
                                    public ApplicationCommandTarget,
                                    public AsyncUpdater
{
public:
    SonobusAudioProcessorEditor (SonobusAudioProcessor&);
    ~SonobusAudioProcessorEditor();

    //==============================================================================
    void paint (Graphics&) override;
    void resized() override;
    void timerCallback(int timerid) override;

    void parameterChanged (const String&, float newValue) override;
    void handleAsyncUpdate() override;

    bool keyPressed (const KeyPress & key) override;

    // ApplicationCommandTarget
    void getCommandInfo (CommandID cmdID, ApplicationCommandInfo& info) override;
    void getAllCommands (Array<CommandID>& cmds) override;
    bool perform (const InvocationInfo& info) override;
    ApplicationCommandTarget* getNextCommandTarget() override {
        return findFirstTargetParentComponent();
    }

    // client listener
    void aooClientConnected(SonobusAudioProcessor *comp, bool success, const String & errmesg, bool reconnecting) override;
    void aooClientDisconnected(SonobusAudioProcessor *comp, bool success, const String & errmesg="") override;
    void aooClientLoginResult(SonobusAudioProcessor *comp, bool success, const String & errmesg="") override;
    void aooClientGroupJoined(SonobusAudioProcessor *comp, bool success, const String & group,  const String & errmesg="") override;
    void aooClientGroupLeft(SonobusAudioProcessor *comp, bool success, const String & group, const String & errmesg="") override;
    void aooClientPublicGroupModified(SonobusAudioProcessor *comp, const String & group, int count, const String & errmesg="") override;
    void aooClientPublicGroupDeleted(SonobusAudioProcessor *comp, const String & group,  const String & errmesg="") override;
    void aooClientPublicGroupWatchReply(SonobusAudioProcessor *comp) override;
    void aooClientPeerJoined(SonobusAudioProcessor *comp, const String & group, const String & user) override;
    void aooClientPeerPendingJoin(SonobusAudioProcessor *comp, const String & group, const String & user) override;
    void aooClientPeerJoinFailed(SonobusAudioProcessor *comp, const String & group, const String & user) override;
    void aooClientPeerJoinBlocked(SonobusAudioProcessor *comp, const String & group, const String & user, const String & address, int port) override;
    void aooClientPeerLeft(SonobusAudioProcessor *comp, const String & group, const String & user) override;
    void aooClientError(SonobusAudioProcessor *comp, const String & errmesg) override;
    void aooClientPeerChangedState(SonobusAudioProcessor *comp, const String & mesg) override;
    void sbChatEventReceived(SonobusAudioProcessor* comp, const SBChatEvent& mesg) override;
    void peerBlockedInfoChanged(SonobusAudioProcessor *comp, const String & username, bool blocked) override;
    void roomLockStateChanged(SonobusAudioProcessor* comp, bool locked, const String& hostName) override;
    void roomLockBlockedJoin(SonobusAudioProcessor* comp, const String& userName, bool isLocalBlocked) override;
    void recordingAutoStopped(SonobusAudioProcessor* comp, int stemCount, const juce::File& directory) override;

    // standalone app hooks
    std::function<AudioDeviceManager*()> getAudioDeviceManager;
    std::function<void()> showStandaloneAudioSettings;
    // Creates a fresh AudioDeviceSelectorComponent for embedding into the room
    // surface's side drawer (standalone only).
    std::function<std::unique_ptr<Component>()> createStandaloneAudioSettingsComponent;
    std::function<bool()> isInterAppAudioConnected;
    std::function<Image(int)> getIAAHostIcon;
    std::function<void()> switchToHostApplication;
    std::function<Value*()> getShouldOverrideSampleRateValue;
    std::function<Value*()> getShouldCheckForNewVersionValue;
    std::function<Value*()> getAllowBluetoothInputValue;
    std::function<StringArray*()> getRecentSetupFiles;
    std::function<String*()> getLastRecentsFolder;
    std::function<void()> saveSettingsIfNeeded;
    std::function<void(bool enabled, int width, int height)> setStandalonePiPMode;

    void handleURL(const String & urlstr, const String & usernameOverride = {});
    void connectWithInfo(const AooServerConnectionInfo& info, bool allowEmptyGroup = false, bool copyInfoOnly = false);

    // if returns true signifies go ahead and quit now, otherwise we'll handle it
    bool requestedQuit();

    bool loadSettingsFromFile(const File & file);
    bool saveSettingsToFile(const File & file);

    bool setupLocalisation(const String & overrideLang = {});

    // Applies a language override immediately (without restarting):
    // persists the override code, swaps the active LocalisedStrings mappings,
    // updates the look and feel fonts, and re-renders the room surface.
    void applyLanguageLive(const String & langCode);

    // Applies a UI scale factor immediately and persists it.
    void applyUiScaleLive(float scale);

    void updateUseKeybindings();
    void refreshSimpleRoomHomeData();

    // Test hooks for the stage-first / advanced mixer state machine.
    bool isRoomMixerExpandedForTest() const;
    bool setRoomMixerExpandedForTest(bool expanded);
    bool handleRoomEscapeForTest();

private:
    SonobusAudioProcessor& processor;

    // keep the look and feel declared before the widgets that use it
    SonoLookAndFeel sonoLookAndFeel;

    void updateState(bool rebuildInputChannels = true);
    void showSharedReverb();
    void openLobbyDrawer(bool toggleIfOpen = false);
    void closeLobbyDrawer();
    RoomLobbyView* getOpenLobbyView() const;
    void performConnectWithInfo(const AooServerConnectionInfo& info, bool allowEmptyGroup, bool preserveLobbyState,
                                bool isLobbyRoom = false);
    void showAudioSettings();
    void openRoomAudioSettingsDrawer(std::unique_ptr<Component> selector);
    void setRoomHomeBounds(juce::Rectangle<int> bounds);
    void showRoomChip(const String& text, roomstatus::Severity severity = roomstatus::Severity::Info,
                      roomstatus::Action action = {}, bool preserveAcrossRoomExit = false);
    bool isPreservingRoomChipOnExit() const;
    void handleRecordingAutoStopped(int stemCount, const juce::File& directory);
    static String formatRecordingSavedMessage(int stemCount, const juce::File& directory);
    String roomShareText() const;
    void updateServerStatusLabel(const String& mesg, bool mainonly = true);
    void addChatSystemMessage(const String& group, const String& user, const String& message);
    String generateNewUsername(const AooServerConnectionInfo & info);
    void addToRecentsSetups(const File& file);

    class RoomSurface;
    struct RoomSurfaceDeleter
    {
        void operator()(RoomSurface* surface) const;
    };
    std::unique_ptr<RoomSurface, RoomSurfaceDeleter> roomHome;
    bool roomJoinPending = false;
    RoomReconnectState::RoomRebuildRetryState roomRebuildState;
    AooServerConnectionInfo rebuildingConnectionInfo {};
    void rebuildCurrentRoomInPlace();
    void cancelPendingRoomRebuild();
    String roomCodeToCopy;
    String pendingCreatedRoomTitle;
    bool pipActive = false;
    void setPiPMode(bool enabled);
    bool isPiPModeActive() const { return pipActive; }
    void toggleSimpleRoomChat();
    void notifySimpleRoomChatEvents();
    void notifyRoomLockStateChanged();
    void notifyRoomLockBlockedJoin(const String& userName, bool isLocalBlocked);
    void showSimpleRoom(bool show);
    Component::SafePointer<DialogWindow> micTestDialog;
    void setupSimpleRoom();
    bool isSimpleRoomVisible() const;
    bool layoutSimpleRoom(juce::Rectangle<int> bounds);
    struct LastJoinRequest {
        String inviteText;
        String usernameOverride;
        bool creating = false;
        bool valid = false;
    };
    LastJoinRequest lastJoinRequest;
    void setSimpleRoomStatus(const String& status, roomstatus::Severity severity = roomstatus::Severity::Info,
                             roomstatus::Action action = {});
    void clearSimpleRoomStatusOnExit();
    void clearSimpleRoomProgressStatus();
    bool dismissSimpleRoomStatusOnEscape();
    void refreshSimpleRoomParticipants();
    void joinFromInvite(const String& text, const String& usernameOverride = {}, bool creating = false);
    void retryLastJoin();
    void cancelPendingInviteJoin();
    bool readSimpleRoomServer(AooServerConnectionInfo& info);
    void updateSimpleRoomServerField();
    void updateSimpleRoomUsernameField();
    void updateSimpleRoom();
    void finishInviteJoin(const String& status, roomstatus::Severity severity = roomstatus::Severity::Info,
                          roomstatus::Action action = {});
    void openRecentsFromHome();
    void connectRecentRoomFromHome(AooServerConnectionInfo info);
#if !(JUCE_IOS || JUCE_ANDROID)
    void toggleBuiltInServerFromUI(bool fillAddressOnStart);
    void fillBuiltInServerAddressFromHome();
#endif

    RoomPendingPeers pendingPeers;
    unsigned int connectRequestId = 0;
    bool lobbyRoomRequest = false;

    String mActiveLanguageCode;
    String currGroup;
    bool currConnected = false;
    bool retryingNickname = false;

    AooServerConnectionInfo currConnectionInfo;

    class SonobusCommandManager : public ApplicationCommandManager {
    public:
        SonobusCommandManager(SonobusAudioProcessorEditor & parent_) : parent(parent_) {}
        ApplicationCommandTarget* getFirstCommandTarget(CommandID commandID) override {
            return &parent;
        }
    private:
        SonobusAudioProcessorEditor & parent;
    };

    SonobusCommandManager commandManager { *this };

    class SonobusMenuBarModel
     : public MenuBarModel
    {
    public:
        SonobusMenuBarModel(SonobusAudioProcessorEditor & parent_) : parent(parent_) {}

        // MenuBarModel
        StringArray getMenuBarNames() override;
        PopupMenu getMenuForIndex (int topLevelMenuIndex, const String& /*menuName*/) override;
        void menuItemSelected (int menuItemID, int topLevelMenuIndex) override;

    protected:
        SonobusAudioProcessorEditor & parent;
    };

    std::unique_ptr<SonobusMenuBarModel> menuBarModel;
    std::unique_ptr<MenuBarComponent> mMenuBar;

    std::unique_ptr<SharedReverbWindow> mSharedReverbWindow;

    class CustomTooltipWindow : public TooltipWindow
    {
    public:
        CustomTooltipWindow(SonobusAudioProcessorEditor * parent_, Component * viewparent) : TooltipWindow(viewparent), parent(parent_) {}
        ~CustomTooltipWindow() override
        {
            if (parent) {
                // reset our smart pointer without a delete! someone else is deleting it
                parent->tooltipWindow.release();
            }
        }

        // Dark tooltip paint so the tips read on the dark room surface.
        class DarkTooltipLnF : public LookAndFeel_V4
        {
        public:
            DarkTooltipLnF()
            {
                setColour(TooltipWindow::backgroundColourId, Colour(0xf22c2740));
                setColour(TooltipWindow::textColourId, Colour(0xfff1eef8));
                setColour(TooltipWindow::outlineColourId, Colour(0x2effffff));
            }
        };
        static DarkTooltipLnF* darkLnF()
        {
            static DarkTooltipLnF instance;
            return &instance;
        }
        void enableDarkMode(bool dark)
        {
            setLookAndFeel(dark ? static_cast<LookAndFeel*>(darkLnF()) : nullptr);
        }

        SonobusAudioProcessorEditor * parent;
    };

    std::unique_ptr<CustomTooltipWindow> tooltipWindow;

    // client state stuff
    CriticalSection clientStateLock;
    struct ClientEvent {
        enum Type {
            None,
            ConnectEvent,
            DisconnectEvent,
            LoginEvent,
            GroupJoinEvent,
            GroupLeaveEvent,
            PeerJoinEvent,
            PeerLeaveEvent,
            PeerChangedState,
            PeerPendingJoinEvent,
            PeerFailedJoinEvent,
            PeerBlockedJoinEvent,
            PublicGroupModifiedEvent,
            PublicGroupDeletedEvent,
            PublicGroupWatchReplyEvent,
            PeerBlockedInfoChangedEvent,
            Error
        };

        ClientEvent() : type(None) {}
        ClientEvent(Type type_, const String& mesg) : type(type_), success(true), message(mesg) {}
        ClientEvent(Type type_, bool success_, const String& mesg) : type(type_), success(success_), message(mesg) {}
        ClientEvent(Type type_, const String& group_, bool success_, const String& mesg, const String& user_ = "",
                    float fval = 0.0f)
            : type(type_), success(success_), message(mesg), user(user_), group(group_), floatVal(fval)
        {
        }

        Type type = None;
        bool success = false;
        bool reconnecting = false;
        String message;
        String user;
        String group;
        float floatVal = 0.0f;
    };
    Array<ClientEvent> clientEvents;

    Atomic<bool> haveNewChatEvents{false};

    File mSettingsFolder;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SonobusAudioProcessorEditor)
};
