// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "RoomLobbyView.h"

#include "RoomInvite.h"
#include "RoomLiveMode.h"
#include "RoomServerAddress.h"

#include <algorithm>

namespace
{
constexpr int kMaxLobbyRoomMembers = MAX_PEERS + 1;

juce::String makeRandomRoomName()
{
    static constexpr const char* adjectives[] = {
        "Amber",  "Bright", "Calm",   "Clear",  "Crisp", "Deep",   "Echo",   "Fine",  "Gentle", "Golden", "Hollow",
        "Indigo", "Kind",   "Lively", "Mellow", "Mint",  "North",  "Open",   "Quiet", "Rapid",  "Silver", "Smooth",
        "Soft",   "Solar",  "Steady", "Sunny",  "Swift", "Timber", "Velvet", "Warm",  "Wild",   "Winter",
    };
    static constexpr const char* nouns[] = {
        "Atelier", "Beacon", "Bridge",  "Cabin",  "Chamber", "Chorus", "Cloud",    "Cove",
        "Drift",   "Field",  "Garden",  "Groove", "Harbor",  "Haven",  "Hollow",   "Lagoon",
        "Loft",    "Meadow", "Mirror",  "Oasis",  "Orbit",   "Parlor", "Pavilion", "Porch",
        "Quarry",  "Ridge",  "Session", "Signal", "Studio",  "Summit", "Terrace",  "Valley",
    };
    auto& rng = juce::Random::getSystemRandom();
    return juce::String(adjectives[rng.nextInt(juce::numElementsInArray(adjectives))]) + " " +
           juce::String(nouns[rng.nextInt(juce::numElementsInArray(nouns))]);
}

juce::String connectionHostText(const AooServerConnectionInfo& info)
{
    return RoomServerAddress::Address{info.serverHost, info.serverPort}.toString();
}

juce::String utf8(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

juce::String roomCapacityText(const AooPublicGroupInfo& room)
{
    juce::String text;
    text << room.activeCount << " / " << kMaxLobbyRoomMembers;
    if (room.activeCount >= kMaxLobbyRoomMembers)
        text << "  " << TRANS("Full");
    return text;
}

juce::String audioRelayDisclosureText()
{
    return TRANS("Audio is sent directly between peers when possible, and automatically falls back to UDP relay "
                 "through your connection server if strict NAT blocks direct connections. Audio streams are "
                 "unencrypted.");
}

juce::String directConnectDescriptionText()
{
    return TRANS("Connect directly to other SonoRoom instances on your local network using their advertised local "
                 "address. Using a private room is recommended for most sessions.");
}

juce::String directInviteTooltipText()
{
    return TRANS("Off by default for security. Enable only when expecting direct P2P invites on your local network.");
}
} // namespace

// ============================================================================
// TabButton
// ============================================================================
RoomLobbyView::TabButton::TabButton() : juce::Button("tab")
{
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void RoomLobbyView::TabButton::setActive(bool activeIn)
{
    if (active != activeIn) {
        active = activeIn;
        repaint();
    }
}

void RoomLobbyView::TabButton::paintButton(juce::Graphics& g, bool hovered, bool pressed)
{
    auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    const float radius = 8.0f;

    if (active) {
        auto fill = pressed   ? roomstyle::violetDeep.darker(0.08f)
                    : hovered ? roomstyle::violetDeepHover
                              : roomstyle::violetDeep;
        g.setColour(fill);
        g.fillRoundedRectangle(bounds, radius);
    } else if (hovered || pressed) {
        g.setColour(roomstyle::surfaceHigh.withAlpha(pressed ? 0.95f : 0.75f));
        g.fillRoundedRectangle(bounds, radius);
    }

    if (roomstyle::shouldDrawFocusRing(*this)) {
        g.setColour(roomstyle::focusRing);
        g.drawRoundedRectangle(bounds.reduced(1.0f), juce::jmax(2.0f, radius - 1.0f), 2.0f);
    }

    g.setColour(active ? roomstyle::textPrimary : (hovered ? roomstyle::textPrimary : roomstyle::textSecondary));
    g.setFont(roomstyle::roomFont(13.0f, active ? juce::Font::bold : juce::Font::plain));
    g.drawFittedText(getButtonText(), bounds.reduced(6.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1);
}

// ============================================================================
// CollapsibleHeaderButton
// ============================================================================
RoomLobbyView::CollapsibleHeaderButton::CollapsibleHeaderButton() : juce::Button("directSectionHeader")
{
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::PointingHandCursor);
}

void RoomLobbyView::CollapsibleHeaderButton::setExpanded(bool expandedIn)
{
    if (expanded != expandedIn) {
        expanded = expandedIn;
        repaint();
    }
}

void RoomLobbyView::CollapsibleHeaderButton::paintButton(juce::Graphics& g, bool hovered, bool pressed)
{
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    const float radius = 10.0f;

    auto fill = pressed   ? roomstyle::surfaceHigh.brighter(0.06f)
                : hovered ? roomstyle::surfaceHigh
                          : roomstyle::surface;
    g.setColour(fill);
    g.fillRoundedRectangle(bounds, radius);
    g.setColour(hovered ? roomstyle::edgeControl : roomstyle::edge);
    g.drawRoundedRectangle(bounds, radius, 1.0f);

    if (roomstyle::shouldDrawFocusRing(*this)) {
        g.setColour(roomstyle::focusRing);
        g.drawRoundedRectangle(bounds.reduced(1.0f), radius - 1.0f, 2.0f);
    }

    // Chevron on the right
    const float cx = bounds.getRight() - 18.0f;
    const float cy = bounds.getCentreY();
    juce::Path chevron;
    if (expanded) {
        chevron.startNewSubPath(cx - 4.5f, cy - 2.0f);
        chevron.lineTo(cx, cy + 2.5f);
        chevron.lineTo(cx + 4.5f, cy - 2.0f);
    } else {
        chevron.startNewSubPath(cx - 2.0f, cy - 4.5f);
        chevron.lineTo(cx + 2.5f, cy);
        chevron.lineTo(cx - 2.0f, cy + 4.5f);
    }
    g.setColour(roomstyle::textSecondary);
    g.strokePath(chevron, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setColour(roomstyle::textPrimary);
    g.setFont(roomstyle::roomFont(13.0f, juce::Font::bold));
    auto textArea = bounds.reduced(12.0f, 0.0f).withTrimmedRight(24.0f);
    g.drawFittedText(getButtonText(), textArea.toNearestInt(), juce::Justification::centredLeft, 1);
}

// ============================================================================
// PublicGroupsListModel
// ============================================================================
RoomLobbyView::PublicGroupsListModel::PublicGroupsListModel(RoomLobbyView& ownerIn) : owner(ownerIn) {}

void RoomLobbyView::PublicGroupsListModel::updateState()
{
    owner.processor.getPublicGroupInfos(groups);
    std::sort(groups.begin(), groups.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.activeCount != rhs.activeCount)
            return lhs.activeCount > rhs.activeCount;
        const auto byName = lhs.groupName.compareIgnoreCase(rhs.groupName);
        return byName != 0 ? byName < 0 : lhs.groupName.compare(rhs.groupName) < 0;
    });

    const auto query = owner.publicSearchEditor.getText().trim();
    visibleGroups.clearQuick();
    for (const auto& room : groups) {
        if (query.isEmpty() || room.groupName.containsIgnoreCase(query))
            visibleGroups.add(room);
    }
}

int RoomLobbyView::PublicGroupsListModel::getNumRows()
{
    return visibleGroups.size();
}

void RoomLobbyView::PublicGroupsListModel::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height,
                                                            bool rowIsSelected)
{
    if (!juce::isPositiveAndBelow(rowNumber, visibleGroups.size()))
        return;

    const auto& info = visibleGroups.getReference(rowNumber);
    const bool isCurrent =
        owner.processor.isConnectedToServer() && info.groupName == owner.processor.getCurrentJoinedGroup();
    const bool isFull = info.activeCount >= kMaxLobbyRoomMembers;

    auto rowBounds = juce::Rectangle<int>(0, 0, width, height);
    if (isCurrent) {
        g.setColour(roomstyle::violetDeep.withAlpha(0.45f));
        g.fillRoundedRectangle(rowBounds.reduced(4, 2).toFloat(), 8.0f);
    } else if (rowIsSelected) {
        g.setColour(roomstyle::surfaceHigh);
        g.fillRoundedRectangle(rowBounds.reduced(4, 2).toFloat(), 8.0f);
    }

    g.setColour(roomstyle::edge);
    g.fillRect(10, height - 1, juce::jmax(0, width - 20), 1);

    auto area = rowBounds.reduced(12, 0);
    auto countArea = area.removeFromRight(juce::jmin(area.getWidth() / 2, 100));

    // Active status dot
    const float dotSize = 7.0f;
    g.setColour(isCurrent ? roomstyle::greenSpeak : (isFull ? roomstyle::redMutedText : roomstyle::violetAccent));
    g.fillEllipse((float)area.getX(), area.getCentreY() - dotSize * 0.5f, dotSize, dotSize);
    area.removeFromLeft(14);

    g.setColour(roomstyle::textPrimary);
    g.setFont(roomstyle::roomFont(13.5f, isCurrent ? juce::Font::bold : juce::Font::plain));
    g.drawFittedText(info.groupName, area, juce::Justification::centredLeft, 1);

    g.setColour(isFull ? roomstyle::redMutedText : roomstyle::textSecondary);
    g.setFont(roomstyle::roomFont(12.5f));
    g.drawFittedText(roomCapacityText(info), countArea, juce::Justification::centredRight, 1);
}

