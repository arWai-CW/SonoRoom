// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <JuceHeader.h>

#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

#include <functional>

class RoomLobbyView final : public juce::Component, private juce::TextEditor::Listener, private juce::MultiTimer
{
public:
    enum class Tab { publicLobby = 0, privateRoom = 1, recents = 2 };

    enum class FieldError {
        none,
        publicRoomName,
        privateRoomName,
        publicUsername,
        privateUsername,
        publicServer,
        privateServer,
        lobbyPassword,
        privatePassword
    };

    RoomLobbyView(SonobusAudioProcessor& proc, AooServerConnectionInfo& info);
    ~RoomLobbyView() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void mouseDown(const juce::MouseEvent& e) override;
    bool keyPressed(const juce::KeyPress& key) override;

    int getPreferredHeight() const;
    void refreshLocalizedText();
    void refreshLiveModeDisplay();
    void updateState();
    void updateServerFieldsFromConnectionInfo();
    void setUsernameFields(const juce::String& name);
    void updateServerStatusLabel(const juce::String& mesg, bool isError = false);
    void updatePublicGroups();
    void updateRecents();
    void refreshLobby(bool resubscribe = false);
    void lobbyConnected();
    void lobbyDisconnected();
    void lobbyRoomJoined();
    void publicGroupWatchReply();
    void groupJoinFailed(bool isLobbyRoom);
    void showTab(Tab tab);
    void showActiveGroupTab();
    void highlightFieldError(FieldError err);
    void clearFieldErrors();
    void grabInitialFocus();

    std::function<void(const AooServerConnectionInfo&, bool allowEmptyGroup, bool isLobbyRoomRequest)>
        onConnectWithInfo;
    std::function<void(bool)> onLobbyRoomRequestChanged;
    std::function<void(const juce::String&)> onServerAddressChanged;
    std::function<void(const juce::String&)> onUsernameChanged;
    std::function<void()> onRequestClose;
    std::function<void(int)> onPreferredHeightChanged;

private:
    enum class PublicStatusKind {
        signInPrompt,
        signedIn,
        joinedRoom,
        lookingForRoom,
        signingIn,
        noRoomsWithSpace,
        custom
    };

    enum class PrivateStatusKind { defaultInfo, pastedReady, copied, custom };

    class TabButton final : public juce::Button
    {
    public:
        TabButton();
        void setActive(bool activeIn);
        void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;

    private:
        bool active = false;
    };

    class CollapsibleHeaderButton final : public juce::Button
    {
    public:
        CollapsibleHeaderButton();
        void setExpanded(bool expandedIn);
        void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;

    private:
        bool expanded = false;
    };

    class PublicGroupsListModel final : public juce::ListBoxModel
    {
    public:
        explicit PublicGroupsListModel(RoomLobbyView& ownerIn);
        int getNumRows() override;
        void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
        void listBoxItemClicked(int rowNumber, const juce::MouseEvent&) override;
        juce::String getNameForRow(int rowNumber) override;
        void returnKeyPressed(int rowNumber) override;

        void updateState();
        bool quickMatch();
        bool isEmpty() const { return visibleGroups.isEmpty(); }

    private:
        void groupSelected(int rowNumber);
        void joinRoom(const AooPublicGroupInfo& room);

        RoomLobbyView& owner;
        juce::Array<AooPublicGroupInfo> groups;
        juce::Array<AooPublicGroupInfo> visibleGroups;
    };

    class RecentsListModel final : public juce::ListBoxModel
    {
    public:
        explicit RecentsListModel(RoomLobbyView& ownerIn);
        int getNumRows() override;
        juce::String getNameForRow(int rowNumber) override;
        void deleteKeyPressed(int rowNumber) override;
        void returnKeyPressed(int rowNumber) override;
        void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
        void listBoxItemClicked(int rowNumber, const juce::MouseEvent& e) override;

        void updateState();
        bool isEmpty() const { return recents.isEmpty(); }

    private:
        RoomLobbyView& owner;
        juce::Array<AooServerConnectionInfo> recents;
        int removeButtonX = 0;
    };

    void timerCallback(int timerId) override;
    void textEditorReturnKeyPressed(juce::TextEditor& ed) override;
    void textEditorEscapeKeyPressed(juce::TextEditor& ed) override;
    void textEditorTextChanged(juce::TextEditor& ed) override;

    juce::String displayServerText(const juce::String& raw) const;
    juce::String displayRoomCodeText(const juce::String& raw) const;
    juce::String sanitizeLiveText(const juce::String& text) const;
    void configureEditor(juce::TextEditor& ed, bool isPassword = false);
    void configureFieldLabel(juce::Label& label);
    void setEditorError(juce::TextEditor& ed, bool hasError);
    void setPublicStatus(PublicStatusKind kind, const juce::String& customText = {}, bool isError = false);
    void setPrivateStatus(PrivateStatusKind kind, const juce::String& customText = {}, bool isError = false);
    void refreshStatusText();
    void updateTabVisibility();
    void notifyPreferredHeight();

