// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessor.h"
#include "SonobusPluginEditor.h"
#include "RoomLocalization.h"
#include "RoomInvite.h"
#include "RoomServerAddress.h"
#include "SonobusTypes.h"
#include "AutoUpdater.h"
#include "SharedReverbView.h"
#include "RoomLobbyView.h"
#include "RoomMixerView.h"
#include "RoomStyle.h"

enum {
    PeriodicUpdateTimerId = 0,
    CheckForNewVersionTimerId
};

using namespace SonoAudio;

//==============================================================================
SonobusAudioProcessorEditor::SonobusAudioProcessorEditor(SonobusAudioProcessor& p)
    : AudioProcessorEditor(&p), processor(p), sonoLookAndFeel(p.getUseUniversalFont())
{
    if (p.getUseUniversalFont()) {
#if JUCE_WINDOWS
        SonoLookAndFeel::setFontScale(1.35f);
#else
        SonoLookAndFeel::setFontScale(1.25f);
#endif
    }
    else {
        SonoLookAndFeel::setFontScale(1.0f);
    }

    LookAndFeel::setDefaultLookAndFeel(&sonoLookAndFeel);

    sonoLookAndFeel.setUsingNativeAlertWindows(true);

    mSettingsFolder = processor.getSupportDir();

    setupLocalisation(processor.getLanguageOverrideCode());

    sonoLookAndFeel.setLanguageCode(mActiveLanguageCode, processor.getUseUniversalFont());

    Array<AooServerConnectionInfo> recents;
    processor.getRecentServerConnectionInfos(recents);
    if (recents.size() > 0) {
        currConnectionInfo = recents.getReference(0);
    }
    else {
        // defaults
        currConnectionInfo.groupName = "";
        String username = processor.getCurrentUsername();

        if (username.isEmpty()) {
            username = SystemStats::getFullUserName();
        }
        if (username.isEmpty()) { // fallback
            username = SystemStats::getComputerName();
        }

        currConnectionInfo.userName = username.trim();

        currConnectionInfo.serverPort = DEFAULT_SERVER_PORT;
    }

    String lastusername = processor.getCurrentUsername().trim();
    if (lastusername.isNotEmpty()) {
        currConnectionInfo.userName = lastusername;
    } else {
        processor.setCurrentUsername(currConnectionInfo.userName);
    }

    processor.getValueTreeState().addParameterListener(SonobusAudioProcessor::paramMainSendMute, this);
    processor.getValueTreeState().addParameterListener(SonobusAudioProcessor::paramMainRecvMute, this);

    auto defbounds = processor.getLastPluginBounds();
    setSize (defbounds.getWidth(), defbounds.getHeight());

    setResizeLimits(320, 340, 10000, 10000);

    commandManager.registerAllCommandsForTarget (this);

    if (JUCEApplicationBase::isStandaloneApp()) {
        if (processor.isAooServerEnabled())
            processor.startAooServer();
        setResizable(true, false);

        commandManager.registerAllCommandsForTarget (JUCEApplication::getInstance());

        menuBarModel = std::make_unique<SonobusMenuBarModel>(*this);
        menuBarModel->setApplicationCommandManagerToWatch(&commandManager);

#if JUCE_MAC
        auto extraAppleMenuItems = PopupMenu();
        extraAppleMenuItems.addCommandItem(&commandManager, SonobusCommands::ShowOptions);
        MenuBarModel::setMacMainMenu(menuBarModel.get(), &extraAppleMenuItems);
#endif

#if (JUCE_WINDOWS || JUCE_LINUX)
        mMenuBar = std::make_unique<MenuBarComponent>(menuBarModel.get());
        mMenuBar->setWantsKeyboardFocus(true);
        addAndMakeVisible(mMenuBar.get());
#endif
    } else {
        setResizable(true, true);
    }

    // The Simple Room surface is the editor on every platform and format.
    setupSimpleRoom();
    updateState();

    processor.addClientListener(this);

    // handles registering commands
    updateUseKeybindings();

    commandManager.commandStatusChanged();

    setWantsKeyboardFocus(true);

    startTimer(PeriodicUpdateTimerId, 1000);

#if (JUCE_WINDOWS || JUCE_MAC)
    if (JUCEApplicationBase::isStandaloneApp()) {
        startTimer(CheckForNewVersionTimerId, 5000);
    }
#endif
}

SonobusAudioProcessorEditor::~SonobusAudioProcessorEditor()
{
    processor.closeSharedReverbPluginEditor();
    if (micTestDialog != nullptr)
        micTestDialog.deleteAndZero();

    if (menuBarModel) {
        menuBarModel->setApplicationCommandManagerToWatch(nullptr);
#if JUCE_MAC
        MenuBarModel::setMacMainMenu(nullptr);
#endif
    }

    if (tooltipWindow) {
        tooltipWindow->parent = nullptr;
    }

    processor.getValueTreeState().removeParameterListener(SonobusAudioProcessor::paramMainSendMute, this);
    processor.getValueTreeState().removeParameterListener (SonobusAudioProcessor::paramMainRecvMute, this);

    processor.removeClientListener(this);

    if (&LookAndFeel::getDefaultLookAndFeel() == &sonoLookAndFeel)
        LookAndFeel::setDefaultLookAndFeel(nullptr);
}

bool SonobusAudioProcessorEditor::requestedQuit()
{
    const bool isRecording = processor.isRecordingToFile();
    const bool isInRoom = currConnected && currGroup.isNotEmpty();

    if (isRecording || isInRoom) {
        const String message = isRecording ? TRANS("Recording is active. Your recording will be stopped and saved "
                                                   "before quitting. Are you sure you want to quit?")
                                           : TRANS("You are connected, are you sure you want to quit?");

        auto safe = Component::SafePointer<SonobusAudioProcessorEditor>(this);
        AlertWindow::showOkCancelBox(AlertWindow::WarningIcon, TRANS("Quit Confirmation"), message, TRANS("Quit"),
                                     String(), nullptr, ModalCallbackFunction::create([safe](int result) {
                                         if (result != 0) {
                                             if (safe && safe->processor.isRecordingToFile())
                                                 safe->processor.stopRecordingToFile();
                                             JUCEApplicationBase::quit();
                                         }
                                     }));

        return false;
    }
    return true;
}

void SonobusAudioProcessorEditor::updateUseKeybindings()
{
    commandManager.clearCommands();
    commandManager.registerAllCommandsForTarget (this);

    if (JUCEApplicationBase::isStandaloneApp()) {
        commandManager.registerAllCommandsForTarget (JUCEApplication::getInstance());
    }

    commandManager.getKeyMappings()->resetToDefaultMappings();

    if (processor.getDisableKeyboardShortcuts()) {
        removeKeyListener(commandManager.getKeyMappings());
    } else {
        addKeyListener (commandManager.getKeyMappings());
    }

    if (mMixerWindow) {
        mMixerWindow->removeKeyListener(commandManager.getKeyMappings());
        if (!processor.getDisableKeyboardShortcuts())
            mMixerWindow->addKeyListener(commandManager.getKeyMappings());
    }
}