juce::String RoomLobbyView::PublicGroupsListModel::getNameForRow(int rowNumber)
{
    if (juce::isPositiveAndBelow(rowNumber, visibleGroups.size())) {
        const auto& room = visibleGroups.getReference(rowNumber);
        return room.groupName + ", " + roomCapacityText(room);
    }
    return ListBoxModel::getNameForRow(rowNumber);
}

void RoomLobbyView::PublicGroupsListModel::returnKeyPressed(int rowNumber)
{
    groupSelected(rowNumber);
}

void RoomLobbyView::PublicGroupsListModel::listBoxItemClicked(int rowNumber, const juce::MouseEvent&)
{
    groupSelected(rowNumber);
}

void RoomLobbyView::PublicGroupsListModel::groupSelected(int rowNumber)
{
    if (juce::isPositiveAndBelow(rowNumber, visibleGroups.size()))
        joinRoom(visibleGroups.getReference(rowNumber));
}

void RoomLobbyView::PublicGroupsListModel::joinRoom(const AooPublicGroupInfo& room)
{
    if (room.activeCount >= kMaxLobbyRoomMembers) {
        owner.setPublicStatus(PublicStatusKind::custom, TRANS("This room is full. Choose another room."), true);
        return;
    }
    AooServerConnectionInfo info;
    if (!owner.readLobbyConnectionInfo(info))
        return;
    if (!owner.hasLobbySession(info) || !owner.processor.getWatchPublicGroups()) {
        owner.setPublicStatus(PublicStatusKind::custom, TRANS("Sign in to refresh the room list first."), true);
        return;
    }

    info.groupName = room.groupName;
    info.groupIsPublic = true;
    owner.joinLobbyRoom(info);
}

bool RoomLobbyView::PublicGroupsListModel::quickMatch()
{
    const auto currentRoom = owner.processor.getCurrentJoinedGroup();
    for (const auto& room : groups) {
        if (room.groupName != currentRoom && room.activeCount > 0 && room.activeCount < kMaxLobbyRoomMembers) {
            joinRoom(room);
            return true;
        }
    }
    return false;
}

// ============================================================================
// RecentsListModel
// ============================================================================
RoomLobbyView::RecentsListModel::RecentsListModel(RoomLobbyView& ownerIn) : owner(ownerIn) {}

void RoomLobbyView::RecentsListModel::updateState()
{
    owner.processor.getRecentServerConnectionInfos(recents);
}

int RoomLobbyView::RecentsListModel::getNumRows()
{
    return recents.size();
}

juce::String RoomLobbyView::RecentsListModel::getNameForRow(int rowNumber)
{
    if (juce::isPositiveAndBelow(rowNumber, recents.size()))
        return owner.displayRoomCodeText(recents.getReference(rowNumber).groupName);
    return ListBoxModel::getNameForRow(rowNumber);
}

void RoomLobbyView::RecentsListModel::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height,
                                                       bool rowIsSelected)
{
    if (!juce::isPositiveAndBelow(rowNumber, recents.size()))
        return;

    const auto& info = recents.getReference(rowNumber);
    auto rowBounds = juce::Rectangle<int>(0, 0, width, height);

    if (rowIsSelected) {
        g.setColour(roomstyle::surfaceHigh);
        g.fillRoundedRectangle(rowBounds.reduced(4, 2).toFloat(), 8.0f);
    }

    g.setColour(roomstyle::edge);
    g.fillRect(10, height - 1, juce::jmax(0, width - 20), 1);

    const int removeWidth = 30;
    removeButtonX = width - removeWidth - 6;

    auto content = rowBounds.reduced(10, 6);
    auto removeArea = content.removeFromRight(removeWidth);

    auto topRow = content.removeFromTop(22);
    auto userArea = topRow.removeFromRight(juce::jmin(110, topRow.getWidth() / 2));

    juce::String groupText;
    if (info.groupIsPublic)
        groupText << TRANS("[P] ");
    groupText << owner.displayRoomCodeText(info.groupName);

    g.setColour(roomstyle::textPrimary);
    g.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
    g.drawFittedText(groupText, topRow, juce::Justification::centredLeft, 1);

    g.setColour(roomstyle::textSecondary);
    g.setFont(roomstyle::roomFont(12.5f));
    g.drawFittedText(info.userName, userArea, juce::Justification::centredRight, 1);

    juce::String meta;
    if (info.groupIsPublic)
        meta += TRANS("PUBLIC") + " ";
    if (info.groupPassword.isNotEmpty())
        meta += TRANS("password protected,") + " ";
    meta += TRANS("on") + " " + juce::Time(info.timestamp).toString(true, true, false);
    if (info.roomTitle.isNotEmpty())
        meta += " \xC2\xB7 " + info.roomTitle;
    meta = owner.sanitizeLiveText(meta);

    g.setColour(roomstyle::textMuted);
    g.setFont(roomstyle::roomFont(11.5f));
    g.drawFittedText(meta, content, juce::Justification::centredLeft, 1);

    // Draw subtle remove 'x' icon
    const auto xRect = removeArea.toFloat().withSizeKeepingCentre(12.0f, 12.0f);
    roomstyle::RoomButton::drawIcon(g, roomstyle::RoomButton::Icon::close, xRect, roomstyle::textMuted);
}

void RoomLobbyView::RecentsListModel::listBoxItemClicked(int rowNumber, const juce::MouseEvent& e)
{
    if (!juce::isPositiveAndBelow(rowNumber, recents.size()))
        return;

    if (e.getPosition().x >= removeButtonX) {
        owner.processor.removeRecentServerConnectionInfo(rowNumber);
        owner.updateRecents();
    } else if (owner.onConnectWithInfo) {
        owner.onConnectWithInfo(recents.getReference(rowNumber), false, false);
    }
}

void RoomLobbyView::RecentsListModel::deleteKeyPressed(int rowNumber)
{
    if (juce::isPositiveAndBelow(rowNumber, recents.size())) {
        owner.processor.removeRecentServerConnectionInfo(rowNumber);
        owner.updateRecents();
    }
}

void RoomLobbyView::RecentsListModel::returnKeyPressed(int rowNumber)
{
    if (juce::isPositiveAndBelow(rowNumber, recents.size()) && owner.onConnectWithInfo)
        owner.onConnectWithInfo(recents.getReference(rowNumber), false, false);
}

