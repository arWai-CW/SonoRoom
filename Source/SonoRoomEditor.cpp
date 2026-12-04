// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "SonobusPluginProcessor.h"
#include "SonobusPluginEditor.h"
#include "RoomMicTest.h"

#include "PeersContainerView.h"
#include "RoomInvite.h"

#include <cmath>

using namespace SonoAudio;

namespace
{
const Colour simpleInk(0xff251e32), simpleCaption(0xff5f556d), simpleViolet(0xff654491);
const Colour simpleLavender(0xffeee6f8), simpleGold(0xffe8c766), simpleRose(0xfff9dfe7);

class SimpleRoomLookAndFeel : public SonoLookAndFeel
{
public:
    SimpleRoomLookAndFeel()
    {
        setColour(TextButton::textColourOffId, simpleInk);
        setColour(TextButton::textColourOnId, simpleViolet);
        setColour(TextButton::buttonOnColourId, simpleLavender);
        setColour(PopupMenu::backgroundColourId, Colour(0xfffffbff));
        setColour(PopupMenu::textColourId, simpleInk);
        setColour(PopupMenu::highlightedBackgroundColourId, simpleLavender);
        setColour(PopupMenu::highlightedTextColourId, simpleViolet);
        using Meter = foleys::LevelMeter;
        setColour(Meter::lmBackgroundColour, Colours::transparentBlack);
        setColour(Meter::lmMeterBackgroundColour, simpleLavender);
        setColour(Meter::lmMeterOutlineColour, Colours::transparentBlack);
        setColour(Meter::lmTicksColour, Colour(0xffb5a5c7));
        setColour(Meter::lmMeterGradientLowColour, Colour(0xff9e7cce));
        setColour(Meter::lmMeterGradientMidColour, simpleViolet);
        setColour(Meter::lmMeterGradientMaxColour, Colour(0xffaf7e1e));
        updateMeterGradients();
    }

    Typeface::Ptr getTypefaceForFont(const Font& font) override
    {
        return languageCode == "zh-hant" ? SonoLookAndFeel::getTypefaceForFont(font)
                                         : LookAndFeel_V4::getTypefaceForFont(font);
    }

    void drawMenuBarBackground(Graphics& g, int, int, bool, MenuBarComponent&) override
    {
        g.fillAll(Colour(0xfff7f2fb));
    }

    Font getTextButtonFont(TextButton&, int) override
    {
        return Font(14.0f, Font::bold);
    }

    void drawButtonBackground(Graphics& g, Button& button, const Colour& colour,
                              bool hovered, bool pressed) override
    {
        auto bounds = button.getLocalBounds().toFloat().reduced(1.0f);
        g.setColour(!button.isEnabled() ? colour.withMultipliedAlpha(0.55f)
                   : pressed ? colour.darker(0.13f) : hovered ? colour.darker(0.055f) : colour);
        g.fillRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
        if (button.hasKeyboardFocus(false)) {
            g.setColour(simpleViolet);
            g.drawRoundedRectangle(bounds, bounds.getHeight() * 0.5f, 1.5f);
        }
    }

    void fillTextEditorBackground(Graphics& g, int width, int height, TextEditor& editor) override
    {
        g.setColour(editor.findColour(TextEditor::backgroundColourId));
        g.fillRoundedRectangle(Rectangle<float>(1.0f, 1.0f, width - 2.0f, height - 2.0f), 9.0f);
    }