    bool readLobbyConnectionInfo(AooServerConnectionInfo& info);
    bool hasLobbySession(const AooServerConnectionInfo& info) const;
    void publicGroupLogin(bool quickMatch = false);
    void finishQuickMatch();
    void joinLobbyRoom(AooServerConnectionInfo info);
    void submitPrivateRoomJoin();
    void submitLobbyCreateJoin();
    void submitDirectConnect();
    bool attemptToPasteConnectionFromClipboard(AooServerConnectionInfo& info, bool explicitPaste);
    void showPastedConnection(const AooServerConnectionInfo& info);
    bool copyInfoToClipboard();
    void updatePrivateServerFields(const AooServerConnectionInfo& info);
    void refreshLocalAddress();

    SonobusAudioProcessor& processor;
    AooServerConnectionInfo& currConnectionInfo;

    Tab activeTab = Tab::publicLobby;
    bool directSectionExpanded = false;
    bool privateFormHasInvite = false;
    bool privateFormUsesPublicInvite = false;
    bool quickMatchPending = false;
    bool passwordVisible = false;
    juce::String rawPublicServer;
    juce::String rawPrivateServer;
    juce::String rawLocalAddress;
    juce::String rawRemoteHost;

    PublicStatusKind publicStatusKind = PublicStatusKind::signInPrompt;
    juce::String publicStatusCustom;
    bool publicStatusIsError = false;

    PrivateStatusKind privateStatusKind = PrivateStatusKind::defaultInfo;
    juce::String privateStatusCustom;
    bool privateStatusIsError = false;

    // Segmented tab bar
    TabButton publicTabButton;
    TabButton privateTabButton;
    TabButton recentsTabButton;

    // Public Lobby tab controls
    juce::Label publicServerLabel;
    juce::TextEditor publicServerEditor;
    juce::Label publicUsernameLabel;
    juce::TextEditor publicUsernameEditor;
    roomstyle::RoomButton signInButton{roomstyle::RoomButton::Style::pill};
    roomstyle::RoomButton quickMatchButton{roomstyle::RoomButton::Style::primary};
    juce::Label publicStatusLabel;
    juce::Label publicRoomsHeaderLabel;
    juce::TextEditor publicSearchEditor;
    PublicGroupsListModel publicGroupsModel;
    juce::ListBox publicGroupsListBox{"publicgroupslist"};
    juce::Label publicEmptyLabel;
    juce::TextEditor publicRoomNameEditor;
    juce::TextEditor lobbyPasswordEditor;
    roomstyle::RoomButton createJoinButton{roomstyle::RoomButton::Style::primary};

    // Private Room tab controls
    juce::Label privateStatusLabel;
    juce::Label privateRoomLabel;
    juce::TextEditor privateRoomEditor;
    roomstyle::RoomButton randomizeRoomButton{roomstyle::RoomButton::Style::pill};
    juce::Label privatePasswordLabel;
    juce::TextEditor privatePasswordEditor;
    roomstyle::RoomButton showPasswordButton{roomstyle::RoomButton::Style::pill};
    juce::Label privateUsernameLabel;
    juce::TextEditor privateUsernameEditor;
    juce::Label privateServerLabel;
    juce::TextEditor privateServerEditor;
    roomstyle::RoomButton joinPrivateButton{roomstyle::RoomButton::Style::primary};
    roomstyle::RoomButton pasteInviteButton{roomstyle::RoomButton::Style::pill};
    roomstyle::RoomButton copyInviteButton{roomstyle::RoomButton::Style::pill};

    // Recents tab controls
    RecentsListModel recentsModel;
    juce::ListBox recentsListBox{"recentslist"};
    juce::Label recentsEmptyLabel;
    roomstyle::RoomButton clearRecentsButton{roomstyle::RoomButton::Style::danger};
    juce::Label recentsConfirmLabel;
    roomstyle::RoomButton clearRecentsConfirmButton{roomstyle::RoomButton::Style::danger};
    roomstyle::RoomButton clearRecentsCancelButton{roomstyle::RoomButton::Style::ghost};
    juce::Label recentsAutoClearNoteLabel;
    juce::Label recentsRejoinNoteLabel;
    bool recentsClearConfirmPending = false;

    // Audio relay & privacy disclosure
    juce::Label audioInfoLabel;

    // Collapsible Direct Connect & Security section
    CollapsibleHeaderButton directSectionHeader;
    juce::Label directDescriptionLabel;
    juce::Label localAddressLabel;
    juce::TextEditor localAddressEditor;
    juce::Label remoteHostLabel;
    juce::TextEditor remoteHostEditor;
    roomstyle::RoomButton directConnectButton{roomstyle::RoomButton::Style::pill};
    juce::ToggleButton allowDirectInvitesToggle;
    juce::Label directSecurityNoteLabel;

    // Cached layout regions for card painting
    juce::Rectangle<int> tabBarBounds;
    juce::Rectangle<int> publicListCardBounds;
    juce::Rectangle<int> recentsCardBounds;
    juce::Rectangle<int> audioInfoCardBounds;
    juce::Rectangle<int> directSectionCardBounds;

    static constexpr int quickMatchTimerId = 1;
    static constexpr int recentsConfirmTimerId = 2;

    void beginRecentsClearConfirmation();
    bool cancelRecentsClearConfirmation();
    void refreshRecentsConfirmUi();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RoomLobbyView)
};