// ============================================================================
// RoomLobbyView
// ============================================================================
RoomLobbyView::RoomLobbyView(SonobusAudioProcessor& proc, AooServerConnectionInfo& info)
    : processor(proc), currConnectionInfo(info), publicGroupsModel(*this), recentsModel(*this)
{
    setWantsKeyboardFocus(false);

    // Segmented tabs
    publicTabButton.onClick = [this] { showTab(Tab::publicLobby); };
    privateTabButton.onClick = [this] { showTab(Tab::privateRoom); };
    recentsTabButton.onClick = [this] { showTab(Tab::recents); };
    addAndMakeVisible(publicTabButton);
    addAndMakeVisible(privateTabButton);
    addAndMakeVisible(recentsTabButton);

    // Public Lobby tab
    configureFieldLabel(publicServerLabel);
    configureEditor(publicServerEditor);
    configureFieldLabel(publicUsernameLabel);
    configureEditor(publicUsernameEditor);
    publicUsernameEditor.setInputRestrictions(AooServerConnectionInfo::maxNicknameLength);

    signInButton.onClick = [this] { publicGroupLogin(false); };
    quickMatchButton.onClick = [this] { publicGroupLogin(true); };

    publicStatusLabel.setFont(roomstyle::roomFont(12.5f));
    publicStatusLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
    publicStatusLabel.setJustificationType(juce::Justification::centredLeft);
    publicStatusLabel.setMinimumHorizontalScale(0.8f);

    publicRoomsHeaderLabel.setFont(roomstyle::roomFont(12.0f, juce::Font::bold));
    publicRoomsHeaderLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
    publicRoomsHeaderLabel.setJustificationType(juce::Justification::centredLeft);

    configureEditor(publicSearchEditor);

    publicGroupsListBox.setModel(&publicGroupsModel);
    publicGroupsListBox.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    publicGroupsListBox.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    publicGroupsListBox.setOutlineThickness(0);
    publicGroupsListBox.setRowHeight(40);
    publicGroupsListBox.setMultipleSelectionEnabled(false);
    publicGroupsListBox.setRowSelectedOnMouseDown(false);
    publicGroupsListBox.getViewport()->setScrollBarsShown(true, false);

    publicEmptyLabel.setFont(roomstyle::roomFont(12.5f));
    publicEmptyLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
    publicEmptyLabel.setJustificationType(juce::Justification::centred);
    publicEmptyLabel.setInterceptsMouseClicks(false, false);

    configureEditor(publicRoomNameEditor);
    publicRoomNameEditor.setInputRestrictions(AooServerConnectionInfo::maxRoomNameLength);
    configureEditor(lobbyPasswordEditor, true);
    lobbyPasswordEditor.setPasswordCharacter(0x2022);

    createJoinButton.onClick = [this] { submitLobbyCreateJoin(); };

    for (auto* c : std::initializer_list<juce::Component*>{
             &publicServerLabel, &publicServerEditor, &publicUsernameLabel, &publicUsernameEditor, &signInButton,
             &quickMatchButton, &publicStatusLabel, &publicRoomsHeaderLabel, &publicSearchEditor, &publicGroupsListBox,
             &publicEmptyLabel, &publicRoomNameEditor, &lobbyPasswordEditor, &createJoinButton}) {
        addChildComponent(c);
    }

    // Private Room tab
    privateStatusLabel.setFont(roomstyle::roomFont(12.5f));
    privateStatusLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
    privateStatusLabel.setJustificationType(juce::Justification::centredLeft);
    privateStatusLabel.setMinimumHorizontalScale(0.8f);

    configureFieldLabel(privateRoomLabel);
    configureEditor(privateRoomEditor);
    privateRoomEditor.setInputRestrictions(AooServerConnectionInfo::maxRoomNameLength);

    randomizeRoomButton.onClick = [this] {
        privateFormUsesPublicInvite = false;
        privateRoomEditor.setText(makeRandomRoomName(), juce::dontSendNotification);
    };

    configureFieldLabel(privatePasswordLabel);
    configureEditor(privatePasswordEditor, true);
    privatePasswordEditor.setPasswordCharacter(0x2022);

    showPasswordButton.onClick = [this] {
        passwordVisible = !passwordVisible;
        privatePasswordEditor.setPasswordCharacter(passwordVisible ? 0 : 0x2022);
        refreshLocalizedText();
    };

    configureFieldLabel(privateUsernameLabel);
    configureEditor(privateUsernameEditor);
    privateUsernameEditor.setInputRestrictions(AooServerConnectionInfo::maxNicknameLength);

    configureFieldLabel(privateServerLabel);
    configureEditor(privateServerEditor);

    joinPrivateButton.onClick = [this] { submitPrivateRoomJoin(); };

    pasteInviteButton.onClick = [this] {
        auto invite = currConnectionInfo;
        if (attemptToPasteConnectionFromClipboard(invite, true))
            showPastedConnection(invite);
    };

    copyInviteButton.setIcon(roomstyle::RoomButton::Icon::copy);
    copyInviteButton.onClick = [this] {
        if (copyInfoToClipboard())
            setPrivateStatus(PrivateStatusKind::copied);
    };

    for (auto* c : std::initializer_list<juce::Component*>{
             &privateStatusLabel, &privateRoomLabel, &privateRoomEditor, &randomizeRoomButton, &privatePasswordLabel,
             &privatePasswordEditor, &showPasswordButton, &privateUsernameLabel, &privateUsernameEditor,
             &privateServerLabel, &privateServerEditor, &joinPrivateButton, &pasteInviteButton, &copyInviteButton}) {
        addChildComponent(c);
    }

    // Recents tab
    recentsListBox.setModel(&recentsModel);
    recentsListBox.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    recentsListBox.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    recentsListBox.setOutlineThickness(0);
    recentsListBox.setRowHeight(54);
    recentsListBox.setMultipleSelectionEnabled(false);
    recentsListBox.setRowSelectedOnMouseDown(false);
    recentsListBox.getViewport()->setScrollBarsShown(true, false);

    recentsEmptyLabel.setFont(roomstyle::roomFont(12.5f));
    recentsEmptyLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
    recentsEmptyLabel.setJustificationType(juce::Justification::centred);
    recentsEmptyLabel.setInterceptsMouseClicks(false, false);

    clearRecentsButton.onClick = [this] { beginRecentsClearConfirmation(); };
    recentsConfirmLabel.setFont(roomstyle::roomFont(12.5f));
    recentsConfirmLabel.setColour(juce::Label::textColourId, roomstyle::textPrimary);
    recentsConfirmLabel.setJustificationType(juce::Justification::centredLeft);
    recentsConfirmLabel.setInterceptsMouseClicks(false, false);
    recentsConfirmLabel.setText(TRANS("Clear all rooms?"), juce::dontSendNotification);

    clearRecentsConfirmButton.onClick = [this] {
        cancelRecentsClearConfirmation();
        processor.clearRecentServerConnectionInfos();
        updateRecents();
    };
    clearRecentsCancelButton.onClick = [this] { cancelRecentsClearConfirmation(); };
    clearRecentsConfirmButton.setButtonText(TRANS("Clear"));
    clearRecentsConfirmButton.setTitle(TRANS("Clear"));
    clearRecentsCancelButton.setButtonText(TRANS("Cancel"));
    clearRecentsCancelButton.setTitle(TRANS("Cancel"));

    for (auto* label : std::initializer_list<juce::Label*>{&recentsAutoClearNoteLabel, &recentsRejoinNoteLabel}) {
        label->setFont(roomstyle::roomFont(11.0f));
        label->setColour(juce::Label::textColourId, roomstyle::textMuted);
        label->setJustificationType(juce::Justification::centredLeft);
        label->setInterceptsMouseClicks(false, false);
    }

    for (auto* c : std::initializer_list<juce::Component*>{
             &recentsListBox, &recentsEmptyLabel, &clearRecentsButton, &recentsConfirmLabel, &clearRecentsConfirmButton,
             &clearRecentsCancelButton, &recentsAutoClearNoteLabel, &recentsRejoinNoteLabel})
        addChildComponent(c);
    addMouseListener(this, true);

    // Audio relay & privacy disclosure
    audioInfoLabel.setFont(roomstyle::roomFont(11.5f));
    audioInfoLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
    audioInfoLabel.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(audioInfoLabel);

    // Collapsible Direct Connect & Security section
    directSectionHeader.onClick = [this] {
        directSectionExpanded = !directSectionExpanded;
        directSectionHeader.setExpanded(directSectionExpanded);
        if (directSectionExpanded) {
            refreshLocalAddress();
            allowDirectInvitesToggle.setToggleState(processor.getAllowDirectBlindInvites(), juce::dontSendNotification);
        }
        updateTabVisibility();
        notifyPreferredHeight();
        resized();
        repaint();
    };
    addAndMakeVisible(directSectionHeader);

    directDescriptionLabel.setFont(roomstyle::roomFont(11.5f));
    directDescriptionLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
    directDescriptionLabel.setJustificationType(juce::Justification::topLeft);

    configureFieldLabel(localAddressLabel);
    configureEditor(localAddressEditor);
    localAddressEditor.setReadOnly(true);

    configureFieldLabel(remoteHostLabel);
    configureEditor(remoteHostEditor);

    directConnectButton.onClick = [this] { submitDirectConnect(); };

    allowDirectInvitesToggle.setWantsKeyboardFocus(true);
    allowDirectInvitesToggle.setMouseClickGrabsKeyboardFocus(false);
    allowDirectInvitesToggle.setColour(juce::ToggleButton::textColourId, roomstyle::textPrimary);
    allowDirectInvitesToggle.setToggleState(processor.getAllowDirectBlindInvites(), juce::dontSendNotification);
    allowDirectInvitesToggle.onClick = [this] {
        processor.setAllowDirectBlindInvites(allowDirectInvitesToggle.getToggleState());
    };

    directSecurityNoteLabel.setFont(roomstyle::roomFont(11.0f));
    directSecurityNoteLabel.setColour(juce::Label::textColourId, roomstyle::textMuted);
    directSecurityNoteLabel.setJustificationType(juce::Justification::topLeft);

    for (auto* c : std::initializer_list<juce::Component*>{
             &directDescriptionLabel, &localAddressLabel, &localAddressEditor, &remoteHostLabel, &remoteHostEditor,
             &directConnectButton, &allowDirectInvitesToggle, &directSecurityNoteLabel}) {
        addChildComponent(c);
    }

    refreshLocalizedText();
    updateState();
    updateTabVisibility();
}

RoomLobbyView::~RoomLobbyView()
{
    stopTimer(quickMatchTimerId);
    stopTimer(recentsConfirmTimerId);
    removeMouseListener(this);
}

void RoomLobbyView::configureEditor(juce::TextEditor& ed, bool isPassword)
{
    ed.setFont(roomstyle::roomFont(13.5f));
    ed.setIndents(10, isPassword ? 6 : 8);
    ed.setColour(juce::TextEditor::backgroundColourId, roomstyle::fieldBg);
    ed.setColour(juce::TextEditor::textColourId, roomstyle::textPrimary);
    ed.setColour(juce::TextEditor::outlineColourId, roomstyle::edgeControl);
    ed.setColour(juce::TextEditor::focusedOutlineColourId, roomstyle::focusRing);
    ed.setWantsKeyboardFocus(true);
    ed.addListener(this);
}