    void drawTextEditorOutline(Graphics& g, int width, int height, TextEditor& editor) override
    {
        const bool focused = editor.hasKeyboardFocus(true);
        g.setColour(editor.findColour(focused ? TextEditor::focusedOutlineColourId : TextEditor::outlineColourId));
        g.drawRoundedRectangle(Rectangle<float>(1.0f, 1.0f, width - 2.0f, height - 2.0f), 9.0f,
                               focused ? 1.5f : 1.0f);
    }
};

void styleSimpleButton(TextButton& button, Colour background = simpleLavender, Colour text = simpleViolet)
{
    button.setColour(TextButton::buttonColourId, background);
    button.setColour(TextButton::buttonOnColourId, background);
    button.setColour(TextButton::textColourOffId, text);
    button.setColour(TextButton::textColourOnId, text);
}

class SimplePeerMuteButton : public TextButton
{
    void paintButton(Graphics& g, bool hovered, bool pressed) override
    {
        TextButton::paintButton(g, hovered, pressed);
        Graphics::ScopedSaveState state(g);
        g.addTransform(AffineTransform::translation(getWidth() * 0.5f - 8.0f, getHeight() * 0.5f - 8.0f));
        g.setColour(getToggleState() ? Colour(0xff8a324e) : simpleViolet);
        Path speaker;
        speaker.startNewSubPath(1, 6);
        speaker.lineTo(4, 6);
        speaker.lineTo(8, 3);
        speaker.lineTo(8, 13);
        speaker.lineTo(4, 10);
        speaker.lineTo(1, 10);
        speaker.closeSubPath();
        g.fillPath(speaker);
        if (getToggleState()) {
            g.drawLine(11, 6, 15, 10, 1.5f);
            g.drawLine(11, 10, 15, 6, 1.5f);
        } else {
            Path wave;
            wave.startNewSubPath(11, 4);
            wave.quadraticTo(16, 8, 11, 12);
            g.strokePath(wave, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
        }
    }
};

class SimplePeerMeter : public Component, private Timer
{
public:
    SimplePeerMeter(SonobusAudioProcessor& owner, int peerIndex)
        : processor(owner), index(peerIndex)
    {
        setAccessible(false);
        startTimerHz(30);
    }

    ~SimplePeerMeter() override { stopTimer(); }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().withSizeKeepingCentre((float)getWidth(), 6.0f);
        g.setColour(simpleLavender);
        g.fillRoundedRectangle(bounds, 3.0f);
        g.setColour(simpleViolet);
        g.fillRoundedRectangle(bounds.withWidth(bounds.getWidth() * level), 3.0f);
    }

private:
    void timerCallback() override
    {
        if (!isShowing())
            return;
        const auto nowMs = Time::getMillisecondCounterHiRes();
        const auto decay = static_cast<float>(std::exp((lastUpdateMs - nowMs) / 300.0));
        lastUpdateMs = nowMs;
        const auto peak = processor.consumeRemotePeerRecvPeak(index);
        const auto measuredLevel = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(peak, -60.0f) + 60.0f) / 60.0f);
        const auto releasedLevel = level * decay;
        const auto nextLevel = jmax(measuredLevel, releasedLevel < 0.005f ? 0.0f : releasedLevel);
        if (level != nextLevel) {
            level = nextLevel;
            repaint();
        }
    }

    SonobusAudioProcessor& processor;
    const int index;
    double lastUpdateMs = Time::getMillisecondCounterHiRes();
    float level = 0.0f;
};

class SimpleParticipantRow : public Component
{
public:
    static constexpr int height = 52;

    SimpleParticipantRow(SonobusAudioProcessor& processor, int index)
        : meter(processor, index),
          volume(Slider::LinearHorizontal, Slider::NoTextBox)
    {
        name.setFont(Font(15.0f, Font::bold));
        name.setColour(Label::textColourId, simpleInk);
        name.setMinimumHorizontalScale(1.0f);
        connection.setFont(Font(12.0f));
        connection.setColour(Label::textColourId, simpleCaption);
        connection.setTooltip(TRANS("Estimated incoming audio latency and current jitter buffer"));
        volume.setTitle(TRANS("Participant volume"));
        volume.setWantsKeyboardFocus(true);
        volume.setRange(0.0, 2.0);
        volume.setSkewFactor(0.5);
        volume.setDoubleClickReturnValue(true, 1.0);
        volume.setScrollWheelEnabled(false);
        volume.setColour(Slider::trackColourId, simpleViolet);
        volume.setColour(Slider::backgroundColourId, Colour(0xffdcd0ea));
        volume.setColour(Slider::thumbColourId, simpleViolet);
        volume.onValueChange = [this, &processor, index] {
            if (representsPeer(processor, index))
                processor.setRemotePeerLevelGain(index, (float)volume.getValue());
        };

        styleSimpleButton(mute);
        mute.setColour(TextButton::buttonOnColourId, simpleRose);
        mute.setClickingTogglesState(true);
        mute.setWantsKeyboardFocus(true);
        mute.onClick = [this, &processor, index] {
            if (representsPeer(processor, index)) {
                if (mute.getToggleState())
                    processor.setRemotePeerRecvAllow(index, false);
                else
                    processor.setRemotePeerRecvActive(index, true);
            }
        };
        for (auto* child : std::initializer_list<Component*> { &name, &connection, &meter, &volume, &mute })
            addAndMakeVisible(child);
    }

