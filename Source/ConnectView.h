// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2021 Jesse Chappell


#pragma once

#include "JuceHeader.h"

#include "SonobusPluginProcessor.h"
#include "SonoLookAndFeel.h"
#include "SonoTextButton.h"
#include "SonoDrawableButton.h"
#include "GenericItemChooser.h"

class ConnectView : public Component,
                    public Button::Listener,
                    public GenericItemChooser::Listener,
                    public TextEditor::Listener,
                    public MultiTimer
{
public:
    ConnectView(SonobusAudioProcessor& proc, AooServerConnectionInfo & info);
    virtual ~ConnectView();


    class Listener {
    public:
        virtual ~Listener() {}
        virtual void connectionsChanged(ConnectView *comp) {}
    };

    void addListener(Listener * listener) { listeners.add(listener); }
    void removeListener(Listener * listener) { listeners.remove(listener); }

    void timerCallback(int timerid) override;

    void buttonClicked (Button* buttonThatWasClicked) override;

    void textEditorReturnKeyPressed (TextEditor&) override;
    void textEditorEscapeKeyPressed (TextEditor&) override;
    void textEditorTextChanged (TextEditor&) override;
    void textEditorFocusLost (TextEditor&) override;

    void visibilityChanged () override;

    juce::Rectangle<int> getMinimumContentBounds() const;

    void grabInitialFocus();
    void escapePressed();

    void updateState();
    void updateLayout();

    void paint(Graphics & g) override;
    void resized() override;

    void showPopTip(const String & message, int timeoutMs, Component * target, int maxwidth=100);

    void connectTabChanged (int newCurrentTabIndex);

    void connectWithInfo(const AooServerConnectionInfo & info, bool allowEmptyGroup = false);

    bool handleSonobusURL(const URL & url, AooServerConnectionInfo& info);

    bool attemptToPasteConnectionFromClipboard(AooServerConnectionInfo& info, bool explicitPaste);
    void showPastedConnection(const AooServerConnectionInfo& info);
    bool copyInfoToClipboard(bool singleURL=false, String * retmessage = nullptr);

    void showActiveGroupTab();
    void showPrivateGroupTab();
    void showPublicGroupTab();
    void showRecentsTab();

    String getServerHostText() const { return mServerHostEditor->getText(); }

    bool getServerGroupAndPasswordText(String & retgroup, String & retpass) const;

    void updateRecents();

    void updateServerStatusLabel(const String & mesg, bool mainonly);
    void updateServerFieldsFromConnectionInfo();
    void setUsernameFields(const String& name);

    void updatePublicGroups();
    void lobbyConnected();
    void lobbyDisconnected();
    void lobbyRoomJoined();
    void refreshLobby(bool resubscribe = false);
    void publicGroupWatchReply();
    bool isLobbyRoomRequest() const { return lobbyRoomRequest; }
    void resetPrivateGroupLabels();
    void groupJoinFailed();

protected:

    void configEditor(TextEditor *editor, bool passwd = false);
    void configServerLabel(Label *label);

    void publicGroupLogin(bool quickMatch = false);
    void finishQuickMatch();
    bool readLobbyConnectionInfo(AooServerConnectionInfo& info);
    bool hasLobbySession(const AooServerConnectionInfo& info) const;
    void joinLobbyRoom(AooServerConnectionInfo info);
    void updatePrivateServerFields(const AooServerConnectionInfo& info);
    void showAdvancedMenu();


    SonobusAudioProcessor& processor;

    ListenerList<Listener> listeners;

    AooServerConnectionInfo & currConnectionInfo;
    bool privateFormHasInvite = false;
    bool privateFormUsesPublicInvite = false;
    bool quickMatchPending = false;
    bool lobbyRoomRequest = false;
    unsigned int connectRequestId = 0;
    bool currConnected = false;

    bool firstTimeConnectShow = true;

    std::unique_ptr<Label> mLocalAddressStaticLabel;
    std::unique_ptr<TextEditor> mLocalAddressLabel;

    std::unique_ptr<TextButton> mDirectConnectButton;
    std::unique_ptr<ToggleButton> mAllowDirectInvitesButton;

    std::unique_ptr<Label> mRemoteAddressStaticLabel;
    std::unique_ptr<TextEditor> mAddRemoteHostEditor;
    std::unique_ptr<Label> mDirectConnectDescriptionLabel;
    std::unique_ptr<TextButton> mServerConnectButton;
    std::unique_ptr<Label> mServerHostStaticLabel;
    std::unique_ptr<TextEditor> mServerHostEditor;

    std::unique_ptr<Label> mPublicServerHostStaticLabel;
    std::unique_ptr<TextEditor> mPublicServerHostEditor;
    std::unique_ptr<TextEditor> mPublicServerUsernameEditor;
    std::unique_ptr<Label> mPublicServerStatusInfoLabel;
    std::unique_ptr<Label> mPublicServerUserStaticLabel;
    std::unique_ptr<GroupComponent> mPublicGroupComponent;
    std::unique_ptr<TextButton> mLobbySignInButton;
    std::unique_ptr<TextButton> mQuickMatchButton;
    std::unique_ptr<TextButton> mPublicServerAddGroupButton;
    std::unique_ptr<TextEditor> mPublicServerGroupEditor;
    std::unique_ptr<TextEditor> mLobbyRoomPasswordEditor;


    std::unique_ptr<Label> mServerUserStaticLabel;
    std::unique_ptr<TextEditor> mServerUsernameEditor;
    std::unique_ptr<Label> mServerUserPassStaticLabel;
    std::unique_ptr<TextEditor> mServerUserPasswordEditor;

    std::unique_ptr<Label> mServerGroupStaticLabel;
    std::unique_ptr<TextEditor> mServerGroupEditor;
    std::unique_ptr<Label> mServerGroupPassStaticLabel;
    std::unique_ptr<TextEditor> mServerGroupPasswordEditor;
    std::unique_ptr<SonoDrawableButton> mServerGroupPasswordShowButton;

    std::unique_ptr<SonoDrawableButton> mServerGroupRandomButton;
    std::unique_ptr<SonoDrawableButton> mServerPasteButton;
    std::unique_ptr<SonoDrawableButton> mServerCopyButton;
    std::unique_ptr<SonoDrawableButton> mServerShareButton;
    std::unique_ptr<Label> mServerAudioInfoLabel;


    std::unique_ptr<Label> mServerStatusLabel;
    std::unique_ptr<Label> mServerInfoLabel;
    std::unique_ptr<Label> mMainStatusLabel;

    std::unique_ptr<TabbedComponent> mConnectTab;
    std::unique_ptr<Component> mDirectConnectContainer;
    std::unique_ptr<Viewport> mServerConnectViewport;
    std::unique_ptr<Component> mServerConnectContainer;
    std::unique_ptr<Viewport> mPublicServerConnectViewport;
    std::unique_ptr<Component> mPublicServerConnectContainer;
    std::unique_ptr<Component> mRecentsContainer;
    std::unique_ptr<GroupComponent> mRecentsGroup;

    std::unique_ptr<DrawableRectangle> mConnectComponentBg;
    std::unique_ptr<Label> mConnectTitle;
    std::unique_ptr<SonoDrawableButton> mConnectCloseButton;
    std::unique_ptr<TextButton> mConnectMenuButton;

    std::unique_ptr<TabbedComponent> mSettingsTab;

    WeakReference<Component> directConnectCalloutBox;


    class RecentsListModel : public ListBoxModel
    {
    public:
        RecentsListModel(ConnectView * parent_);
        int getNumRows() override;
        String getNameForRow (int rowNumber) override;
        void deleteKeyPressed (int) override;
        void returnKeyPressed (int) override;

        void     paintListBoxItem (int rowNumber, Graphics &g, int width, int height, bool rowIsSelected) override;
        void listBoxItemClicked (int rowNumber, const MouseEvent& e) override;
        void selectedRowsChanged(int lastRowSelected) override;

        void updateState();

    protected:
        ConnectView * parent;

        Image groupImage;
        Image personImage;
        std::unique_ptr<Drawable> removeImage;

        int cachedWidth = 0;
        int removeButtonX = 0;

        Array<AooServerConnectionInfo> recents;
    };
    RecentsListModel recentsListModel;
    Font recentsGroupFont{FontOptions{}};
    Font recentsNameFont{FontOptions{}};
    Font recentsInfoFont{FontOptions{}};

    std::unique_ptr<ListBox> mRecentsListBox;
    std::unique_ptr<SonoTextButton> mClearRecentsButton;

    // public groups stuff
    class PublicGroupsListModel : public ListBoxModel
    {
    public:
        PublicGroupsListModel(ConnectView * parent_);
        int getNumRows() override;
        void paintListBoxItem (int rowNumber, Graphics &g, int width, int height, bool rowIsSelected) override;
        void listBoxItemClicked (int rowNumber, const MouseEvent& e) override;
        void selectedRowsChanged(int lastRowSelected) override;
        String getNameForRow (int rowNumber) override;
        void returnKeyPressed (int) override;

        void updateState();
        bool quickMatch();

    protected:
        ConnectView * parent;

        void groupSelected(int rowsel);
        void joinRoom(const AooPublicGroupInfo& room);

        Image groupImage;

        Array<AooPublicGroupInfo> groups;
        Array<AooPublicGroupInfo> visibleGroups;
    };
    PublicGroupsListModel publicGroupsListModel;

    std::unique_ptr<ListBox> mPublicGroupsListBox;
    std::unique_ptr<TextEditor> mPublicRoomSearchEditor;


    // layout boxes
    FlexBox mainBox;

    FlexBox serverBox;
    FlexBox servStatusBox;
    FlexBox servGroupBox;
    FlexBox servGroupPassBox;
    FlexBox servUserBox;
    FlexBox servUserPassBox;
    //FlexBox inputBox;
    FlexBox servAddressBox;
    FlexBox servButtonBox;
    FlexBox localAddressBox;
    FlexBox addressBox;
    FlexBox remoteBox;

    FlexBox publicGroupsBox;
    bool compactLobbyLayout = false;
    FlexBox publicServAddressBox;
    FlexBox publicServUserBox;
    FlexBox publicServActionsBox;
    FlexBox publicAddGroupBox;

    FlexBox connectMainBox;
    FlexBox connectHorizBox;
    FlexBox connectTitleBox;

    FlexBox connectBox;

    FlexBox recentsBox;
    FlexBox clearRecentsBox;

    int minHeight;

    // keep this down here, so it gets destroyed early
    std::unique_ptr<BubbleMessageComponent> popTip;

    ScopedMessageBox mScopedShareBox;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConnectView)

};