void RoomLobbyView::configureFieldLabel(juce::Label& label)
{
    label.setFont(roomstyle::roomFont(11.5f, juce::Font::bold));
    label.setColour(juce::Label::textColourId, roomstyle::textSecondary);
    label.setJustificationType(juce::Justification::centredLeft);
}

void RoomLobbyView::setEditorError(juce::TextEditor& ed, bool hasError)
{
    ed.setColour(juce::TextEditor::backgroundColourId,
                 hasError ? roomstyle::redDestruct.withAlpha(0.22f) : roomstyle::fieldBg);
    ed.setColour(juce::TextEditor::outlineColourId, hasError ? roomstyle::redDestruct : roomstyle::edgeControl);
    ed.repaint();
}

void RoomLobbyView::clearFieldErrors()
{
    for (auto* ed : std::initializer_list<juce::TextEditor*>{
             &publicServerEditor, &publicUsernameEditor, &publicRoomNameEditor, &lobbyPasswordEditor,
             &privateRoomEditor, &privatePasswordEditor, &privateUsernameEditor, &privateServerEditor}) {
        setEditorError(*ed, false);
    }
}

void RoomLobbyView::highlightFieldError(FieldError err)
{
    clearFieldErrors();
    switch (err) {
    case FieldError::publicRoomName:
        setEditorError(publicRoomNameEditor, true);
        break;
    case FieldError::privateRoomName:
        setEditorError(privateRoomEditor, true);
        break;
    case FieldError::publicUsername:
        setEditorError(publicUsernameEditor, true);
        break;
    case FieldError::privateUsername:
        setEditorError(privateUsernameEditor, true);
        break;
    case FieldError::publicServer:
        setEditorError(publicServerEditor, true);
        break;
    case FieldError::privateServer:
        setEditorError(privateServerEditor, true);
        break;
    case FieldError::lobbyPassword:
        setEditorError(lobbyPasswordEditor, true);
        break;
    case FieldError::privatePassword:
        setEditorError(privatePasswordEditor, true);
        break;
    case FieldError::none:
        break;
    }
}

void RoomLobbyView::setPublicStatus(PublicStatusKind kind, const juce::String& customText, bool isError)
{
    publicStatusKind = kind;
    publicStatusCustom = customText;
    publicStatusIsError = isError;
    refreshStatusText();
}

void RoomLobbyView::setPrivateStatus(PrivateStatusKind kind, const juce::String& customText, bool isError)
{
    privateStatusKind = kind;
    privateStatusCustom = customText;
    privateStatusIsError = isError;
    refreshStatusText();
}

juce::String RoomLobbyView::displayServerText(const juce::String& raw) const
{
    if (!processor.isLiveModeEnabled() || raw.isEmpty())
        return raw;
    return utf8(roomlivemode::formatServerForDisplay(raw.toStdString(), true));
}

juce::String RoomLobbyView::displayRoomCodeText(const juce::String& raw) const
{
    if (!processor.isLiveModeEnabled() || raw.isEmpty())
        return raw;
    return utf8(roomlivemode::formatRoomCodeForDisplay(raw.toStdString(), true));
}

juce::String RoomLobbyView::sanitizeLiveText(const juce::String& text) const
{
    if (!processor.isLiveModeEnabled() || text.isEmpty())
        return text;
    return utf8(roomlivemode::sanitizeText(text.toStdString()));
}

void RoomLobbyView::refreshStatusText()
{
    juce::String pubText;
    switch (publicStatusKind) {
    case PublicStatusKind::signInPrompt:
        pubText = TRANS("Sign in with a nickname to see public rooms.");
        break;
    case PublicStatusKind::signedIn:
        pubText = TRANS("Signed in. Select a room or use Quick Match.");
        break;
    case PublicStatusKind::joinedRoom:
        pubText = TRANS("Joined Room: ") + processor.getCurrentJoinedGroup();
        break;
    case PublicStatusKind::lookingForRoom:
        pubText = TRANS("Looking for a public room...");
        break;
    case PublicStatusKind::signingIn:
        pubText = TRANS("Signing in...");
        break;
    case PublicStatusKind::noRoomsWithSpace:
        pubText = TRANS("No public rooms with space. You can create a room below.");
        break;
    case PublicStatusKind::custom:
        pubText = publicStatusCustom;
        break;
    }
    pubText = sanitizeLiveText(pubText);
    publicStatusLabel.setText(pubText, juce::dontSendNotification);
    publicStatusLabel.setColour(juce::Label::textColourId,
                                publicStatusIsError ? roomstyle::redMutedText : roomstyle::textSecondary);

    juce::String privText;
    switch (privateStatusKind) {
    case PrivateStatusKind::defaultInfo:
        privText = TRANS("Anyone in the same room can connect with each other.");
        break;
    case PrivateStatusKind::pastedReady:
        privText = TRANS("Room information filled in from clipboard. Press 'Join Room' to join.");
        break;
    case PrivateStatusKind::copied:
        privText = TRANS("Copied connection info to clipboard for you to share with others");
        break;
    case PrivateStatusKind::custom:
        privText = privateStatusCustom;
        break;
    }
    privText = sanitizeLiveText(privText);
    privateStatusLabel.setText(privText, juce::dontSendNotification);
    privateStatusLabel.setColour(juce::Label::textColourId,
                                 privateStatusIsError ? roomstyle::redMutedText : roomstyle::textSecondary);
}

void RoomLobbyView::refreshLocalizedText()
{
    publicTabButton.setButtonText(TRANS("Public Lobby"));
    privateTabButton.setButtonText(TRANS("Private Room"));
    recentsTabButton.setButtonText(TRANS("Recents"));

    // Public Lobby
    publicServerLabel.setText(TRANS("Connection Server:"), juce::dontSendNotification);
    publicServerEditor.setTitle(TRANS("Connection Server:"));
    publicServerEditor.setTextToShowWhenEmpty("host[:port]", roomstyle::textMuted);
    publicServerEditor.setTooltip(audioRelayDisclosureText());

    publicUsernameLabel.setText(TRANS("Nickname:"), juce::dontSendNotification);
    publicUsernameEditor.setTitle(TRANS("Nickname"));
    publicUsernameEditor.setTextToShowWhenEmpty(TRANS("Nickname"), roomstyle::textMuted);

    signInButton.setButtonText(TRANS("Sign In"));
    quickMatchButton.setButtonText(TRANS("Quick Match"));
    quickMatchButton.setTooltip(TRANS("Join the busiest public room with space."));

    publicRoomsHeaderLabel.setText(TRANS("Public Rooms - Click to Join"), juce::dontSendNotification);
    publicSearchEditor.setTitle(TRANS("Search public rooms"));
    publicSearchEditor.setTextToShowWhenEmpty(TRANS("Search public rooms"), roomstyle::textMuted);
    publicGroupsListBox.setTitle(TRANS("Public Rooms List"));
    publicEmptyLabel.setText(processor.isConnectedToServer() ? TRANS("No public rooms available.")
                                                             : TRANS("Sign in with a nickname to see public rooms."),
                             juce::dontSendNotification);

    publicRoomNameEditor.setTitle(TRANS("Room Name"));
    publicRoomNameEditor.setTextToShowWhenEmpty(TRANS("Room name"), roomstyle::textMuted);
    lobbyPasswordEditor.setTitle(TRANS("Optional Room Password"));
    lobbyPasswordEditor.setTextToShowWhenEmpty(TRANS("Optional password"), roomstyle::textMuted);
    lobbyPasswordEditor.setTooltip(
        TRANS("Leave blank for a public room. Rooms with passwords are private and are not listed."));
    createJoinButton.setButtonText(TRANS("Create / Join"));
    createJoinButton.setTooltip(TRANS("Create or join a room by name. Enter the password for a private room."));

    // Private Room
    privateRoomLabel.setText(TRANS("Room Name:"), juce::dontSendNotification);
    privateRoomEditor.setTitle(TRANS("Room Name:"));
    privateRoomEditor.setTextToShowWhenEmpty(TRANS("Room name"), roomstyle::textMuted);
    randomizeRoomButton.setButtonText(TRANS("Random"));
    randomizeRoomButton.setTitle(TRANS("Randomize Room Name"));
    randomizeRoomButton.setTooltip(TRANS("Generate a random room name"));

    privatePasswordLabel.setText(TRANS("Password:"), juce::dontSendNotification);
    privatePasswordEditor.setTitle(TRANS("Optional Room Password"));
    privatePasswordEditor.setTextToShowWhenEmpty(TRANS("optional"), roomstyle::textMuted);
    showPasswordButton.setButtonText(passwordVisible ? TRANS("Hide") : TRANS("Show"));
    showPasswordButton.setTitle(TRANS("Show Password"));
    showPasswordButton.setTooltip(TRANS("Show password"));

    privateUsernameLabel.setText(TRANS("Nickname:"), juce::dontSendNotification);
    privateUsernameEditor.setTitle(TRANS("Nickname:"));
    privateUsernameEditor.setTextToShowWhenEmpty(TRANS("Nickname"), roomstyle::textMuted);

    privateServerLabel.setText(TRANS("Connection Server:"), juce::dontSendNotification);
    privateServerEditor.setTitle(TRANS("Connection Server"));
    privateServerEditor.setTextToShowWhenEmpty("host[:port]", roomstyle::textMuted);

    joinPrivateButton.setButtonText(TRANS("Join Room"));
    pasteInviteButton.setButtonText(TRANS("Paste"));
    pasteInviteButton.setTitle(TRANS("Paste Share Link"));
    pasteInviteButton.setTooltip(TRANS("Paste connection information from the clipboard"));
    copyInviteButton.setButtonText(TRANS("Copy"));
    copyInviteButton.setTitle(TRANS("Copy Share Link"));
    copyInviteButton.setTooltip(TRANS("Copy connection information to the clipboard to share"));

    // Recents
    recentsListBox.setTitle(TRANS("Recents List"));
    recentsEmptyLabel.setText(TRANS("No recent rooms"), juce::dontSendNotification);
    clearRecentsButton.setButtonText(TRANS("Clear all"));
    recentsConfirmLabel.setText(TRANS("Clear all rooms?"), juce::dontSendNotification);
    clearRecentsConfirmButton.setButtonText(TRANS("Clear"));
    clearRecentsCancelButton.setButtonText(TRANS("Cancel"));
    recentsAutoClearNoteLabel.setText(TRANS("Rooms unused for 7 days are removed automatically."),
                                      juce::dontSendNotification);
    recentsRejoinNoteLabel.setText(TRANS("You can still rejoin with the room code after clearing."),
                                   juce::dontSendNotification);

    // Audio relay disclosure
    audioInfoLabel.setText(audioRelayDisclosureText(), juce::dontSendNotification);

    // Direct Connect & Security
    directSectionHeader.setButtonText(TRANS("Direct Connect & Security"));
    directDescriptionLabel.setText(directConnectDescriptionText(), juce::dontSendNotification);
    localAddressLabel.setText(TRANS("Local Address:"), juce::dontSendNotification);
    localAddressEditor.setTitle(TRANS("Local Address:Port"));
    remoteHostLabel.setText(TRANS("Host:"), juce::dontSendNotification);
    remoteHostEditor.setTitle(TRANS("Remote Host:Port"));
    remoteHostEditor.setTextToShowWhenEmpty(TRANS("IPaddress:port"), roomstyle::textMuted);
    directConnectButton.setButtonText(TRANS("Direct Connect"));
    allowDirectInvitesToggle.setButtonText(TRANS("Allow incoming direct invites"));
    allowDirectInvitesToggle.setTooltip(directInviteTooltipText());
    directSecurityNoteLabel.setText(directInviteTooltipText(), juce::dontSendNotification);

    refreshStatusText();
    publicGroupsListBox.repaint();
    recentsListBox.repaint();
    refreshLiveModeDisplay();
    repaint();
}