    void update(SonobusAudioProcessor& processor, int index)
    {
        userName = processor.getRemotePeerUserName(index);
        name.setText(processor.getRemotePeerDisplayName(index), dontSendNotification);
        String connectionText;
        if (processor.isRemotePeerAwaitingRoomRoster(index) || processor.isRemotePeerRetrying(index)) {
            connectionText = TRANS("Reconnecting...");
        } else if (processor.getRemotePeerConnected(index)) {
            connectionText = processor.getRemotePeerRelayed(index) ? TRANS("Relayed") : TRANS("Direct");
            SonobusAudioProcessor::LatencyInfo latency;
            if (processor.getRemotePeerLatencyInfo(index, latency) && latency.pingMs > 0.0f
                && std::isfinite(latency.incomingMs) && latency.incomingMs > 0.0f)
                connectionText << " | " << String(latency.incomingMs, 0) << " ms";
            connectionText << " | " << TRANS("Buffer") << " " << String(processor.getRemotePeerBufferTime(index), 0) << " ms";
        }
        connection.setText(connectionText, dontSendNotification);
        const bool muted = !processor.getRemotePeerRecvAllow(index);
        mute.setToggleState(muted, dontSendNotification);
        const auto action = muted ? TRANS("Unmute participant") : TRANS("Mute participant");
        mute.setTitle(action);
        mute.setTooltip(action);
        if (!volume.isMouseButtonDown())
            volume.setValue(processor.getRemotePeerLevelGain(index), dontSendNotification);
    }

    void resized() override
    {
        auto row = getLocalBounds().withTrimmedBottom(6).reduced(8, 6);
        volume.setBounds(row.removeFromRight(jmin(132, row.getWidth() / 3)));
        row.removeFromRight(5);
        mute.setBounds(row.removeFromRight(34));
        row.removeFromRight(9);
        auto identity = row.removeFromLeft(jmax(row.getWidth() * 3 / 5, jmin(176, row.getWidth())));
        name.setBounds(identity.removeFromTop(19));
        connection.setBounds(identity);
        meter.setBounds(row.reduced(0, 8));
    }

    void paint(Graphics& g) override
    {
        g.setColour(Colour(0xfff7f2fc));
        g.fillRoundedRectangle(getLocalBounds().withTrimmedBottom(6).toFloat(), 12.0f);
    }

private:
    bool representsPeer(SonobusAudioProcessor& processor, int index) const
    {
        return index < processor.getNumberRemotePeers() && processor.getRemotePeerUserName(index) == userName;
    }

    String userName;
    Label name, connection;
    SimplePeerMeter meter;
    Slider volume;
    SimplePeerMuteButton mute;
};

class SimplePendingRow : public Component
{
public:
    SimplePendingRow()
    {
        name.setFont(Font(15.0f, Font::bold));
        name.setColour(Label::textColourId, simpleInk);
        status.setColour(Label::textColourId, simpleCaption);
        styleSimpleButton(advanced);
        addAndMakeVisible(name);
        addAndMakeVisible(status);
        addAndMakeVisible(advanced);
    }

    void update(const PeersContainerView::PendingPeerStatus& peer)
    {
        using State = PeersContainerView::PendingPeerStatus;
        name.setText(peer.name, dontSendNotification);
        status.setText(peer.state == State::blocked ? TRANS("Blocked") : peer.state == State::failed
            ? TRANS("Couldn't connect") : TRANS("Connecting..."), dontSendNotification);
        advanced.setVisible(peer.state != State::connecting);
    }

    void resized() override
    {
        auto row = getLocalBounds().withTrimmedBottom(6).reduced(8, 5);
        advanced.setBounds(row.removeFromRight(94).reduced(2, 2));
        name.setBounds(row.removeFromTop(row.getHeight() / 2));
        status.setBounds(row);
    }

    void paint(Graphics& g) override
    {
        g.setColour(Colour(0xfff7f2fc));
        g.fillRoundedRectangle(getLocalBounds().withTrimmedBottom(6).toFloat(), 12.0f);
    }

    TextButton advanced { TRANS("Advanced") };

private:
    Label name, status;
};
}