void SonobusAudioProcessorEditor::aooClientConnected(SonobusAudioProcessor *comp, bool success, const String & errmesg, bool reconnecting)
{
    DBG("Client connect success: " <<  (int) success << "  mesg: " << errmesg);
    {
        const ScopedLock sl(clientStateLock);
        ClientEvent event(ClientEvent::ConnectEvent, success, errmesg);
        event.reconnecting = reconnecting;
        clientEvents.add(event);
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientDisconnected(SonobusAudioProcessor* comp, bool success,
                                                        const String& errmesg)
{
    DBG("Client disconnect success: " << (int) success <<  "  mesg: " << errmesg);
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::DisconnectEvent, success, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientLoginResult(SonobusAudioProcessor* comp, bool success, const String& errmesg)
{
    DBG("Client login success: " << (int)success << "  mesg: " << errmesg);
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::LoginEvent, success, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientGroupJoined(SonobusAudioProcessor* comp, bool success, const String& group,
                                                       const String& errmesg)
{
    DBG("Client join group " << group << " success: " << (int)success  << "  mesg: " << errmesg);
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::GroupJoinEvent, group, success, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientGroupLeft(SonobusAudioProcessor* comp, bool success, const String& group,
                                                     const String& errmesg)
{
    DBG("Client leave group " << group << " success: " << (int)success << "   mesg: " << errmesg);
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::GroupLeaveEvent, group, success, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPublicGroupModified(SonobusAudioProcessor *comp, const String & group, int count, const String & errmesg)
{
    DBG("Public group add/modified " << group << " count: " << (int)count << "   mesg: " << errmesg);
    {
        const ScopedLock sl (clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PublicGroupModifiedEvent, group, true, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPublicGroupDeleted(SonobusAudioProcessor *comp, const String & group,  const String & errmesg)
{
    DBG("Public group delete " << group << "   mesg: " << errmesg);
    {
        const ScopedLock sl (clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PublicGroupDeletedEvent, group, true, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPublicGroupWatchReply(SonobusAudioProcessor *)
{
    {
        const ScopedLock sl (clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PublicGroupWatchReplyEvent, String()));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerJoined(SonobusAudioProcessor* comp, const String& group,
                                                      const String& user)
{
    DBG("Client peer '" << user  << "' joined group '" <<  group << "'");
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerJoinEvent, group, true, "", user));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerPendingJoin(SonobusAudioProcessor* comp, const String& group,
                                                           const String& user)
{
    DBG("Client peer '" << user  << "' pending join group '" <<  group << "'");
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerPendingJoinEvent, group, true, "", user));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerJoinFailed(SonobusAudioProcessor *comp, const String & group, const String & user)
{
    DBG("Client peer '" << user  << "' FAILed to join group '" <<  group << "'");
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerFailedJoinEvent, group, true, "", user));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerJoinBlocked(SonobusAudioProcessor *comp, const String & group, const String & user, const String & address, int port)
{
    DBG("Client peer '" << user  << "' with address: " << address << " : " << port <<  " BLOCKED from joining group '" <<  group << "'");
    {
        const ScopedLock sl (clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerBlockedJoinEvent, group, true, address, user, port));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerLeft(SonobusAudioProcessor* comp, const String& group,
                                                    const String& user)
{
    DBG("Client peer '" << user  << "' left group '" <<  group << "'");
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerLeaveEvent, group, true, "", user));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientError(SonobusAudioProcessor* comp, const String& errmesg)
{
    DBG("Client error: " <<  errmesg);
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::Error, errmesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::aooClientPeerChangedState(SonobusAudioProcessor *comp, const String & mesg)
{
    {
        const ScopedLock sl(clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerChangedState, mesg));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::sbChatEventReceived(SonobusAudioProcessor *comp, const SBChatEvent & mesg)
{
    haveNewChatEvents = true;
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::peerBlockedInfoChanged(SonobusAudioProcessor *comp, const String & username, bool blocked)
{
    {
        const ScopedLock sl (clientStateLock);
        clientEvents.add(ClientEvent(ClientEvent::PeerBlockedInfoChangedEvent, String()));
    }
    triggerAsyncUpdate();
}

void SonobusAudioProcessorEditor::roomLockStateChanged(SonobusAudioProcessor* comp, bool locked, const String& hostName)
{
    juce::ignoreUnused(comp, locked, hostName);
    auto safe = juce::Component::SafePointer<SonobusAudioProcessorEditor>(this);
    juce::MessageManager::callAsync([safe] {
        if (safe)
            safe->notifyRoomLockStateChanged();
    });
}

void SonobusAudioProcessorEditor::roomLockBlockedJoin(SonobusAudioProcessor* comp, const String& userName,
                                                      bool isLocalBlocked)
{
    juce::ignoreUnused(comp);
    auto safe = juce::Component::SafePointer<SonobusAudioProcessorEditor>(this);
    juce::MessageManager::callAsync([safe, userName, isLocalBlocked] {
        if (!safe)
            return;
        safe->notifyRoomLockBlockedJoin(userName, isLocalBlocked);
    });
}

String SonobusAudioProcessorEditor::formatRecordingSavedMessage(int stemCount, const juce::File& directory)
{
    if (directory.exists()) {
        if (stemCount > 0)
            return TRANS("Saved %1 stems to %2")
                .replace("%1", String(stemCount))
                .replace("%2", directory.getFileName());
        return TRANS("Saved stems to ") + directory.getFileName();
    }
    return TRANS("Recording stopped");
}

void SonobusAudioProcessorEditor::handleRecordingAutoStopped(int stemCount, const juce::File& directory)
{
    const String msg = formatRecordingSavedMessage(stemCount, directory);
    if (directory.exists() && processor.getRecordFinishOpens())
        directory.revealToUser();

    showRoomChip(msg, roomstatus::Severity::Info, {}, true);
}

void SonobusAudioProcessorEditor::recordingAutoStopped(SonobusAudioProcessor* comp, int stemCount,
                                                       const juce::File& directory)
{
    juce::ignoreUnused(comp);
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr &&
        juce::MessageManager::getInstance()->isThisTheMessageThread()) {
        handleRecordingAutoStopped(stemCount, directory);
        return;
    }
    auto safe = juce::Component::SafePointer<SonobusAudioProcessorEditor>(this);
    juce::MessageManager::callAsync([safe, stemCount, directory] {
        if (safe)
            safe->handleRecordingAutoStopped(stemCount, directory);
    });
}

void SonobusAudioProcessorEditor::timerCallback(int timerid)
{
    if (timerid == PeriodicUpdateTimerId) {
        refreshSimpleRoomParticipants();

        if (currGroup != processor.getCurrentJoinedGroup() || currConnected != processor.isConnectedToServer()) {
            updateState();
        }

        if (!tooltipWindow && getParentComponent()) {
            Component* dw = this->findParentComponentOfClass<DocumentWindow>();
            if (!dw)
                dw = this->findParentComponentOfClass<AudioProcessorEditor>();
            if (!dw)
                dw = this->findParentComponentOfClass<Component>();
            if (dw) {
                tooltipWindow = std::make_unique<CustomTooltipWindow>(this, dw);
                tooltipWindow->enableDarkMode(true);
            }
        }
    } else if (timerid == CheckForNewVersionTimerId) {
        if (getShouldCheckForNewVersionValue) {
            Value* val = getShouldCheckForNewVersionValue();
            if (val && (bool)val->getValue()) {
                DBG("Checking for new version");
                LatestVersionCheckerAndUpdater::getInstance()->checkForNewVersion(false);
            }
        }
        stopTimer(CheckForNewVersionTimerId);
    }
}

void SonobusAudioProcessorEditor::connectWithInfo(const AooServerConnectionInfo& info, bool allowEmptyGroup,
                                                  bool copyInfoOnly)
{
    const bool preserveLobbyState = (&info == &currConnectionInfo);
    currConnectionInfo = info;

    if (!copyInfoOnly) {
        cancelPendingRoomRebuild();
        if (currConnectionInfo.serverHost.isEmpty() && !readSimpleRoomServer(currConnectionInfo))
            return;
        performConnectWithInfo(currConnectionInfo, allowEmptyGroup, preserveLobbyState, lobbyRoomRequest);
    } else if (info.serverHost.isNotEmpty()) {
        const auto address = RoomServerAddress::Address{info.serverHost, info.serverPort}.toString();
        processor.setRoomServerAddress(address);
        updateSimpleRoomServerField();
        if (auto* lobby = getOpenLobbyView())
            lobby->updateServerFieldsFromConnectionInfo();
    }
}

void SonobusAudioProcessorEditor::performConnectWithInfo(const AooServerConnectionInfo& info, bool allowEmptyGroup,
                                                         bool preserveLobbyState, bool isLobbyRoom)
{
    if (!preserveLobbyState)
        lobbyRoomRequest = isLobbyRoom;

    if (info.userName.length() > AooServerConnectionInfo::maxNicknameLength) {
        const auto mesg = TRANS("Use a nickname of at most 64 characters.");
        updateServerStatusLabel(mesg, false);
        finishInviteJoin(mesg);
        return;
    }
    if (info.groupName.length() > AooServerConnectionInfo::maxRoomNameLength) {
        const auto mesg = TRANS("Use a room name of at most 128 characters.");
        updateServerStatusLabel(mesg, false);
        finishInviteJoin(mesg);
        return;
    }
    currConnectionInfo = info;

    if (currConnectionInfo.groupName.isEmpty() && !allowEmptyGroup) {
        const auto mesg = TRANS("Enter a room name first.");
        if (auto* lobby = getOpenLobbyView()) {
            lobby->updateServerStatusLabel(mesg, true);
            lobby->highlightFieldError(info.groupIsPublic ? RoomLobbyView::FieldError::publicRoomName
                                                          : RoomLobbyView::FieldError::privateRoomName);
        }
        finishInviteJoin(mesg);
        return;
    }

    if (currConnectionInfo.userName.trim().isEmpty()) {
        const auto mesg = TRANS("You need to specify a user name!");
        if (auto* lobby = getOpenLobbyView()) {
            lobby->updateServerStatusLabel(mesg, true);
            lobby->highlightFieldError(info.groupIsPublic ? RoomLobbyView::FieldError::publicUsername
                                                          : RoomLobbyView::FieldError::privateUsername);
        }
        finishInviteJoin(mesg);
        return;
    }

    if (currConnectionInfo.serverHost.isNotEmpty() && currConnectionInfo.serverPort > 0 &&
        currConnectionInfo.serverPort <= 65535) {
        const auto address = RoomServerAddress::Address{info.serverHost, info.serverPort}.toString();
        processor.setRoomServerAddress(address);
        updateSimpleRoomServerField();
        processor.disconnectFromServer();
        processor.setCurrentUsername(info.userName);
        updateSimpleRoomUsernameField();
        if (auto* lobby = getOpenLobbyView()) {
            lobby->clearFieldErrors();
            lobby->updatePublicGroups();
        }

        Component::SafePointer<SonobusAudioProcessorEditor> self(this);
        const auto requestId = ++connectRequestId;
        Timer::callAfterDelay(100, [self, requestId, info] {
            if (self == nullptr || self->connectRequestId != requestId)
                return;
            self->processor.connectToServer(info.serverHost, info.serverPort, info.userName, info.userPassword);
            self->updateState(false);
        });
    } else {
        const auto mesg = TRANS("Enter a server address (host or host:port).");
        if (auto* lobby = getOpenLobbyView()) {
            lobby->updateServerStatusLabel(mesg, true);
            lobby->highlightFieldError(info.groupIsPublic ? RoomLobbyView::FieldError::publicServer
                                                          : RoomLobbyView::FieldError::privateServer);
        }
        finishInviteJoin(mesg);
    }
}

void SonobusAudioProcessorEditor::showSharedReverb()
{
    if (!mSharedReverbWindow) {
        mSharedReverbWindow = std::make_unique<SharedReverbWindow>(TRANS("Shared reverb"));
        mSharedReverbWindow->setAlwaysOnTop(true);
        mSharedReverbWindow->setContentOwned(new SharedReverbView(processor), true);
        mSharedReverbWindow->centreWithSize(mSharedReverbWindow->getWidth(), mSharedReverbWindow->getHeight());
    }
    mSharedReverbWindow->setVisible(true);
    mSharedReverbWindow->toFront(true);
}

void SonobusAudioProcessorEditor::showMixer()
{
    if (!mMixerWindow) {
        mMixerWindow = std::make_unique<roompeerreceive::Window>(TRANS("Mixer"));
        mMixerWindow->setContentOwned(new roommixer::View(
                                          processor, [this] { showSharedReverb(); }, {},
                                          [this]() -> StringArray {
                                              if (JUCEApplicationBase::isStandaloneApp() && getAudioDeviceManager) {
                                                  if (auto* adm = getAudioDeviceManager()) {
                                                      if (auto* cad = adm->getCurrentAudioDevice()) {
                                                          StringArray names;
                                                          auto activeIns = cad->getActiveInputChannels();
                                                          auto allNames = cad->getInputChannelNames();
                                                          for (int ni = 0; ni < allNames.size(); ++ni)
                                                              if (activeIns[ni])
                                                                  names.add(allNames[ni]);
                                                          return names;
                                                      }
                                                  }
                                              }
                                              return {};
                                          }),
                                      true);
        mMixerWindow->setResizable(true, false);
        // The bus bay + self strip need at least embeddedMinWidth; keep the
        // floating window from squeezing the console narrower than that.
        mMixerWindow->setResizeLimits(juce::jmax(760, roommixer::View::embeddedMinWidth), 640, 2400, 1000);
        const auto display = Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds());
        const auto available = display ? display->userBounds.toNearestInt() : Rectangle<int>(0, 0, 690, 670);
        mMixerWindow->centreAroundComponent(this, jmin(available.getWidth(), mMixerWindow->getWidth()),
                                            jmin(available.getHeight(), mMixerWindow->getHeight()));
        if (!processor.getDisableKeyboardShortcuts())
            mMixerWindow->addKeyListener(commandManager.getKeyMappings());
    }
    mMixerWindow->setVisible(true);
    mMixerWindow->toFront(true);
}

void SonobusAudioProcessorEditor::showAudioSettings()
{
    if (createStandaloneAudioSettingsComponent) {
        if (auto selector = createStandaloneAudioSettingsComponent())
            openRoomAudioSettingsDrawer(std::move(selector));
    } else if (showStandaloneAudioSettings) {
        showStandaloneAudioSettings();
    }
}

void SonobusAudioProcessorEditor::updateState(bool /*rebuildInputChannels*/)
{
    currConnected = processor.isConnectedToServer();
    currGroup = processor.getCurrentJoinedGroup();

    if (!currConnected || currGroup.isEmpty())
        pendingPeers.reset();

    updateSimpleRoom();
    commandManager.commandStatusChanged();
}

void SonobusAudioProcessorEditor::parameterChanged(const String& parameterID, float newValue)
{
    if (parameterID == SonobusAudioProcessor::paramMainSendMute ||
        parameterID == SonobusAudioProcessor::paramMainRecvMute) {
        {
            const ScopedLock sl(clientStateLock);
            clientEvents.add(ClientEvent(ClientEvent::PeerChangedState, String()));
        }
        triggerAsyncUpdate();
    }
}

void SonobusAudioProcessorEditor::updateServerStatusLabel(const String& mesg, bool mainonly)
{
    if (!mainonly) {
        if (auto* lobby = getOpenLobbyView())
            lobby->updateServerStatusLabel(mesg, false);
    }
}

void SonobusAudioProcessorEditor::addChatSystemMessage(const String& group, const String& user, const String& message)
{
    processor.getAllChatEvents().add(SBChatEvent(SBChatEvent::SystemType, group, user, "", "", message));
    notifySimpleRoomChatEvents();
}

String SonobusAudioProcessorEditor::generateNewUsername(const AooServerConnectionInfo& info)
{
    String base = info.userName;
    int64 suffix = 2;
    const int spacepos = base.lastIndexOf(" ");
    if (spacepos >= 0) {
        const auto lastword = base.substring(spacepos + 1);
        if (lastword.length() <= 9 && lastword.containsOnly("0123456789") && lastword.getIntValue() > 0) {
            suffix = static_cast<int64>(lastword.getIntValue()) + 1;
            base = base.substring(0, spacepos);
        }
    }
    const String ending = " " + String(suffix);
    return base.substring(0, AooServerConnectionInfo::maxNicknameLength - ending.length()).trimEnd() + ending;
}

void SonobusAudioProcessorEditor::handleAsyncUpdate()
{
    Array<ClientEvent> newevents;
    {
        const ScopedLock sl(clientStateLock);
        newevents = clientEvents;
        clientEvents.clearQuick();
    }

    for (auto& ev : newevents) {
        if (ev.type == ClientEvent::PeerChangedState) {
            updateState(false);
        } else if (ev.type == ClientEvent::ConnectEvent) {
            String statstr;
            if (ev.success) {
                statstr = retryingNickname ? TRANS("Nickname in use. Signed in as ") + processor.getCurrentUsername()
                                           : TRANS("Connected to server");
            } else {
                if (roomRebuildState.active) {
                    if (String(ev.message).containsIgnoreCase("access denied") &&
                        roomRebuildState.canRetryAccessDenied(roomRebuildState.generation)) {
                        const auto gen = roomRebuildState.generation;
                        const int delayMs = roomRebuildState.consumeAccessDeniedRetryDelayMs();
                        const auto info = rebuildingConnectionInfo;
                        Timer::callAfterDelay(
                            delayMs, [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this), gen, info] {
                                if (!safe || !safe->roomRebuildState.isCurrent(gen))
                                    return;
                                safe->processor.connectAndJoinRoom(info);
                            });
                        continue;
                    }
                    cancelPendingRoomRebuild();
                    processor.stopRecordingForSessionEnd();
                    statstr = TRANS("Failed to rebuild room: ") + ev.message;
                    if (auto* lobby = getOpenLobbyView())
                        lobby->lobbyDisconnected();
                    updateState();
                    updateServerStatusLabel(statstr, false);
                    updateSimpleRoom();
                    setSimpleRoomStatus(
                        statstr, roomstatus::Severity::Error,
                        {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                             if (safe)
                                 safe->rebuildCurrentRoomInPlace();
                         }});
                    continue;
                }
                if (!ev.reconnecting && String(ev.message).contains("access denied")) {
                    currConnectionInfo.userName = generateNewUsername(currConnectionInfo);
                    retryingNickname = true;
                    DBG("Trying again with name: " << currConnectionInfo.userName);
                    connectWithInfo(currConnectionInfo, true);
                    updateServerStatusLabel(TRANS("Nickname in use. Trying ") + currConnectionInfo.userName, false);
                    continue;
                } else {
                    statstr = TRANS("Connect failed: ") + ev.message;
                }
            }
            if (!ev.success) {
                retryingNickname = false;
                if (auto* lobby = getOpenLobbyView())
                    lobby->lobbyDisconnected();
                roomstatus::Action retryAction;
                if (lastJoinRequest.valid ||
                    (currConnectionInfo.serverHost.isNotEmpty() && currConnectionInfo.groupName.isNotEmpty())) {
                    retryAction = {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                       if (safe)
                                           safe->retryLastJoin();
                                   }};
                }
                if (roomJoinPending)
                    finishInviteJoin(statstr, roomstatus::Severity::Error, std::move(retryAction));
                else if (isSimpleRoomVisible())
                    setSimpleRoomStatus(statstr, roomstatus::Severity::Error, std::move(retryAction));
                if (ev.reconnecting && !isSimpleRoomVisible())
                    openLobbyDrawer(false);
            }

            // we might already have autojoined a group, only attempt if we haven't
            if (processor.getCurrentJoinedGroup().isEmpty()) {
                // now attempt to join group
                if (ev.success) {
                    if (!ev.reconnecting && currConnectionInfo.groupName.isNotEmpty()) {
                        processor.setWatchPublicGroups(lobbyRoomRequest);
                        processor.joinServerGroup(currConnectionInfo.groupName, currConnectionInfo.groupPassword,
                                                  currConnectionInfo.groupIsPublic);
                    } else if (currConnectionInfo.groupName.isEmpty()) {
                        // we've connected but have not specified group, assume we want to see public groups
                        processor.setWatchPublicGroups(true);
                        if (!retryingNickname)
                            statstr = TRANS("Signed in. Select a room or use Quick Match.");
                    }

                    if (auto* lobby = getOpenLobbyView()) {
                        lobby->updateServerFieldsFromConnectionInfo();
                        lobby->lobbyConnected();
                    }
                } else {
                    // switch to group page
                    if (auto* lobby = getOpenLobbyView())
                        lobby->showActiveGroupTab();
                }
            } else {
                DBG("Already joined a group, update currConnectionInfo");
                currConnectionInfo.groupName = processor.getCurrentJoinedGroup();
                currConnectionInfo.userName = processor.getCurrentUsername();
            }

            updateServerStatusLabel(statstr, false);
            updateState();
        } else if (ev.type == ClientEvent::DisconnectEvent) {
            if (roomRebuildState.active) {
                pendingPeers.reset();
                updateState();
                continue;
            }
            String statstr;
            if (ev.success) {
                statstr = TRANS("Disconnected from server");
            } else {
                if (processor.isRetryingServerConnection())
                    statstr = TRANS("Disconnected from server. Reconnecting...");
            }

            pendingPeers.reset();
            if (auto* lobby = getOpenLobbyView())
                lobby->lobbyDisconnected();
            if (ev.success) {
                clearSimpleRoomProgressStatus();
            } else if (!roomJoinPending && statstr.isNotEmpty()) {
                if (processor.isRetryingServerConnection()) {
                    setSimpleRoomStatus(
                        statstr, roomstatus::Severity::Progress,
                        {TRANS("Cancel"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                             if (!safe)
                                 return;
                             safe->processor.disconnectFromServer();
                             safe->setSimpleRoomStatus({});
                             safe->updateState(true);
                         }});
                } else {
                    setSimpleRoomStatus(statstr, roomstatus::Severity::Warning);
                }
            }
            updateServerStatusLabel(statstr);
            updateState();
        } else if (ev.type == ClientEvent::GroupJoinEvent) {
            String statstr;
            const bool completedRoomRebuild = ev.success && roomRebuildState.active;
            if (ev.success) {
                statstr = TRANS("Joined Room: ") + ev.group;
                setSimpleRoomStatus({});
                finishInviteJoin({});
                if (completedRoomRebuild)
                    roomRebuildState.complete();
                if (currConnectionInfo.groupName == ev.group) {
                    currConnectionInfo.timestamp = Time::getCurrentTime().toMilliseconds();
                    processor.addRecentServerConnectionInfo(currConnectionInfo);
                }
                if (auto* lobby = getOpenLobbyView()) {
                    if (lobbyRoomRequest)
                        lobby->lobbyRoomJoined();
                }
                if (retryingNickname) {
                    auto message = TRANS("Nickname in use. Signed in as ") + processor.getCurrentUsername();
                    if (isSimpleRoomVisible())
                        setSimpleRoomStatus(message);
                }
                retryingNickname = false;

                closeLobbyDrawer();

                addChatSystemMessage(ev.group, {}, statstr);

                if (JUCEApplicationBase::isStandaloneApp() && saveSettingsIfNeeded) {
                    DBG("Saving settings");
                    saveSettingsIfNeeded();
                }

                updateState();
                resized();
            } else {
                if (roomRebuildState.active) {
                    cancelPendingRoomRebuild();
                    statstr = TRANS("Failed to rebuild room: ") + ev.message;
                    processor.disconnectFromServer();
                    updateState();
                    updateServerStatusLabel(statstr, false);
                    updateSimpleRoom();
                    setSimpleRoomStatus(
                        statstr, roomstatus::Severity::Error,
                        {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                             if (safe)
                                 safe->rebuildCurrentRoomInPlace();
                         }});
                    continue;
                }

                if (processor.getCurrentJoinedGroup().isEmpty() || processor.getCurrentJoinedGroup() == ev.group) {
                    if (ev.message == "permission denied")
                        statstr = TRANS("Room name is already in use. Try a different name.");
                    else if (ev.message == "wrong password")
                        statstr = TRANS("Incorrect room password. Check the password and try again.");
                    else
                        statstr = TRANS("Failed to join group: ") + ev.message;

                    if (!roomJoinPending || !isSimpleRoomVisible())
                        openLobbyDrawer(false);
                    roomstatus::Action retryAction;
                    if (lastJoinRequest.valid ||
                        (currConnectionInfo.serverHost.isNotEmpty() && currConnectionInfo.groupName.isNotEmpty())) {
                        retryAction = {TRANS("Retry"),
                                       [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                           if (safe)
                                               safe->retryLastJoin();
                                       }};
                    }
                    if (roomJoinPending)
                        finishInviteJoin(statstr, roomstatus::Severity::Error, std::move(retryAction));
                    else if (isSimpleRoomVisible())
                        setSimpleRoomStatus(statstr, roomstatus::Severity::Error, std::move(retryAction));
                    if (auto* lobby = getOpenLobbyView()) {
                        lobby->updateServerStatusLabel(statstr, true);
                        if (ev.message == "wrong password")
                            lobby->groupJoinFailed(lobbyRoomRequest);
                    }

                    addChatSystemMessage(ev.group, {}, statstr);

                    // disconnect
                    if (!lobbyRoomRequest)
                        processor.disconnectFromServer();
                }
            }
            updateServerStatusLabel(statstr, false);
            updateState();
            if (completedRoomRebuild)
                setSimpleRoomStatus(TRANS("Room connection rebuilt."));
        } else if (ev.type == ClientEvent::GroupLeaveEvent) {
            String statstr;
            if (ev.success) {
                statstr = TRANS("Left Group: ") + ev.group;
                if (!isPreservingRoomChipOnExit())
                    setSimpleRoomStatus({});
            } else {
                statstr = TRANS("Failed to leave group: ") + ev.message;
                setSimpleRoomStatus(
                    statstr, roomstatus::Severity::Error,
                    {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                         if (!safe)
                             return;
                         safe->processor.disconnectFromServer();
                         safe->setSimpleRoomStatus({});
                         safe->updateState(true);
                     }});
            }

            addChatSystemMessage(ev.group, {}, statstr);

            pendingPeers.reset();
            updateServerStatusLabel(statstr);
            if (ev.success) {
                if (auto* lobby = getOpenLobbyView())
                    lobby->refreshLobby();
            }
            updateState();
            resized();
        } else if (ev.type == ClientEvent::PublicGroupModifiedEvent) {
            if (auto* lobby = getOpenLobbyView())
                lobby->updatePublicGroups();
        } else if (ev.type == ClientEvent::PublicGroupDeletedEvent) {
            if (auto* lobby = getOpenLobbyView())
                lobby->updatePublicGroups();
        } else if (ev.type == ClientEvent::PublicGroupWatchReplyEvent) {
            if (auto* lobby = getOpenLobbyView())
                lobby->publicGroupWatchReply();
        } else if (ev.type == ClientEvent::PeerJoinEvent) {
            DBG("Peer " << ev.user << "joined doing full update");

            pendingPeers.peerLeftGroup(ev.group, ev.user);

            if (!currConnectionInfo.groupIsPublic) {
                String mesg;
                mesg << ev.user << TRANS(" - joined group");
                addChatSystemMessage(ev.group, ev.user, mesg);
            }

            // delay update
            Timer::callAfterDelay(200, [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                if (auto* editor = safe.getComponent())
                    editor->updateState(false);
            });
        } else if (ev.type == ClientEvent::PeerLeaveEvent) {
            if (!currConnectionInfo.groupIsPublic) {
                String mesg;
                mesg << ev.user << TRANS(" - left group");
                addChatSystemMessage(ev.group, ev.user, mesg);
            }

            pendingPeers.peerLeftGroup(ev.group, ev.user);
            updateState(false);
        } else if (ev.type == ClientEvent::PeerPendingJoinEvent) {
            pendingPeers.peerPendingJoin(ev.group, ev.user);
            updateState(false);
        } else if (ev.type == ClientEvent::PeerFailedJoinEvent) {
            pendingPeers.peerFailedJoin(ev.group, ev.user);
            updateState(false);
        } else if (ev.type == ClientEvent::PeerBlockedJoinEvent) {
            pendingPeers.peerBlockedJoin(ev.group, ev.user, ev.message, (int)lrint(ev.floatVal));
            updateState(false);
        } else if (ev.type == ClientEvent::PeerBlockedInfoChangedEvent) {
            updateState(false);
        } else if (ev.type == ClientEvent::Error) {
            roomstatus::Action errorAction;
            if (currConnected && currGroup.isNotEmpty()) {
                errorAction = {TRANS("Rebuild"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                   if (safe)
                                       safe->rebuildCurrentRoomInPlace();
                               }};
            } else if (lastJoinRequest.valid ||
                       (currConnectionInfo.serverHost.isNotEmpty() && currConnectionInfo.groupName.isNotEmpty())) {
                errorAction = {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                   if (safe)
                                       safe->retryLastJoin();
                               }};
            }
            setSimpleRoomStatus(ev.message, roomstatus::Severity::Error, std::move(errorAction));
        }
    }

    if (haveNewChatEvents.compareAndSetBool(false, true))
        notifySimpleRoomChatEvents();
}

bool SonobusAudioProcessorEditor::keyPressed(const KeyPress& key)
{
    if (key.isKeyCode(KeyPress::escapeKey)) {
        if (getOpenLobbyView() != nullptr) {
            closeLobbyDrawer();
            return true;
        }
        if (dismissSimpleRoomStatusOnEscape())
            return true;
    }

    return false;
}

void SonobusAudioProcessorEditor::paint(Graphics& g)
{
    // (Our component is opaque, so we must completely fill the background with a solid colour)
    g.fillAll(roomstyle::inkBg);
}

void SonobusAudioProcessorEditor::resized()
{
    Component::resized();

    auto mainBounds = getLocalBounds();
    const auto menuHeight = getLookAndFeel().getDefaultMenuBarHeight();

    if (!pipActive)
        processor.setLastPluginBounds(mainBounds); // just relative

    if (mMenuBar) {
        if (pipActive) {
            mMenuBar->setVisible(false);
        } else {
            mMenuBar->setVisible(true);
            auto menuBounds = mainBounds.removeFromTop(menuHeight);
            mMenuBar->setBounds(menuBounds);
        }
    }

    if (!layoutSimpleRoom(mainBounds))
        setRoomHomeBounds(mainBounds);
}

bool SonobusAudioProcessorEditor::setupLocalisation(const String & overrideLang)
{
    String lang = SystemStats::getDisplayLanguage();

    String origslang = lang.initialSectionNotContaining("_").initialSectionNotContaining("-").toLowerCase();

    // currently ignore the system default language if it's one of our
    // non-vetted translations
    if (origslang == "nl") {
        // force default to english
        lang = "en-us";
    }

    if (overrideLang.isNotEmpty()) {
        lang = overrideLang;
    }
    const auto displang = lang;
    lang = RoomLocalization::resourceLocale(lang, overrideLang.isEmpty() ? SystemStats::getUserRegion() : String());

    LocalisedStrings::setCurrentMappings(nullptr);

    bool retval = false;

    int retbytes = 0;
    int retfbytes = 0;
    String region = SystemStats::getUserRegion();

    String sflang = lang.initialSectionNotContaining("_").toLowerCase().replace("-", "");
    String slang = lang.initialSectionNotContaining("_").initialSectionNotContaining("-").toLowerCase();

    String resname = String("localized_") + slang + String("_txt");
    String resfname = String("localized_") + sflang + String("_txt");
    String resfullfilename = String("localized_") + lang.toLowerCase() + String(".txt");
    String resfilename = String("localized_") + slang + String(".txt");

    const char * rawdata = BinaryData::getNamedResource(resname.toRawUTF8(), retbytes);
    const char * rawdataf = BinaryData::getNamedResource(resfname.toRawUTF8(), retfbytes);

    File   userfilename;
    if (JUCEApplication::isStandaloneApp() && mSettingsFolder.getFullPathName().isNotEmpty()) {
        userfilename = mSettingsFolder.getChildFile("localized_" + displang.toLowerCase() + ".txt");
        if (!userfilename.existsAsFile())
            userfilename = mSettingsFolder.getChildFile(resfullfilename);
        if (!userfilename.existsAsFile()) {
            userfilename = mSettingsFolder.getChildFile(resfilename);
        }
    }

    if (userfilename.existsAsFile()) {
        DBG("Found user localization file for language: " << lang << "  region: " << region << " displang: " <<  displang <<  "  - resname: " << resfname);
        LocalisedStrings * lstrings = new LocalisedStrings(userfilename.loadFileAsString(), true);

        LocalisedStrings::setCurrentMappings(lstrings);
        retval = true;
    }
    else if (rawdataf) {
        DBG("Found fulldisp localization for language: " << lang << "  region: " << region << " displang: " <<  displang <<  "  - resname: " << resfname);
        LocalisedStrings * lstrings = new LocalisedStrings(String::createStringFromData(rawdataf, retfbytes), true);

        LocalisedStrings::setCurrentMappings(lstrings);
        retval = true;
    }
    else if (rawdata) {
        DBG("Found localization for language: " << lang << "  region: " << region << " displang: " <<  displang <<  "  - resname: " << resname);
        LocalisedStrings * lstrings = new LocalisedStrings(String::createStringFromData(rawdata, retbytes), true);

        LocalisedStrings::setCurrentMappings(lstrings);
        retval = true;
    }
    else if (lang.startsWith("en")) {
        // special case, since untranslated is english
        retval = true;
    } else {
        DBG("Couldn't find mapping for lang: " << lang << "  region: " << region << " displang: " << displang
                                               << "  - resname: " << resname);
        retval = false;
    }

    if (retval) {
        mActiveLanguageCode = lang;
    } else {
        mActiveLanguageCode = "en-us"; // indicates we are using english
    }

    DBG("Setup localization: active lang code: " << mActiveLanguageCode);

    return retval;
}

bool SonobusAudioProcessorEditor::loadSettingsFromFile(const File& file)
{
    if (!getAudioDeviceManager || !getAudioDeviceManager())
        return false;
    bool retval = true;

    PropertiesFile::Options opts;
    PropertiesFile propfile = PropertiesFile(file, opts);

    if (!propfile.isValidFile()) {
        AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, TRANS("Error while loading"),
                                         TRANS("Couldn't read from the specified file!"));

        return false;
    }

    MemoryBlock data;

    if (propfile.containsKey("filterStateXML")) {
        String filtxml = propfile.getValue("filterStateXML");
        data.replaceAll(filtxml.toUTF8(), filtxml.getNumBytesAsUTF8());
        if (data.getSize() > 0) {
            processor.setStateInformationWithOptions(data.getData(), (int)data.getSize(), false, true, true);
        } else {
            DBG("Empty XML filterstate");
            retval = false;
        }
    } else {
        if (data.fromBase64Encoding(propfile.getValue("filterState")) && data.getSize() > 0) {
            processor.setStateInformationWithOptions(data.getData(), (int)data.getSize(), false, true);
        } else {
            retval = false;
        }
    }

    if (retval)
        updateSimpleRoomServerField();

    auto deviceManager = getAudioDeviceManager();

    auto savedAudioState = propfile.getXmlValue("audioSetup");

    if (savedAudioState.get()) {
        std::unique_ptr<AudioDeviceManager::AudioDeviceSetup> prefSetupOptions;
        String preferredDefaultDeviceName;

        // now remove samplerate from saved state if necessary
        // as well as preferredSetupOptions

        if (!((bool)getShouldOverrideSampleRateValue()->getValue())) {
            DBG("NOT OVERRIDING SAMPLERATE");
            if (savedAudioState && savedAudioState->hasAttribute("audioDeviceRate")) {
                savedAudioState->removeAttribute("audioDeviceRate");
            }
            if (prefSetupOptions) {
                prefSetupOptions->sampleRate = 0;
            }
        }

        auto totalInChannels = processor.getMainBusNumInputChannels();
        auto totalOutChannels = processor.getMainBusNumOutputChannels();

        deviceManager->initialise(totalInChannels, totalOutChannels, savedAudioState.get(), true,
                                  preferredDefaultDeviceName, prefSetupOptions.get());
    }

    if (!retval) {
        AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, TRANS("Error while loading"),
                                         TRANS("Invalid setup!"));
    }

    updateState();
    resized();

    addToRecentsSetups(file);

    return retval;
}

void SonobusAudioProcessorEditor::addToRecentsSetups(const File& file)
{
    if (getRecentSetupFiles && getRecentSetupFiles()) {
        auto recents = getRecentSetupFiles();
        auto fname = file.getFullPathName();
        if (auto index = recents->indexOf(fname) >= 0) {
            // move it to the end (most recent)
            recents->move(index, recents->size() - 1);
        } else {
            recents->add(fname);

            // limit it to 12, remove from front (oldest)
            if (recents->size() > 12) {
                recents->remove(0);
            }
        }

        // force regen of file menu
        if (menuBarModel) {
            menuBarModel->menuItemsChanged();
        }
    }

    if (getLastRecentsFolder) {
        if (auto* recentsfolder = getLastRecentsFolder()) {
            *recentsfolder = file.getParentDirectory().getFullPathName();
        }
    }
}

bool SonobusAudioProcessorEditor::saveSettingsToFile(const File& file)
{
    if (!getAudioDeviceManager || !getAudioDeviceManager())
        return false;

    bool usexmlstate = true;

    MemoryBlock data;
    processor.getStateInformationWithOptions(data, false, true, usexmlstate);

    PropertiesFile::Options opts;
    PropertiesFile propfile = PropertiesFile(file, opts);

    std::unique_ptr<XmlElement> xml(getAudioDeviceManager()->createStateXml());
    propfile.setValue("audioSetup", xml.get());

    if (usexmlstate) {
        std::unique_ptr<XmlElement> filtxml =
            juce::parseXML(String::createStringFromData(data.getData(), (int)data.getSize()));
        if (filtxml) {
            propfile.setValue("filterStateXML", filtxml.get());
        }
    } else {
        propfile.setValue("filterState", data.toBase64Encoding());
    }

    if (!propfile.save()) {
        AlertWindow::showMessageBoxAsync(AlertWindow::WarningIcon, TRANS("Error while saving"),
                                         TRANS("Couldn't write to the specified file!"));

        return false;
    }

    addToRecentsSetups(file);

    return true;
}

#pragma mark - ApplicationCommandTarget

enum { MenuFileIndex = 0, MenuEditIndex, MenuRoomIndex, MenuViewIndex };

void SonobusAudioProcessorEditor::getCommandInfo (CommandID cmdID, ApplicationCommandInfo& info) {
    bool useKeybindings = !processor.getDisableKeyboardShortcuts();

    switch (cmdID) {
        case SonoRoomCommandIDs::Undo:
        {
            auto& um = processor.getUndoManager();
            const auto actionName = um.getUndoDescription();
            const auto label = actionName.isNotEmpty()
                                   ? TRANS("Undo") + " " + actionName
                                   : TRANS("Undo");
            info.setInfo(label,
                         actionName.isNotEmpty()
                             ? TRANS("Undo") + ": " + actionName
                             : TRANS("Undo last action"),
                         TRANS("Edit"), 0);
            info.setActive(um.canUndo());
            if (useKeybindings)
                info.addDefaultKeypress('z', ModifierKeys::commandModifier);
            break;
        }
        case SonoRoomCommandIDs::Redo:
        {
            auto& um = processor.getUndoManager();
            const auto actionName = um.getRedoDescription();
            const auto label = actionName.isNotEmpty()
                                   ? TRANS("Redo") + " " + actionName
                                   : TRANS("Redo");
            info.setInfo(label,
                         actionName.isNotEmpty()
                             ? TRANS("Redo") + ": " + actionName
                             : TRANS("Redo last action"),
                         TRANS("Edit"), 0);
            info.setActive(um.canRedo());
            if (useKeybindings) {
                info.addDefaultKeypress('z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier);
#if !JUCE_MAC
                info.addDefaultKeypress('y', ModifierKeys::commandModifier);
#endif
            }
            break;
        }
        case SonoRoomCommandIDs::TogglePiP:
        {
            info.setInfo (TRANS("Picture-in-Picture"),
                          TRANS("Toggle compact always-on-top Picture-in-Picture window"),
                          TRANS("View"), 0);
            info.setActive(roomHome != nullptr);
            info.setTicked(pipActive);
            break;
        }
        case SonobusCommands::MuteAllInput:
            info.setInfo(TRANS("Mute All Input"), TRANS("Toggle Mute all input"), TRANS("Room"), 0);
            info.setActive(true);
            if (useKeybindings) {
                info.addDefaultKeypress ('m', ModifierKeys::noModifiers);
                info.addDefaultKeypress('m', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::MuteAllPeers:
            info.setInfo(TRANS("Mute All Users"), TRANS("Toggle Mute all users"), TRANS("Room"), 0);
            info.setActive(true);
            if (useKeybindings) {
                info.addDefaultKeypress ('u', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::ChatToggle:
            info.setInfo(TRANS("Show/Hide Chat"), TRANS("Show or hide the chat bubble"), TRANS("View"), 0);
            info.setActive(true);
            if (useKeybindings) {
                info.addDefaultKeypress ('y', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::Connect:
            info.setInfo(TRANS("Open Lobby"), TRANS("Browse public rooms and connect to a server"), TRANS("Room"), 0);
            info.setActive(!currConnected || currGroup.isEmpty());
            if (useKeybindings) {
                info.addDefaultKeypress ('n', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::Disconnect:
            info.setInfo(TRANS("Leave Room"), TRANS("Leave Room"), TRANS("Room"), 0);
            info.setActive(currConnected && currGroup.isNotEmpty());
            if (useKeybindings) {
                info.addDefaultKeypress ('d', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::ShowOptions:
            info.setInfo(TRANS("Audio Settings"), TRANS("Open audio device settings"), TRANS("Room"), 0);
            info.setActive(true);
            if (useKeybindings) {
                info.addDefaultKeypress (',', ModifierKeys::commandModifier);
            }
            break;
        case SonobusCommands::CheckForNewVersion:
            info.setInfo(TRANS("Check For New Version"), TRANS("Check for New Version"), TRANS("File"), 0);
            info.setActive(true);
            break;
        case SonobusCommands::CopyGroupLink:
            info.setInfo(TRANS("Copy Room Link"), TRANS("Copy room link to clipboard"), TRANS("Room"), 0);
            info.setActive(currConnected && !currGroup.isEmpty());
            if (useKeybindings) {
                info.addDefaultKeypress ('c', ModifierKeys::commandModifier | ModifierKeys::altModifier);
            }
            break;
        case SonobusCommands::ToggleBuiltInServer:
            info.setInfo(TRANS("Enable Built-In Server (Port 10999)"),
                         TRANS("Start or stop the local built-in AOO connection server"), TRANS("Room"), 0);
            info.setActive(JUCEApplicationBase::isStandaloneApp());
            info.setTicked(processor.isAooServerRunning());
            break;
        default:
            break;
        }
}

void SonobusAudioProcessorEditor::getAllCommands (Array<CommandID>& cmds) {
    cmds.add(SonoRoomCommandIDs::Undo);
    cmds.add(SonoRoomCommandIDs::Redo);
    cmds.add(SonoRoomCommandIDs::TogglePiP);
    cmds.add(SonobusCommands::MuteAllInput);
    cmds.add(SonobusCommands::MuteAllPeers);
    cmds.add(SonobusCommands::ChatToggle);
    cmds.add(SonobusCommands::Connect);
    cmds.add(SonobusCommands::Disconnect);
    cmds.add(SonobusCommands::ShowOptions);
    cmds.add(SonobusCommands::CheckForNewVersion);
    cmds.add(SonobusCommands::CopyGroupLink);
    if (JUCEApplicationBase::isStandaloneApp())
        cmds.add(SonobusCommands::ToggleBuiltInServer);
}

bool SonobusAudioProcessorEditor::perform (const InvocationInfo& info) {
    bool ret = true;

    switch (info.commandID) {
        case SonoRoomCommandIDs::Undo:
        {
            auto& um = processor.getUndoManager();
            const auto actionName = um.getUndoDescription();
            if (um.canUndo() && um.undo()) {
                updateState(false);
                if (menuBarModel)
                    menuBarModel->menuItemsChanged();
                commandManager.commandStatusChanged();
                AccessibilityHandler::postAnnouncement(
                    actionName.isNotEmpty() ? TRANS("Undid: ") + actionName
                                            : TRANS("Undid last action"),
                    AccessibilityHandler::AnnouncementPriority::medium);
            } else {
                ret = false;
            }
            break;
        }
        case SonoRoomCommandIDs::Redo:
        {
            auto& um = processor.getUndoManager();
            const auto actionName = um.getRedoDescription();
            if (um.canRedo() && um.redo()) {
                updateState(false);
                if (menuBarModel)
                    menuBarModel->menuItemsChanged();
                commandManager.commandStatusChanged();
                AccessibilityHandler::postAnnouncement(
                    actionName.isNotEmpty() ? TRANS("Redid: ") + actionName
                                            : TRANS("Redid last action"),
                    AccessibilityHandler::AnnouncementPriority::medium);
            } else {
                ret = false;
            }
            break;
        }
        case SonoRoomCommandIDs::TogglePiP:
        {
            if (roomHome != nullptr)
                setPiPMode(!pipActive);
            break;
        }
        case SonobusCommands::MuteAllInput: {
            auto* param = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMainSendMute);
            if (param)
                param->setValueNotifyingHost(param->getValue() > 0.5f ? 0.0f : 1.0f);
            break;
        }
        case SonobusCommands::MuteAllPeers: {
            auto* param = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMainRecvMute);
            if (param)
                param->setValueNotifyingHost(param->getValue() > 0.5f ? 0.0f : 1.0f);
            break;
        }
        case SonobusCommands::ChatToggle: {
            toggleSimpleRoomChat();
            break;
        }
        case SonobusCommands::Connect: {
            openLobbyDrawer(false);
            break;
        }
        case SonobusCommands::Disconnect: {
            cancelPendingRoomRebuild();
            const bool hadActiveRecording = processor.isRecordingToFile();
            processor.disconnectFromServer();
            if (!hadActiveRecording)
                showRoomChip({});
            updateState();
            break;
        }
        case SonobusCommands::ShowOptions: {
            showAudioSettings();
            break;
        }
        case SonobusCommands::CheckForNewVersion: {
            LatestVersionCheckerAndUpdater::getInstance()->checkForNewVersion(true);
            break;
        }
        case SonobusCommands::CopyGroupLink: {
            const auto text = roomShareText();
            if (text.isNotEmpty()) {
                SystemClipboard::copyTextToClipboard(text);
                showRoomChip(TRANS("Link copied."));
            }
            break;
        }
        case SonobusCommands::ToggleBuiltInServer: {
            if (JUCEApplicationBase::isStandaloneApp()) {
                const bool enable = !processor.isAooServerRunning();
                processor.setAooServerEnabled(enable);
                if (enable) {
                    if (processor.isAooServerRunning())
                        showRoomChip(TRANS("Built-in server started (port 10999)."), roomstatus::Severity::Info);
                    else
                        showRoomChip(
                            TRANS("Failed to start built-in server (port 10999)."), roomstatus::Severity::Error,
                            {TRANS("Retry"), [safe = Component::SafePointer<SonobusAudioProcessorEditor>(this)] {
                                 if (!safe)
                                     return;
                                 safe->processor.setAooServerEnabled(true);
                                 if (safe->processor.isAooServerRunning())
                                     safe->showRoomChip(TRANS("Built-in server started (port 10999)."),
                                                        roomstatus::Severity::Info);
                                 else
                                     safe->showRoomChip(TRANS("Failed to start built-in server (port 10999)."),
                                                        roomstatus::Severity::Error);
                                 if (safe->menuBarModel)
                                     safe->menuBarModel->menuItemsChanged();
                                 safe->commandManager.commandStatusChanged();
                             }});
                } else {
                    showRoomChip(TRANS("Built-in server stopped."));
                }
                if (menuBarModel)
                    menuBarModel->menuItemsChanged();
                commandManager.commandStatusChanged();
            }
            break;
        }
        case StandardApplicationCommandIDs::quit: {
            if (JUCEApplicationBase::isStandaloneApp()) {
                if (requestedQuit())
                    JUCEApplicationBase::quit();
            } else {
                ret = false;
            }
            break;
        }
        default:
            ret = false;
            break;
    }

    return ret;
}

#pragma MenuBarModel

StringArray SonobusAudioProcessorEditor::SonobusMenuBarModel::getMenuBarNames()
{
    return StringArray(TRANS("File"), TRANS("Edit"), TRANS("Room"), TRANS("View"));
}

PopupMenu SonobusAudioProcessorEditor::SonobusMenuBarModel::getMenuForIndex (int topLevelMenuIndex, const String& /*menuName*/)
{
    PopupMenu retval;

    switch (topLevelMenuIndex) {
    case MenuFileIndex:
        retval.addCommandItem(&parent.commandManager, SonobusCommands::CheckForNewVersion);
#if (JUCE_WINDOWS || JUCE_LINUX)
        retval.addSeparator();
        retval.addCommandItem(&parent.commandManager, StandardApplicationCommandIDs::quit);
#endif
            break;
        case MenuEditIndex:
            retval.addCommandItem (&parent.commandManager, SonoRoomCommandIDs::Undo);
            retval.addCommandItem (&parent.commandManager, SonoRoomCommandIDs::Redo);
            break;
        case MenuRoomIndex:
            retval.addCommandItem (&parent.commandManager, SonobusCommands::Connect);
            retval.addCommandItem (&parent.commandManager, SonobusCommands::Disconnect);
            retval.addSeparator();
            retval.addCommandItem (&parent.commandManager, SonobusCommands::MuteAllInput);
            retval.addCommandItem (&parent.commandManager, SonobusCommands::MuteAllPeers);
            retval.addSeparator();
            retval.addCommandItem (&parent.commandManager, SonobusCommands::CopyGroupLink);
            retval.addCommandItem(&parent.commandManager, SonobusCommands::ShowOptions);
            if (JUCEApplicationBase::isStandaloneApp()) {
                retval.addSeparator();
                retval.addCommandItem(&parent.commandManager, SonobusCommands::ToggleBuiltInServer);
            }
            break;
        case MenuViewIndex:
            retval.addCommandItem(&parent.commandManager, SonobusCommands::ChatToggle);
            if (parent.roomHome != nullptr) {
                retval.addSeparator();
                retval.addCommandItem(&parent.commandManager, SonoRoomCommandIDs::TogglePiP);
            }
            break;
    }

    return retval;
}

void SonobusAudioProcessorEditor::SonobusMenuBarModel::menuItemSelected (int menuItemID, int topLevelMenuIndex)
{
#if JUCE_MAC
    if (topLevelMenuIndex == -1) {
        switch (menuItemID) {
            case 1:
                // about
                break;
            case 2:
                parent.commandManager.invokeDirectly(SonobusCommands::ShowOptions, true);
                break;
        }
    }
#endif
}