void RoomLobbyView::refreshLocalAddress()
{
    juce::String loc;
    loc << processor.getLocalIPAddress().toString() << ":" << processor.getUdpLocalPort();
    rawLocalAddress = loc;
    localAddressEditor.setText(displayServerText(loc), juce::dontSendNotification);
}

void RoomLobbyView::refreshLiveModeDisplay()
{
    if (rawPublicServer.isEmpty())
        rawPublicServer = processor.getRoomServerAddress();
    if (rawPrivateServer.isEmpty())
        rawPrivateServer = processor.getRoomServerAddress();

    const bool live = processor.isLiveModeEnabled();
    publicServerEditor.setReadOnly(live);
    privateServerEditor.setReadOnly(live);
    remoteHostEditor.setReadOnly(live);
    localAddressEditor.setReadOnly(true);

    const auto publicShown = displayServerText(rawPublicServer);
    if (publicServerEditor.getText() != publicShown)
        publicServerEditor.setText(publicShown, false);
    const auto privateShown = displayServerText(rawPrivateServer);
    if (privateServerEditor.getText() != privateShown)
        privateServerEditor.setText(privateShown, false);
    refreshLocalAddress();
    const auto remoteShown = displayServerText(rawRemoteHost);
    if (remoteHostEditor.getText() != remoteShown)
        remoteHostEditor.setText(remoteShown, false);

    refreshStatusText();
    recentsListBox.repaint();
    repaint();
}

void RoomLobbyView::updateState()
{
    refreshLocalAddress();
    allowDirectInvitesToggle.setToggleState(processor.getAllowDirectBlindInvites(), juce::dontSendNotification);
    setPrivateStatus(PrivateStatusKind::defaultInfo);
    updateServerFieldsFromConnectionInfo();
    updateRecents();
    refreshLobby(false);
    refreshLiveModeDisplay();
}

void RoomLobbyView::updateServerFieldsFromConnectionInfo()
{
    if (!privateFormHasInvite) {
        privateFormUsesPublicInvite = false;
        updatePrivateServerFields(currConnectionInfo);
    }
    const auto address = processor.getRoomServerAddress();
    rawPrivateServer = address;
    rawPublicServer = address;
    privateServerEditor.setText(displayServerText(address), false);
    publicServerEditor.setText(displayServerText(address), false);

    const auto name =
        currConnectionInfo.userName.isNotEmpty() ? currConnectionInfo.userName : processor.getCurrentUsername();
    publicUsernameEditor.setText(name, false);
    if (!privateFormHasInvite)
        privateUsernameEditor.setText(name, false);
}

void RoomLobbyView::setUsernameFields(const juce::String& name)
{
    privateUsernameEditor.setText(name, false);
    publicUsernameEditor.setText(name, false);
}

void RoomLobbyView::updatePrivateServerFields(const AooServerConnectionInfo& info)
{
    privateUsernameEditor.setText(info.userName, false);
    if (!info.groupIsPublic && info.groupName.isNotEmpty())
        privateRoomEditor.setText(info.groupName, false);
    privatePasswordEditor.setPasswordCharacter(passwordVisible ? 0 : 0x2022);
    privatePasswordEditor.setText(info.groupPassword, false);
}

void RoomLobbyView::updateServerStatusLabel(const juce::String& mesg, bool isError)
{
    setPublicStatus(PublicStatusKind::custom, mesg, isError);
    setPrivateStatus(PrivateStatusKind::custom, mesg, isError);
}

void RoomLobbyView::updatePublicGroups()
{
    publicGroupsModel.updateState();
    publicGroupsListBox.updateContent();
    publicGroupsListBox.repaint();
    publicGroupsListBox.deselectAllRows();
    publicEmptyLabel.setText(processor.isConnectedToServer() ? TRANS("No public rooms available.")
                                                             : TRANS("Sign in with a nickname to see public rooms."),
                             juce::dontSendNotification);
    publicEmptyLabel.setVisible(activeTab == Tab::publicLobby && publicGroupsModel.isEmpty());
}

void RoomLobbyView::updateRecents()
{
    recentsModel.updateState();
    if (recentsModel.isEmpty())
        cancelRecentsClearConfirmation();
    recentsListBox.updateContent();
    recentsListBox.repaint();
    recentsListBox.deselectAllRows();
    refreshRecentsConfirmUi();
    notifyPreferredHeight();
    resized();
    repaint();
}

void RoomLobbyView::beginRecentsClearConfirmation()
{
    if (recentsModel.isEmpty())
        return;
    recentsClearConfirmPending = true;
    startTimer(recentsConfirmTimerId, 3000);
    refreshRecentsConfirmUi();
    repaint();
}

bool RoomLobbyView::cancelRecentsClearConfirmation()
{
    if (!recentsClearConfirmPending)
        return false;
    recentsClearConfirmPending = false;
    stopTimer(recentsConfirmTimerId);
    refreshRecentsConfirmUi();
    repaint();
    return true;
}

void RoomLobbyView::refreshRecentsConfirmUi()
{
    const bool isRecents = activeTab == Tab::recents;
    const bool hasRecents = !recentsModel.isEmpty();
    recentsListBox.setVisible(isRecents);
    recentsEmptyLabel.setVisible(isRecents && !hasRecents);
    clearRecentsButton.setVisible(isRecents && hasRecents && !recentsClearConfirmPending);
    recentsConfirmLabel.setVisible(isRecents && hasRecents && recentsClearConfirmPending);
    clearRecentsConfirmButton.setVisible(isRecents && hasRecents && recentsClearConfirmPending);
    clearRecentsCancelButton.setVisible(isRecents && hasRecents && recentsClearConfirmPending);
    recentsAutoClearNoteLabel.setVisible(isRecents);
    recentsRejoinNoteLabel.setVisible(isRecents);
}

void RoomLobbyView::mouseDown(const juce::MouseEvent& e)
{
    if (!recentsClearConfirmPending)
        return;
    auto* original = e.originalComponent;
    if (original == &clearRecentsConfirmButton || original == &clearRecentsCancelButton)
        return;
    cancelRecentsClearConfirmation();
}