class SonobusAudioProcessorEditor::RoomSurface : public Component
{
public:
    explicit RoomSurface(SonobusAudioProcessor& processor)
        : meter(foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal)
    {
        setLookAndFeel(&look);
        setOpaque(true);
        title.setFont(Font(34.0f, Font::bold));
        title.setColour(Label::textColourId, simpleInk);
        for (auto* label : { &subtitle, &nameLabel, &serverLabel, &codeLabel, &status, &waiting, &inputLabel })
            label->setColour(Label::textColourId, simpleCaption);
        participantTitle.setFont(Font(17.0f, Font::bold));
        participantTitle.setColour(Label::textColourId, simpleInk);
        roomLink.setColour(Label::textColourId, simpleViolet);
        intro.setColour(Label::textColourId, simpleViolet);
        intro.setFont(Font(12.0f, Font::bold).withExtraKerningFactor(0.08f));
        status.setMinimumHorizontalScale(1.0f);

        for (auto* field : { &name, &server, &code }) {
            field->setColour(TextEditor::backgroundColourId, Colour(0xfff8f4fc));
            field->setColour(TextEditor::outlineColourId, Colour(0xffdfd3ec));
            field->setColour(TextEditor::focusedOutlineColourId, simpleViolet);
            field->setColour(TextEditor::textColourId, simpleInk);
            field->setColour(TextEditor::highlightColourId, simpleLavender);
            field->setColour(TextEditor::highlightedTextColourId, simpleInk);
            field->setColour(CaretComponent::caretColourId, simpleViolet);
            field->setIndents(10, 6);
        }
        name.setTitle(TRANS("Your name"));
        name.setInputRestrictions(AooServerConnectionInfo::maxNicknameLength);
        server.setTitle(TRANS("Server address"));
        server.setTextToShowWhenEmpty("host[:port]", simpleCaption);
        code.setTitle(TRANS("Room code or invite link"));
        code.setTextToShowWhenEmpty("room:CODE@host[:port]", simpleCaption);

        for (auto* button : { &advanced, &audioSettings, &micTest, &join, &create, &lobby, &copy, &copyCode, &leave, &mute, &reverb })
            styleSimpleButton(*button);
        styleSimpleButton(join, simpleGold, simpleInk);
        styleSimpleButton(create, simpleGold, simpleInk);
        styleSimpleButton(leave, simpleRose, Colour(0xff8a324e));
        mute.setColour(TextButton::buttonOnColourId, simpleRose);
        mute.setClickingTogglesState(true);
        muteAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            processor.getValueTreeState(), SonobusAudioProcessor::paramMainSendMute, mute);
        meter.setMeterSource(&processor.getSendMeterSource());
        meter.setAccessible(false);
        peers.setViewedComponent(&participantList, false);
        peers.setScrollBarsShown(true, false);
        peers.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0xffc8b6e2));

        for (auto* item : std::initializer_list<Component*> { &intro, &title, &subtitle, &nameLabel,
                            &serverLabel, &codeLabel, &status, &roomLink, &participantTitle, &inputLabel,
                            &waiting, &name, &server, &code, &advanced, &audioSettings, &micTest, &join, &create, &lobby, &copy, &leave,
                            &copyCode, &mute, &reverb, &meter, &peers })
            addAndMakeVisible(item);
    }

    ~RoomSurface() override { setLookAndFeel(nullptr); }

    void paint(Graphics& g) override
    {
        g.setGradientFill(ColourGradient(Colour(0xfff7f2fb), 0.0f, 0.0f,
                                        Colour(0xffdfd0f1), (float)getWidth(), (float)getHeight(), false));
        g.fillAll();
        Path surface;
        surface.addRoundedRectangle(card.toFloat(), 16.0f);
        DropShadow(Colour(0x26533374), 14, { 0, 4 }).drawForPath(g, surface);
        g.setColour(Colour(0xf9ffffff));
        g.fillPath(surface);
    }

    void setRoom(bool joined)
    {
        micTest.setVisible(!joined);
        for (auto* item : std::initializer_list<Component*> { &nameLabel, &serverLabel, &codeLabel,
                            &name, &server, &code, &join, &create, &lobby })
            item->setVisible(!joined);
        for (auto* item : std::initializer_list<Component*> { &roomLink, &participantTitle, &inputLabel, &copy, &copyCode,
                            &leave, &mute, &reverb, &meter })
            item->setVisible(joined);
        inRoom = joined;
    }

    void updateParticipants(SonobusAudioProcessor& processor, int count,
                            const Array<PeersContainerView::PendingPeerStatus>& pending)
    {
        const bool needsLayout = participantRows.size() != count || pendingRows.size() != pending.size();
        while (participantRows.size() > count)
            participantRows.removeLast();
        while (participantRows.size() < count)
            participantList.addAndMakeVisible(participantRows.add(new SimpleParticipantRow(processor, participantRows.size())));
        for (int i = 0; i < count; ++i)
            participantRows[i]->update(processor, i);

        while (pendingRows.size() > pending.size())
            pendingRows.removeLast();
        while (pendingRows.size() < pending.size()) {
            auto* row = pendingRows.add(new SimplePendingRow());
            row->advanced.onClick = advanced.onClick;
            participantList.addAndMakeVisible(row);
        }
        for (int i = 0; i < pending.size(); ++i)
            pendingRows[i]->update(pending.getReference(i));

        const int total = count + pending.size();
        peers.setVisible(inRoom && total > 0);
        waiting.setVisible(inRoom && total == 0);
        participantTitle.setText(TRANS("Participants") + " (" + String(total + 1) + ")", dontSendNotification);
        if (needsLayout)
            layoutParticipants();
    }

    void layoutParticipants()
    {
        constexpr int rowHeight = SimpleParticipantRow::height;
        participantList.setSize(peers.getMaximumVisibleWidth(), (participantRows.size() + pendingRows.size()) * rowHeight);
        const auto width = peers.getMaximumVisibleWidth();
        participantList.setSize(width, participantList.getHeight());
        for (int i = 0; i < participantRows.size(); ++i)
            participantRows[i]->setBounds(0, i * rowHeight, width, rowHeight);
        for (int i = 0; i < pendingRows.size(); ++i)
            pendingRows[i]->setBounds(0, (i + participantRows.size()) * rowHeight, width, rowHeight);
    }

    void resized() override
    {
        const auto area = getLocalBounds().reduced(getWidth() < 430 ? 10 : 32, 12);
        const auto width = jmin(area.getWidth(), inRoom ? 800 : 530);
        const auto height = inRoom ? area.getHeight() : jmin(400, area.getHeight());
        card = area.withSizeKeepingCentre(width, height);
        auto body = card.reduced(width < 400 ? 12 : 24, height < 340 ? 8 : 18);
        auto top = body.removeFromTop(28);
        advanced.setBounds(top.removeFromRight(94));
        top.removeFromRight(8);
        audioSettings.setBounds(top.removeFromRight(124));
        top.removeFromRight(8);
        if (!inRoom) {
            micTest.setBounds(top.removeFromRight(84));
            top.removeFromRight(8);
        }
        intro.setBounds(top);
        intro.setVisible(top.getWidth() >= intro.getFont().getStringWidth(intro.getText()) + 8);
        title.setBounds(body.removeFromTop(42));
        if (inRoom) {
            auto invite = body.removeFromTop(30);
            copy.setBounds(invite.removeFromRight(88));
            if (copyCode.isVisible()) {
                invite.removeFromRight(6);
                copyCode.setBounds(invite.removeFromRight(88));
            }
            roomLink.setBounds(invite);
            body.removeFromTop(8);
            auto input = body.removeFromTop(32);
            mute.setBounds(input.removeFromRight(105));
            input.removeFromRight(8);
            inputLabel.setBounds(input.removeFromLeft(jmin(180, input.getWidth() * 2 / 3)));
            meter.setBounds(input.reduced(4, 8));
            body.removeFromTop(8);
            participantTitle.setBounds(body.removeFromTop(24));
            auto actions = body.removeFromBottom(32);
            leave.setBounds(actions.removeFromRight(98));
            reverb.setBounds(actions.removeFromLeft(112));
            status.setBounds(body.removeFromBottom(24));
            waiting.setBounds(body);
            peers.setBounds(body);
            layoutParticipants();
            subtitle.setBounds({});
        } else {
            subtitle.setBounds(height >= 360 ? body.removeFromTop(24) : Rectangle<int>());
            nameLabel.setBounds(body.removeFromTop(17));
            name.setBounds(body.removeFromTop(28));
            body.removeFromTop(4);
            serverLabel.setBounds(body.removeFromTop(17));
            server.setBounds(body.removeFromTop(28));
            body.removeFromTop(4);
            codeLabel.setBounds(body.removeFromTop(17));
            auto entry = body.removeFromTop(28);
            join.setBounds(entry.removeFromRight(88));
            entry.removeFromRight(8);
            code.setBounds(entry);
            body.removeFromTop(6);
            auto actions = body.removeFromTop(32);
            lobby.setBounds(actions.removeFromRight(88));
            actions.removeFromRight(8);
            create.setBounds(actions);
            status.setBounds(body.removeFromTop(36));
        }
        repaint();
    }

    SimpleRoomLookAndFeel look;
    Label intro { {}, TRANS("LIVE MUSIC TOGETHER") };
    Label title { {}, TRANS("SonoRoom") };
    Label subtitle { {}, TRANS("Create a room or join a friend to start playing.") };
    Label nameLabel { {}, TRANS("Your name") };
    Label serverLabel { {}, TRANS("Server address") };
    Label codeLabel { {}, TRANS("Room code or invite link") };
    Label status;
    Label roomLink;
    String shareableRoomCode, shareableRoomLink;
    Label inputLabel { {}, TRANS("Your input") };
    Label participantTitle;
    Label waiting { {}, TRANS("Waiting for someone to join. Send them your link.") };
    TextEditor name, server, code;
    TextButton advanced { TRANS("Advanced") }, audioSettings { TRANS("Audio Settings") }, micTest { TRANS("Mic Test") },
        join { TRANS("Join") }, create { TRANS("Create room") },
        lobby { TRANS("Lobby") }, copy { TRANS("Copy link") }, copyCode { TRANS("Copy code") },
        leave { TRANS("Leave room") }, mute { TRANS("Mute input") },
        reverb { TRANS("Shared reverb") };
    foleys::LevelMeter meter;
    Component participantList;
    OwnedArray<SimpleParticipantRow> participantRows;
    OwnedArray<SimplePendingRow> pendingRows;
    Viewport peers;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> muteAttachment;
    Rectangle<int> card;
    bool inRoom = false;
};

void SonobusAudioProcessorEditor::RoomSurfaceDeleter::operator()(RoomSurface* surface) const
{
    delete surface;
}

void SonobusAudioProcessorEditor::setupSimpleRoom()
{
    roomHome.reset(new RoomSurface(processor));
    roomHome->name.setText(processor.getCurrentUsername(), false);
    roomHome->name.onTextChange = [this] {
        const auto name = roomHome->name.getText().trim();
        if (name.isNotEmpty())
            processor.setCurrentUsername(name);
    };
    roomHome->code.onReturnKey = [this] { joinFromInvite(roomHome->code.getText()); };
    roomHome->server.setText(processor.getRoomServerAddress(), false);
    roomHome->server.onTextChange = [this] { processor.setRoomServerAddress(roomHome->server.getText().trim()); };
    roomHome->server.onReturnKey = [this] {
        if (roomHome->code.getText().isNotEmpty())
            joinFromInvite(roomHome->code.getText());
    };
    roomHome->join.onClick = roomHome->code.onReturnKey;
    roomHome->create.onClick = [this] {
        if (processor.isRetryingServerConnection()) {
            processor.disconnectFromServer();
            setSimpleRoomStatus({});
            updatePeerState(true);
        } else {
            joinFromInvite(RoomInvite::createCode(), {}, true);
        }
    };
    roomHome->lobby.onClick = [this] {
        AooServerConnectionInfo info;
        if (readSimpleRoomServer(info)) {
            showConnectPopup(true);
            mConnectView->setUsernameFields(processor.getCurrentUsername());
            mConnectView->showPublicGroupTab();
        }
    };
    roomHome->copy.onClick = [this] {
        SystemClipboard::copyTextToClipboard(roomHome->shareableRoomLink);
        roomHome->status.setText(TRANS("Link copied."), dontSendNotification);
    };
    roomHome->copyCode.onClick = [this] {
        SystemClipboard::copyTextToClipboard(roomHome->shareableRoomCode);
        roomHome->status.setText(TRANS("Code copied."), dontSendNotification);
    };
    roomHome->leave.onClick = [this] {
        processor.disconnectFromServer();
        roomHome->status.setText({}, dontSendNotification);
        updatePeerState(true);
    };
    roomHome->reverb.onClick = mSharedReverbButton.onClick;
    roomHome->advanced.onClick = [this] { showSimpleRoom(false); };
    roomHome->audioSettings.onClick = [this] {
        if (showStandaloneAudioSettings)
            showStandaloneAudioSettings();
    };
    roomHome->micTest.onClick = [this] {
        DialogWindow::LaunchOptions options;
        options.content.setOwned(new RoomMicTest(processor));
        options.dialogTitle = TRANS("Mic Test");
        options.dialogBackgroundColour = options.content->getLookAndFeel().findColour(ResizableWindow::backgroundColourId);
        options.componentToCentreAround = this;
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        micTestDialog = options.launchAsync();
    };
    simpleViewButton.setButtonText(TRANS("Simple view"));
    simpleViewButton.onClick = [this] { showSimpleRoom(true); };
    mTopLevelContainer->addAndMakeVisible(simpleViewButton);
    addAndMakeVisible(roomHome.get());
    showSimpleRoom(true);
}