bool RoomLobbyView::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && recentsClearConfirmPending) {
        cancelRecentsClearConfirmation();
        return true;
    }
    return false;
}

void RoomLobbyView::refreshLobby(bool resubscribe)
{
    if (processor.isConnectedToServer()) {
        if (resubscribe || !processor.getWatchPublicGroups())
            processor.setWatchPublicGroups(true);
        const auto group = processor.getCurrentJoinedGroup();
        if (group.isEmpty())
            setPublicStatus(PublicStatusKind::signedIn);
        else
            setPublicStatus(PublicStatusKind::joinedRoom);
    } else {
        setPublicStatus(PublicStatusKind::signInPrompt);
    }
    updatePublicGroups();
}

void RoomLobbyView::lobbyConnected()
{
    if (quickMatchPending)
        startTimer(quickMatchTimerId, 3000);
    updatePublicGroups();
}

void RoomLobbyView::publicGroupWatchReply()
{
    if (quickMatchPending && processor.hasPublicGroupSnapshot())
        finishQuickMatch();
}

void RoomLobbyView::lobbyDisconnected()
{
    stopTimer(quickMatchTimerId);
    quickMatchPending = false;
    updatePublicGroups();
}

void RoomLobbyView::lobbyRoomJoined()
{
    publicRoomNameEditor.clear();
    lobbyPasswordEditor.clear();
    setEditorError(lobbyPasswordEditor, false);
}

void RoomLobbyView::groupJoinFailed(bool isLobbyRoom)
{
    highlightFieldError(isLobbyRoom ? FieldError::lobbyPassword : FieldError::privatePassword);
}

void RoomLobbyView::showTab(Tab tab)
{
    if (activeTab == tab) {
        if (tab == Tab::publicLobby)
            refreshLobby(false);
        return;
    }
    activeTab = tab;
    updateTabVisibility();
    if (tab == Tab::publicLobby)
        refreshLobby(false);
    else if (tab == Tab::privateRoom)
        setPrivateStatus(PrivateStatusKind::defaultInfo);
    else if (tab == Tab::recents)
        updateRecents();
    notifyPreferredHeight();
    resized();
    repaint();
}

void RoomLobbyView::showActiveGroupTab()
{
    if (activeTab != Tab::publicLobby && activeTab != Tab::privateRoom)
        showTab(currConnectionInfo.groupIsPublic ? Tab::publicLobby : Tab::privateRoom);
}

void RoomLobbyView::grabInitialFocus()
{
    publicTabButton.grabKeyboardFocus();
}

void RoomLobbyView::visibilityChanged()
{
    if (isShowing()) {
        if (activeTab == Tab::publicLobby)
            refreshLobby(true);
    } else {
        passwordVisible = false;
        privatePasswordEditor.setPasswordCharacter(0x2022);
    }
}

void RoomLobbyView::updateTabVisibility()
{
    const bool isPublic = activeTab == Tab::publicLobby;
    const bool isPrivate = activeTab == Tab::privateRoom;
    const bool isRecents = activeTab == Tab::recents;

    publicTabButton.setActive(isPublic);
    privateTabButton.setActive(isPrivate);
    recentsTabButton.setActive(isRecents);

    for (auto* c : std::initializer_list<juce::Component*>{
             &publicServerLabel, &publicServerEditor, &publicUsernameLabel, &publicUsernameEditor, &signInButton,
             &quickMatchButton, &publicStatusLabel, &publicRoomsHeaderLabel, &publicSearchEditor, &publicGroupsListBox,
             &publicRoomNameEditor, &lobbyPasswordEditor, &createJoinButton}) {
        c->setVisible(isPublic);
    }
    publicEmptyLabel.setVisible(isPublic && publicGroupsModel.isEmpty());

    for (auto* c : std::initializer_list<juce::Component*>{
             &privateStatusLabel, &privateRoomLabel, &privateRoomEditor, &randomizeRoomButton, &privatePasswordLabel,
             &privatePasswordEditor, &showPasswordButton, &privateUsernameLabel, &privateUsernameEditor,
             &privateServerLabel, &privateServerEditor, &joinPrivateButton, &pasteInviteButton, &copyInviteButton}) {
        c->setVisible(isPrivate);
    }

    refreshRecentsConfirmUi();

    for (auto* c : std::initializer_list<juce::Component*>{
             &directDescriptionLabel, &localAddressLabel, &localAddressEditor, &remoteHostLabel, &remoteHostEditor,
             &directConnectButton, &allowDirectInvitesToggle, &directSecurityNoteLabel}) {
        c->setVisible(directSectionExpanded);
    }
}

int RoomLobbyView::getPreferredHeight() const
{
    int h = 14 + 36 + 12; // top padding + tab bar + gap

    if (activeTab == Tab::publicLobby) {
        h += 18 + 32 + 8        // Server
             + 18 + 32 + 10     // Nickname
             + 34 + 8           // Sign In + Quick Match
             + 28 + 8           // Status
             + 252 + 10         // Public Rooms card (header + search + list)
             + 32 + 8 + 32 + 10 // Room name + password + Create/Join
             + 36 + 12;         // Create / Join button + gap
    } else if (activeTab == Tab::privateRoom) {
        h += 32 + 8         // Status
             + 18 + 34 + 10 // Room Name + Random
             + 18 + 34 + 10 // Password + Show
             + 18 + 34 + 10 // Nickname
             + 18 + 34 + 12 // Connection Server
             + 38 + 10      // Join Room
             + 34 + 14;     // Paste + Copy
    } else {
        h += 320 + 10   // Recents list card
             + 20 + 4   // 7-day auto-clear note
             + 20 + 8   // Rejoin note
             + 34 + 14; // Clear all / confirm row
    }

    h += 76 + 12; // Audio relay disclosure card
    h += 36;      // Direct Connect & Security header
    if (directSectionExpanded) {
        h += 8 + 56        // Description
             + 8 + 18 + 32 // Local address
             + 8 + 18 + 32 // Remote host
             + 10 + 34     // Direct connect button
             + 12 + 28     // Allow direct invites toggle
             + 4 + 44      // Security note
             + 12;         // Card bottom padding
    }
    h += 16; // Bottom margin
    return h;
}

void RoomLobbyView::notifyPreferredHeight()
{
    if (onPreferredHeightChanged)
        onPreferredHeightChanged(getPreferredHeight());
}

void RoomLobbyView::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff17141f));

    // Tab bar container
    if (!tabBarBounds.isEmpty()) {
        g.setColour(roomstyle::surface);
        g.fillRoundedRectangle(tabBarBounds.toFloat(), 10.0f);
        g.setColour(roomstyle::edge);
        g.drawRoundedRectangle(tabBarBounds.toFloat().reduced(0.5f), 10.0f, 1.0f);
    }

    // Public rooms list card
    if (activeTab == Tab::publicLobby && !publicListCardBounds.isEmpty()) {
        g.setColour(roomstyle::surface);
        g.fillRoundedRectangle(publicListCardBounds.toFloat(), 12.0f);
        g.setColour(roomstyle::edge);
        g.drawRoundedRectangle(publicListCardBounds.toFloat().reduced(0.5f), 12.0f, 1.0f);
    }

    // Recents list card
    if (activeTab == Tab::recents && !recentsCardBounds.isEmpty()) {
        g.setColour(roomstyle::surface);
        g.fillRoundedRectangle(recentsCardBounds.toFloat(), 12.0f);
        g.setColour(roomstyle::edge);
        g.drawRoundedRectangle(recentsCardBounds.toFloat().reduced(0.5f), 12.0f, 1.0f);
    }

    // Audio relay disclosure card
    if (!audioInfoCardBounds.isEmpty()) {
        g.setColour(roomstyle::surface.withAlpha(0.7f));
        g.fillRoundedRectangle(audioInfoCardBounds.toFloat(), 10.0f);
        g.setColour(roomstyle::edge);
        g.drawRoundedRectangle(audioInfoCardBounds.toFloat().reduced(0.5f), 10.0f, 1.0f);
    }

    // Expanded Direct Connect & Security body card
    if (directSectionExpanded && !directSectionCardBounds.isEmpty()) {
        g.setColour(roomstyle::surface);
        g.fillRoundedRectangle(directSectionCardBounds.toFloat(), 10.0f);
        g.setColour(roomstyle::edge);
        g.drawRoundedRectangle(directSectionCardBounds.toFloat().reduced(0.5f), 10.0f, 1.0f);
    }
}