bool SonobusAudioProcessorEditor::isSimpleRoomVisible() const
{
    return roomHome && roomHome->isVisible();
}

bool SonobusAudioProcessorEditor::layoutSimpleRoom(juce::Rectangle<int> bounds)
{
    if (!isSimpleRoomVisible())
        return false;

    roomHome->setBounds(bounds);
    roomHome->resized();
    return true;
}

void SonobusAudioProcessorEditor::setSimpleRoomStatus(const String& status)
{
    if (roomHome)
        roomHome->status.setText(status, dontSendNotification);
}

void SonobusAudioProcessorEditor::refreshSimpleRoomParticipants()
{
    if (!isSimpleRoomVisible() || !currConnected || currGroup.isEmpty())
        return;

    const auto rate = processor.getSampleRate();
    const auto block = processor.getBlockSize();
    roomHome->inputLabel.setText(rate > 0 && block > 0
        ? TRANS("Device buffer") + ": " + String(1000.0 * block / rate, 1) + " ms"
        : TRANS("Your input"), dontSendNotification);
    roomHome->updateParticipants(processor, processor.getNumberRemotePeers(),
                                 mPeerContainer->getPendingPeers(currGroup));
}

void SonobusAudioProcessorEditor::handleURL(const String & urlstr, const String & usernameOverride)
{
    const auto text = urlstr.trim().unquoted();
    if (text.startsWithIgnoreCase("sonoroom://") || RoomInvite::isParameterLink(URL(text))) {
        if (currConnected && currGroup.isNotEmpty()) {
            if (roomHome && roomHome->isVisible())
                roomHome->status.setText(TRANS("Leave your current room before opening another invitation."), dontSendNotification);
            return;
        }
        joinFromInvite(text, usernameOverride);
    }
}

void SonobusAudioProcessorEditor::joinFromInvite(const String& text, const String& usernameOverride, bool creating)
{
    if (roomJoinPending || processor.isRetryingServerConnection())
        return;

    if (roomHome && usernameOverride.isNotEmpty()) {
        if (!isSimpleRoomVisible())
            showSimpleRoom(true);
        roomHome->name.setText(usernameOverride.substring(0, AooServerConnectionInfo::maxNicknameLength), false);
    }

    const auto name = roomHome && roomHome->isVisible()
        ? roomHome->name.getText().trim() : processor.getCurrentUsername();
    if (name.isEmpty()) {
        if (roomHome) {
            roomHome->code.setText(text, false);
            roomHome->status.setText(TRANS("Enter your name first."), dontSendNotification);
            if (roomHome->name.isShowing())
                roomHome->name.grabKeyboardFocus();
        }
        return;
    }

    AooServerConnectionInfo info {};
    info.userName = name;
    const auto link = RoomInvite::extractLink(text);
    const auto& invite = link.isNotEmpty() ? link : text;
    const auto shortInvite = RoomInvite::parseShortInvite(invite);
    info.groupName = shortInvite.code;
    info.serverHost = shortInvite.server.host;
    info.serverPort = shortInvite.server.port;
    const URL url(invite);
    if (info.groupName.isEmpty()
        && (!mConnectView->handleSonobusURL(url, info)
            || info.groupName.length() > AooServerConnectionInfo::maxRoomNameLength)) {
        if (roomHome)
            roomHome->status.setText(TRANS("Enter a valid room code or invitation link."), dontSendNotification);
        return;
    }

    if (roomHome)
        roomHome->code.setText(invite, false);
    if (info.serverHost.isNotEmpty()) {
        processor.setRoomServerAddress(RoomServerAddress::Address { info.serverHost, info.serverPort }.toString());
        updateSimpleRoomServerField();
    } else if (!readSimpleRoomServer(info)) {
        return;
    }

    if (roomHome) {
        roomJoinPending = true;
        if (creating)
            roomCodeToCopy = RoomInvite::shareableCode(info.groupName, { info.serverHost, info.serverPort });
        roomHome->status.setText(TRANS("Joining room..."), dontSendNotification);
        roomHome->join.setEnabled(false);
        roomHome->create.setEnabled(false);
        roomHome->lobby.setEnabled(false);
    }
    mConnectView->connectWithInfo(info);
}