void RoomLobbyView::resized()
{
    auto area = getLocalBounds().reduced(14, 14);

    // Segmented tab bar
    tabBarBounds = area.removeFromTop(36);
    auto tabs = tabBarBounds.reduced(3);
    const int tabW = tabs.getWidth() / 3;
    publicTabButton.setBounds(tabs.removeFromLeft(tabW));
    privateTabButton.setBounds(tabs.removeFromLeft(tabW));
    recentsTabButton.setBounds(tabs);
    area.removeFromTop(12);

    publicListCardBounds = {};
    recentsCardBounds = {};

    if (activeTab == Tab::publicLobby) {
        publicServerLabel.setBounds(area.removeFromTop(18));
        publicServerEditor.setBounds(area.removeFromTop(32));
        area.removeFromTop(8);

        publicUsernameLabel.setBounds(area.removeFromTop(18));
        publicUsernameEditor.setBounds(area.removeFromTop(32));
        area.removeFromTop(10);

        auto actions = area.removeFromTop(34);
        const int halfW = (actions.getWidth() - 8) / 2;
        signInButton.setBounds(actions.removeFromLeft(halfW));
        actions.removeFromLeft(8);
        quickMatchButton.setBounds(actions);
        area.removeFromTop(8);

        publicStatusLabel.setBounds(area.removeFromTop(28));
        area.removeFromTop(8);

        publicListCardBounds = area.removeFromTop(252);
        auto card = publicListCardBounds.reduced(10, 8);
        publicRoomsHeaderLabel.setBounds(card.removeFromTop(20));
        card.removeFromTop(6);
        publicSearchEditor.setBounds(card.removeFromTop(30));
        card.removeFromTop(6);
        publicGroupsListBox.setBounds(card);
        publicEmptyLabel.setBounds(card.reduced(8));
        area.removeFromTop(10);

        publicRoomNameEditor.setBounds(area.removeFromTop(32));
        area.removeFromTop(8);
        lobbyPasswordEditor.setBounds(area.removeFromTop(32));
        area.removeFromTop(10);
        createJoinButton.setBounds(area.removeFromTop(36));
        area.removeFromTop(12);
    } else if (activeTab == Tab::privateRoom) {
        privateStatusLabel.setBounds(area.removeFromTop(32));
        area.removeFromTop(8);

        privateRoomLabel.setBounds(area.removeFromTop(18));
        auto roomRow = area.removeFromTop(34);
        randomizeRoomButton.setBounds(roomRow.removeFromRight(80));
        roomRow.removeFromRight(8);
        privateRoomEditor.setBounds(roomRow);
        area.removeFromTop(10);

        privatePasswordLabel.setBounds(area.removeFromTop(18));
        auto passRow = area.removeFromTop(34);
        showPasswordButton.setBounds(passRow.removeFromRight(68));
        passRow.removeFromRight(8);
        privatePasswordEditor.setBounds(passRow);
        area.removeFromTop(10);

        privateUsernameLabel.setBounds(area.removeFromTop(18));
        privateUsernameEditor.setBounds(area.removeFromTop(34));
        area.removeFromTop(10);

        privateServerLabel.setBounds(area.removeFromTop(18));
        privateServerEditor.setBounds(area.removeFromTop(34));
        area.removeFromTop(12);

        joinPrivateButton.setBounds(area.removeFromTop(38));
        area.removeFromTop(10);

        auto shareRow = area.removeFromTop(34);
        const int halfW = (shareRow.getWidth() - 8) / 2;
        pasteInviteButton.setBounds(shareRow.removeFromLeft(halfW));
        shareRow.removeFromLeft(8);
        copyInviteButton.setBounds(shareRow);
        area.removeFromTop(14);
    } else {
        recentsCardBounds = area.removeFromTop(320);
        auto card = recentsCardBounds.reduced(6, 6);
        recentsListBox.setBounds(card);
        recentsEmptyLabel.setBounds(card.reduced(12));
        area.removeFromTop(10);

        recentsAutoClearNoteLabel.setBounds(area.removeFromTop(20));
        area.removeFromTop(4);
        recentsRejoinNoteLabel.setBounds(area.removeFromTop(20));
        area.removeFromTop(8);

        auto bottomRow = area.removeFromTop(34);
        if (recentsClearConfirmPending) {
            clearRecentsCancelButton.setBounds(bottomRow.removeFromRight(78));
            bottomRow.removeFromRight(6);
            clearRecentsConfirmButton.setBounds(bottomRow.removeFromRight(76));
            bottomRow.removeFromRight(8);
            recentsConfirmLabel.setBounds(bottomRow);
            clearRecentsButton.setBounds({});
        } else {
            clearRecentsButton.setBounds(bottomRow);
            recentsConfirmLabel.setBounds({});
            clearRecentsConfirmButton.setBounds({});
            clearRecentsCancelButton.setBounds({});
        }
        area.removeFromTop(14);
    }

    // Audio relay & privacy disclosure card
    audioInfoCardBounds = area.removeFromTop(76);
    audioInfoLabel.setBounds(audioInfoCardBounds.reduced(10, 8));
    area.removeFromTop(12);

    // Collapsible Direct Connect & Security section
    directSectionHeader.setBounds(area.removeFromTop(36));
    directSectionCardBounds = {};
    if (directSectionExpanded) {
        area.removeFromTop(6);
        const int cardH = 56 + 8 + 18 + 32 + 8 + 18 + 32 + 10 + 34 + 12 + 28 + 4 + 44 + 20;
        directSectionCardBounds = area.removeFromTop(cardH);
        auto d = directSectionCardBounds.reduced(10, 10);

        directDescriptionLabel.setBounds(d.removeFromTop(56));
        d.removeFromTop(8);

        localAddressLabel.setBounds(d.removeFromTop(18));
        localAddressEditor.setBounds(d.removeFromTop(32));
        d.removeFromTop(8);

        remoteHostLabel.setBounds(d.removeFromTop(18));
        remoteHostEditor.setBounds(d.removeFromTop(32));
        d.removeFromTop(10);

        directConnectButton.setBounds(d.removeFromTop(34));
        d.removeFromTop(12);

        allowDirectInvitesToggle.setBounds(d.removeFromTop(28));
        d.removeFromTop(4);
        directSecurityNoteLabel.setBounds(d.removeFromTop(44));
    }
}

void RoomLobbyView::timerCallback(int timerId)
{
    stopTimer(timerId);
    if (timerId == recentsConfirmTimerId) {
        cancelRecentsClearConfirmation();
        return;
    }
    if (!quickMatchPending)
        return;
    finishQuickMatch();
}

void RoomLobbyView::textEditorReturnKeyPressed(juce::TextEditor& ed)
{
    if (&ed == &publicServerEditor || &ed == &publicUsernameEditor)
        publicGroupLogin(false);
    else if (&ed == &publicRoomNameEditor || &ed == &lobbyPasswordEditor)
        submitLobbyCreateJoin();
    else if (&ed == &privateRoomEditor || &ed == &privatePasswordEditor || &ed == &privateUsernameEditor ||
             &ed == &privateServerEditor)
        submitPrivateRoomJoin();
    else if (&ed == &remoteHostEditor)
        submitDirectConnect();
}

void RoomLobbyView::textEditorEscapeKeyPressed(juce::TextEditor&)
{
    if (cancelRecentsClearConfirmation())
        return;
    if (onRequestClose)
        onRequestClose();
}

void RoomLobbyView::textEditorTextChanged(juce::TextEditor& ed)
{
    if (&ed == &publicSearchEditor) {
        updatePublicGroups();
        return;
    }

    if (&ed == &privateRoomEditor)
        privateFormUsesPublicInvite = false;

    if (&ed == &remoteHostEditor)
        rawRemoteHost = ed.getText();

    if (&ed == &privateServerEditor || &ed == &publicServerEditor) {
        const auto address = ed.getText();
        if (&ed == &privateServerEditor)
            rawPrivateServer = address;
        else
            rawPublicServer = address;
        processor.setRoomServerAddress(address.trim());
        auto& other = (&ed == &privateServerEditor) ? publicServerEditor : privateServerEditor;
        if (&ed == &privateServerEditor)
            rawPublicServer = address;
        else
            rawPrivateServer = address;
        other.setText(displayServerText(address), false);
        if (onServerAddressChanged)
            onServerAddressChanged(address.trim());
    }

    if (&ed == &publicUsernameEditor || &ed == &privateUsernameEditor) {
        const auto name = ed.getText();
        processor.setCurrentUsername(name.trim());
        auto& other = (&ed == &privateUsernameEditor) ? publicUsernameEditor : privateUsernameEditor;
        other.setText(name, false);
        if (onUsernameChanged)
            onUsernameChanged(name.trim());
    }
}

bool RoomLobbyView::readLobbyConnectionInfo(AooServerConnectionInfo& info)
{
    const auto serverText = processor.isLiveModeEnabled() ? rawPublicServer : publicServerEditor.getText();
    const auto address = RoomServerAddress::parse(serverText.trim());
    if (!address) {
        setPublicStatus(PublicStatusKind::custom, TRANS("Enter a server address (host or host:port)."), true);
        highlightFieldError(FieldError::publicServer);
        publicServerEditor.grabKeyboardFocus();
        return false;
    }
    info.serverHost = address.host;
    info.serverPort = address.port;
    info.userName = publicUsernameEditor.getText().trim();
    info.timestamp = 0;

    if (info.userName.isEmpty()) {
        setPublicStatus(PublicStatusKind::custom, TRANS("Enter a nickname first."), true);
        highlightFieldError(FieldError::publicUsername);
        publicUsernameEditor.grabKeyboardFocus();
        return false;
    }
    if (info.userName.length() > AooServerConnectionInfo::maxNicknameLength && !hasLobbySession(info)) {
        setPublicStatus(PublicStatusKind::custom, TRANS("Use a nickname of at most 64 characters."), true);
        highlightFieldError(FieldError::publicUsername);
        return false;
    }
    clearFieldErrors();
    return true;
}

bool RoomLobbyView::hasLobbySession(const AooServerConnectionInfo& info) const
{
    return processor.isConnectedToServer() && info.serverHost == currConnectionInfo.serverHost &&
           info.serverPort == currConnectionInfo.serverPort && info.userName == processor.getCurrentUsername();
}

void RoomLobbyView::publicGroupLogin(bool quickMatch)
{
    AooServerConnectionInfo info;
    if (!readLobbyConnectionInfo(info))
        return;

    if (hasLobbySession(info)) {
        if (!processor.getWatchPublicGroups())
            processor.setWatchPublicGroups(true);
        quickMatchPending = quickMatch;
        if (quickMatch) {
            setPublicStatus(PublicStatusKind::lookingForRoom);
            if (processor.hasPublicGroupSnapshot())
                finishQuickMatch();
            else
                startTimer(quickMatchTimerId, 3000);
        } else {
            refreshLobby(false);
        }
    } else {
        setPublicStatus(PublicStatusKind::signingIn);
        quickMatchPending = quickMatch;
        if (onConnectWithInfo)
            onConnectWithInfo(info, true, false);
    }
    updatePublicGroups();
}

void RoomLobbyView::finishQuickMatch()
{
    stopTimer(quickMatchTimerId);
    quickMatchPending = false;

    AooServerConnectionInfo info;
    if (!readLobbyConnectionInfo(info) || !hasLobbySession(info))
        return;
    updatePublicGroups();
    if (!publicGroupsModel.quickMatch())
        setPublicStatus(PublicStatusKind::noRoomsWithSpace);
}

void RoomLobbyView::joinLobbyRoom(AooServerConnectionInfo info)
{
    if (info.groupName.length() > AooServerConnectionInfo::maxRoomNameLength) {
        setPublicStatus(PublicStatusKind::custom, TRANS("Use a room name of at most 128 characters."), true);
        highlightFieldError(FieldError::publicRoomName);
        return;
    }
    if (!hasLobbySession(info)) {
        if (onConnectWithInfo)
            onConnectWithInfo(info, false, true);
        return;
    }

    const auto previousRoom = processor.getCurrentJoinedGroup();
    if (previousRoom == info.groupName)
        return;

    quickMatchPending = false;
    if (onLobbyRoomRequestChanged)
        onLobbyRoomRequestChanged(true);
    currConnectionInfo = info;
    if (previousRoom.isNotEmpty())
        processor.leaveServerGroup(previousRoom);
    updatePublicGroups();
    processor.joinServerGroup(info.groupName, info.groupPassword, info.groupIsPublic);
}

void RoomLobbyView::submitLobbyCreateJoin()
{
    AooServerConnectionInfo info;
    if (!readLobbyConnectionInfo(info))
        return;
    info.groupName = publicRoomNameEditor.getText().trim();
    if (info.groupName.isEmpty()) {
        setPublicStatus(PublicStatusKind::custom, TRANS("Enter a room name first."), true);
        highlightFieldError(FieldError::publicRoomName);
        publicRoomNameEditor.grabKeyboardFocus();
        return;
    }
    info.groupPassword = lobbyPasswordEditor.getText();
    setEditorError(lobbyPasswordEditor, false);
    info.groupIsPublic = info.groupPassword.isEmpty();
    joinLobbyRoom(info);
}

void RoomLobbyView::submitPrivateRoomJoin()
{
    const auto serverText = processor.isLiveModeEnabled() ? rawPrivateServer : privateServerEditor.getText();
    const auto address = RoomServerAddress::parse(serverText.trim());
    if (!address) {
        setPrivateStatus(PrivateStatusKind::custom, TRANS("Enter a server address (host or host:port)."), true);
        highlightFieldError(FieldError::privateServer);
        privateServerEditor.grabKeyboardFocus();
        return;
    }

    AooServerConnectionInfo info;
    info.userName = privateUsernameEditor.getText().trim();
    info.groupName = privateRoomEditor.getText().trim();
    info.groupPassword = privatePasswordEditor.getText();
    info.groupIsPublic = privateFormUsesPublicInvite;
    info.serverHost = address.host;
    info.serverPort = address.port;

    privateFormHasInvite = false;
    clearFieldErrors();
    if (onConnectWithInfo)
        onConnectWithInfo(info, false, false);
}

void RoomLobbyView::submitDirectConnect()
{
    const auto hostport = processor.isLiveModeEnabled() ? rawRemoteHost : remoteHostEditor.getText();
    const auto toks = juce::StringArray::fromTokens(hostport, ":/ ", "");
    juce::String host;
    int port = 11000;

    if (toks.size() >= 1)
        host = toks[0].trim();
    if (toks.size() >= 2)
        port = toks[1].trim().getIntValue();

    if (host.isNotEmpty() && port > 0 && port <= 65535) {
        auto* recvMuteParam = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramMainRecvMute);
        const bool unmuted = recvMuteParam == nullptr || recvMuteParam->getValue() == 0.0f;
        if (processor.connectRemotePeer(host, port, "", "", unmuted)) {
            if (onRequestClose)
                onRequestClose();
        }
    }
}

bool RoomLobbyView::attemptToPasteConnectionFromClipboard(AooServerConnectionInfo& info, bool explicitPaste)
{
    const auto text = RoomInvite::clipboardInvite(juce::SystemClipboard::getTextFromClipboard(), explicitPaste);
    if (text.isEmpty())
        return false;

    const auto invite = RoomInvite::parseShortInvite(text);
    if (invite.code.isNotEmpty()) {
        info.groupName = invite.code;
        info.groupPassword.clear();
        info.groupIsPublic = false;
        info.serverHost = invite.server.host;
        info.serverPort = invite.server.port;
    } else {
        RoomInvite::ParameterInvite paramInvite;
        if (!RoomInvite::parseParameterLink(juce::URL(text), paramInvite))
            return false;
        info.groupName = paramInvite.groupName;
        info.groupPassword = paramInvite.groupPassword;
        info.groupIsPublic = paramInvite.groupIsPublic;
        info.serverHost = paramInvite.server.host;
        info.serverPort = paramInvite.server.port;
    }

    return explicitPaste ||
           RoomInvite::shouldOpenClipboardInvite(processor.getSupportDir().getChildFile("last-clipboard-invite"),
                                                 juce::SHA256(text.toUTF8()).toHexString());
}

void RoomLobbyView::showPastedConnection(const AooServerConnectionInfo& info)
{
    updatePrivateServerFields(info);
    if (info.groupIsPublic)
        privateRoomEditor.setText(info.groupName, false);
    privateFormHasInvite = true;
    privateFormUsesPublicInvite = info.groupIsPublic;
    if (info.serverHost.isNotEmpty()) {
        rawPrivateServer = connectionHostText(info);
        privateServerEditor.setText(displayServerText(rawPrivateServer), false);
    }

    const auto serverText = processor.isLiveModeEnabled() ? rawPrivateServer : privateServerEditor.getText();
    if (RoomServerAddress::parse(serverText.trim())) {
        setPrivateStatus(PrivateStatusKind::pastedReady);
    } else {
        setPrivateStatus(PrivateStatusKind::custom, TRANS("Enter a server address (host or host:port)."), true);
        highlightFieldError(FieldError::privateServer);
        if (privateServerEditor.isShowing())
            privateServerEditor.grabKeyboardFocus();
    }
}

bool RoomLobbyView::copyInfoToClipboard()
{
    const bool joined = processor.isConnectedToServer() && processor.getCurrentJoinedGroup().isNotEmpty();

    juce::String groupName;
    juce::String groupPassword;
    if (joined) {
        groupName = currConnectionInfo.groupName;
        groupPassword = currConnectionInfo.groupPassword;
    } else {
        groupName = privateRoomEditor.getText().trim();
        groupPassword = privatePasswordEditor.getText();
    }

    if (groupName.isEmpty())
        return false;

    const bool isPublic = joined ? currConnectionInfo.groupIsPublic : privateFormUsesPublicInvite;
    const auto manualServerText =
        processor.isLiveModeEnabled() ? rawPrivateServer : privateServerEditor.getText();
    const auto server = joined ? RoomServerAddress::parse(connectionHostText(currConnectionInfo))
                               : RoomServerAddress::parse(manualServerText.trim());
    const auto invite = !isPublic && groupPassword.isEmpty() && RoomInvite::parseCode(groupName) == groupName
                            ? RoomInvite::link(groupName, server)
                            : RoomInvite::parameterLink(groupName, groupPassword, isPublic, server);
    const auto message = TRANS("Share this link with others to connect with SonoRoom:") + " \n" + invite + "\n";
    juce::SystemClipboard::copyTextToClipboard(message);
    return true;
}