bool SonobusAudioProcessorEditor::readSimpleRoomServer(AooServerConnectionInfo& info)
{
    const auto address = RoomServerAddress::parse(isSimpleRoomVisible() ? roomHome->server.getText()
                                                                      : processor.getRoomServerAddress());
    if (!address) {
        const auto message = TRANS("Enter a server address (host[:port]).");
        if (roomHome) {
            showSimpleRoom(true);
            roomHome->status.setText(message, dontSendNotification);
            if (roomHome->server.isShowing())
                roomHome->server.grabKeyboardFocus();
        } else {
            AlertWindow::showMessageBoxAsync(AlertWindow::InfoIcon, TRANS("Server address required"), message);
        }
        return false;
    }
    processor.setRoomServerAddress(address.toString());
    info.serverHost = address.host;
    info.serverPort = address.port;
    return true;
}

void SonobusAudioProcessorEditor::updateSimpleRoomServerField()
{
    if (roomHome)
        roomHome->server.setText(processor.getRoomServerAddress(), false);
}

void SonobusAudioProcessorEditor::finishInviteJoin(const String& status)
{
    if (!roomJoinPending)
        return;
    roomJoinPending = false;
    auto copyStatus = status;
    if (copyStatus.isEmpty() && roomCodeToCopy.isNotEmpty()) {
        SystemClipboard::copyTextToClipboard(roomCodeToCopy);
        copyStatus = TRANS("Room created. Code copied.");
    }
    roomCodeToCopy.clear();
    roomHome->join.setEnabled(true);
    roomHome->create.setEnabled(true);
    roomHome->lobby.setEnabled(true);
    roomHome->status.setText(copyStatus, dontSendNotification);
}

void SonobusAudioProcessorEditor::showSimpleRoom(bool show)
{
    if (show != roomHome->isVisible()) {
        const auto name = processor.getCurrentUsername();
        if (show) {
            roomHome->name.setText(name, false);
            updateSimpleRoomServerField();
        } else
            mConnectView->setUsernameFields(name);
    }
    if (show)
        showConnectPopup(false);
    roomHome->setVisible(show);
    mTopLevelContainer->setVisible(!show);
    if (mMenuBar)
        mMenuBar->setLookAndFeel(show ? &roomHome->look : nullptr);
    updateSimpleRoom();
    updateLayout();
    resized();
}

void SonobusAudioProcessorEditor::updateSimpleRoom()
{
    if (!roomHome)
        return;

    const bool joined = currConnected && currGroup.isNotEmpty();
    const bool reconnecting = processor.isRetryingServerConnection();
    roomHome->setRoom(joined);
    roomHome->create.setButtonText(reconnecting ? TRANS("Cancel reconnect") : TRANS("Create room"));
    roomHome->join.setEnabled(!roomJoinPending && !reconnecting);
    roomHome->lobby.setEnabled(!roomJoinPending && !reconnecting);
    if (joined && isSimpleRoomVisible())
        refreshSimpleRoomParticipants();
    else
        roomHome->updateParticipants(processor, 0, {});
    roomHome->title.setText(joined ? TRANS("Room") + " " + currGroup : TRANS("SonoRoom"), dontSendNotification);
    const auto code = RoomInvite::parseCode(currGroup);
    const bool shortInvite = code.isNotEmpty() && code == currGroup && !currConnectionInfo.groupIsPublic
        && currConnectionInfo.groupPassword.isEmpty();
    roomHome->copy.setVisible(joined && shortInvite);
    roomHome->copyCode.setVisible(joined && shortInvite);
    const auto server = RoomServerAddress::Address { currConnectionInfo.serverHost, currConnectionInfo.serverPort };
    roomHome->shareableRoomCode = shortInvite ? RoomInvite::shareableCode(code, server) : String();
    roomHome->shareableRoomLink = shortInvite ? RoomInvite::link(code, server) : String();
    roomHome->roomLink.setText(shortInvite ? roomHome->shareableRoomCode : TRANS("Use Advanced to share this room."), dontSendNotification);
    const bool muted = processor.getValueTreeState().getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0;
    roomHome->mute.setButtonText(muted ? TRANS("Unmute input") : TRANS("Mute input"));

    if (roomHome->isVisible())
        resized();
}
