#pragma once

// Studio One style console mixer for the SonoRoom room surface.
// Peer, Metronome, Shared Reverb and Master channels share one identical
// vertical strip chrome so every horizontal band lines up across the console.

#include "RoomMixerInsertRack.h"
#include "RoomMixerInputsStrip.h"

namespace roommixer
{
// ---------------------------------------------------------------------------
// PeerStrip
// ---------------------------------------------------------------------------
class PeerStrip final : public StripBase
{
public:
    using Peer = SonobusAudioProcessor::MixerPeer;
    using Control = SonobusAudioProcessor::MixerControl;
    static constexpr int width = 100;

    PeerStrip(SonobusAudioProcessor& p, const Peer& peer,
              std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xffd8be4e), width),
          processor(p),
          target(peer.insert),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(peer.insert, peer.name)
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        // power glyph is lit while any insert is active; clicking it when lit
        // bypasses everything, clicking it when dark re-engages the chain.
        // State is derived from the chain in InsertRack::refresh().
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState(); // lit means active: bypass all
            if (auto insert = target.lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    if (insert->getPlugin(i))
                        insert->setBypassed(i, makeBypassed);
            insertRack.refresh();
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<PeerStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, target, footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        addAndMakeVisible(insertRack);
        fx.setClickingTogglesState(false);
        // read-only status indicator: lit while shared reverb is active in the
        // room. Per-peer sends into the shared reverb are not a mixer control.
        sendPower.setClickingTogglesState(false);
        sendPower.setInterceptsMouseClicks(false, false);
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        addAndMakeVisible(sendPower);
        sendStatus.setFont(console::stripFont(9.0f));
        sendStatus.setColour(juce::Label::textColourId, console::textDim);
        sendStatus.setJustificationType(juce::Justification::centredLeft);
        addChildComponent(sendStatus);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            change(Control::reverbPreFader, preFaderButton.getToggleState() ? 1.0 : 0.0);
        };
        addChildComponent(preFaderButton);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute"));
        mute.onClick = [this] { change(Control::mute, mute.getToggleState() ? 1.0 : 0.0); };
        solo.setButtonText("S");
        solo.setTooltip(TRANS("Solo"));
        solo.onClick = [this] { change(Control::solo, solo.getToggleState() ? 1.0 : 0.0); };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        for (auto* b : { &mute, &solo, &fx })
            addAndMakeVisible(b);

        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Level"));
        fader.onValueChange = [this] { change(Control::gain, fader.getValue()); };
        panBar.onValueChange = [this] { change(Control::pan, panBar.getValue()); };
        meter.setRawPeakMode();
        lufsPlate.onResetLufs = [this] { processor.resetMixerPeerLoudness(target); };
        refresh(peer, 0);
    }

    ~PeerStrip() override
    {
        insertWindow.reset();
    }

    bool matches(const Peer& peer) const
    {
        return !target.owner_before(peer.insert) && !peer.insert.owner_before(target);
    }

    void refresh(const Peer& peer, int index)
    {
        footerTag = "CH " + juce::String(index + 1);
        footerName = peer.name;
        panBar.setEnabled(peer.canPan);
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(peer.pan, juce::dontSendNotification);
        if (!fader.isMouseButtonDown(true))
            fader.setValue(peer.gain, juce::dontSendNotification);
        mute.setToggleState(peer.muted, juce::dontSendNotification);
        solo.setToggleState(peer.soloed, juce::dontSendNotification);
        setChannelMode(peer.numChannels);
        if (peer.numChannels >= 2) {
            meter.setRawPeakMode(2);
            meter.pushRawPeak(peer.peak, peer.peakR);
        } else {
            meter.setRawPeakMode(1);
            meter.pushRawPeak(peer.peak);
        }
        lufsPlate.setIntegratedLufs(peer.integratedLufs);
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(peer.gain), 1));
        panPlate.setText(panText(panBar.getValue()));
        // shared reverb send status row + per-peer pre-fader override (host only)
        const bool sharedActive = processor.isSharedReverbAvailable();
        const bool showPreFader = processor.isSharedReverbHosting();
        bool sendsLayoutChanged = false;
        if (sharedActive != sendStatus.isVisible()) {
            sendStatus.setVisible(sharedActive);
            sendsLayoutChanged = true;
        }
        if (showPreFader != preFaderButton.isVisible()) {
            preFaderButton.setVisible(showPreFader);
            sendsLayoutChanged = true;
        }
        if (sendsLayoutChanged)
            layoutContent();
        sendPower.setToggleState(sharedActive, juce::dontSendNotification);
        preFaderButton.setToggleState(peer.reverbPreFader, juce::dontSendNotification);
        preFaderButton.setTooltip(peer.reverbPreFaderOverridden
            ? TRANS("Pre-fader send to shared reverb (channel override)")
            : TRANS("Pre-fader send to shared reverb"));
        insertRack.setChannelName(peer.name);
        insertRack.refresh();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setFont(console::stripFont(10.0f, juce::Font::bold));
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 57, bands::insertHeader);
        presetButton.setBounds(insertHeaderRect.getRight() - 34, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        addButton.setBounds(insertHeaderRect.getRight() - 17, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        insertRack.setBounds(insertWellRect.reduced(4, 2));
        // sends header: power icon + label, matching the bus strips
        sendPower.setBounds(sendsHeaderRect.getX() + 2, sendsHeaderRect.getY() + 3, 13, bands::sendsHeader - 6);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 17, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 20, bands::sendsHeader);
        // sends well content
        if (sendStatus.isVisible())
            sendStatus.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(6).withHeight(18));
        if (preFaderButton.isVisible())
            preFaderButton.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(28).withHeight(20));
        // buttons: 2 rows
        auto buttonsArea = buttonsRect.reduced(4, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        solo.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // blue send indicator bar in the sends well when shared reverb is active
        if (sendStatus.isVisible()) {
            auto row = sendStatus.getBounds();
            g.setColour(console::blue);
            g.fillRect(row.getX() - 5, row.getY() + 2, 3, row.getHeight() - 4);
        }
    }

private:
    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(target, footerName);
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(footerName + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(target), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

    void change(Control control, double value) { processor.setMixerPeerControl(target, control, value); }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        mute.setTooltip(TRANS("Mute"));
        solo.setTooltip(TRANS("Solo"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Level"));
        sendStatus.setText(TRANS("Shared Reverb"), juce::dontSendNotification);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        insertRack.refreshLocalizedText();
        repaint();
    }

private:
    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    juce::TextButton addButton;
    InsertRack insertRack;
    juce::Label sendStatus { {}, TRANS("Shared Reverb") };
    StudioButton preFaderButton { "Pre", console::amberSolo };
    StudioButton mute { "M", console::redMute };
    StudioButton solo { "S", console::amberSolo };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// SelfStreamStrip: the 'You (Stream)' console strip pinned at the far left.
// Drives the processor's dedicated stream-output insert chain so the OBS
// virtual device carries your effected voice, with local audition on 'S'.
// ---------------------------------------------------------------------------
class SelfStreamStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 100;

    explicit SelfStreamStrip(SonobusAudioProcessor& p,
                             std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xff34d399), width),
          processor(p),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(p.getSelfStreamInsert(), TRANS("You (Stream)"))
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        footerTag = "YOU";
        footerName = TRANS("You (Stream)");

        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState();
            if (auto insert = processor.getSelfStreamInsert().lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    if (insert->getPlugin(i))
                        insert->setBypassed(i, makeBypassed);
            insertRack.refresh();
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<SelfStreamStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, processor.getSelfStreamInsert(), footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        addAndMakeVisible(insertRack);

        // emerald-tinted purpose badge in the sends well
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        streamBadge.setFont(console::stripFont(9.0f, juce::Font::bold));
        streamBadge.setColour(juce::Label::textColourId, accent);
        streamBadge.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(streamBadge);
        sendPower.setClickingTogglesState(false);
        sendPower.setInterceptsMouseClicks(false, false);
        sendPower.setToggleState(true, juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        addAndMakeVisible(sendPower);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute in stream"));
        mute.onClick = [this] { processor.setSelfStreamMuted(mute.getToggleState()); };
        audition.setButtonText("S");
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        audition.onClick = [this] { processor.setSelfStreamAudition(audition.getToggleState()); };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        for (auto* b : { &mute, &audition, &fx })
            addAndMakeVisible(b);

        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Level"));
        fader.setValue(processor.getSelfStreamGain(), juce::dontSendNotification);
        fader.onValueChange = [this] {
            processor.setSelfStreamGain((float)fader.getValue());
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
        panBar.onValueChange = [this] {
            processor.setSelfStreamPan((float)panBar.getValue());
            panPlate.setText(panText(panBar.getValue()));
        };
        meter.setRawPeakMode(2);
        lufsPlate.onResetLufs = [this] { processor.resetSelfStreamLoudness(); };
        setChannelMode(2);
        startTimerHz(20);
        timerCallback();
    }

    ~SelfStreamStrip() override
    {
        stopTimer();
        insertWindow.reset();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setFont(console::stripFont(10.0f, juce::Font::bold));
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 57, bands::insertHeader);
        presetButton.setBounds(insertHeaderRect.getRight() - 34, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        addButton.setBounds(insertHeaderRect.getRight() - 17, insertHeaderRect.getY() + 3, 15, bands::insertHeader - 6);
        insertRack.setBounds(insertWellRect.reduced(4, 2));
        sendPower.setBounds(sendsHeaderRect.getX() + 2, sendsHeaderRect.getY() + 3, 13, bands::sendsHeader - 6);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 17, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 20, bands::sendsHeader);
        streamBadge.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(8).withHeight(20));
        auto buttonsArea = buttonsRect.reduced(4, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        audition.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // emerald indicator bar beside the purpose badge
        auto row = streamBadge.getBounds();
        g.setColour(accent);
        g.fillRect(row.getX() - 2, row.getY() + 2, 3, row.getHeight() - 4);
    }

    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        footerName = TRANS("You (Stream)");
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        mute.setTooltip(TRANS("Mute in stream"));
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Level"));
        insertRack.setChannelName(TRANS("You (Stream)"));
        insertRack.refreshLocalizedText();
        repaint();
    }

private:
    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(processor.getSelfStreamInsert(), TRANS("You (Stream)"));
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(TRANS("You (Stream)") + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(processor.getSelfStreamInsert()), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

    void timerCallback() override
    {
        float left = 0.0f, right = 0.0f;
        processor.getSelfStreamPeaks(left, right);
        meter.pushRawPeak(left, right);
        lufsPlate.setIntegratedLufs(processor.getSelfStreamIntegratedLufs());
        if (!fader.isMouseButtonDown(true)) {
            const float gain = processor.getSelfStreamGain();
            if (std::abs((float)fader.getValue() - gain) > 0.001f)
                fader.setValue(gain, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(gain), 1));
        }
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
        panPlate.setText(panText(panBar.getValue()));
        mute.setToggleState(processor.getSelfStreamMuted(), juce::dontSendNotification);
        audition.setToggleState(processor.getSelfStreamAudition(), juce::dontSendNotification);
        insertRack.refresh();
    }

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    juce::TextButton addButton;
    InsertRack insertRack;
    juce::Label streamBadge;
    StudioButton mute { "M", console::redMute };
    StudioButton audition { "S", console::amberSolo };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// MetronomeStrip
// ---------------------------------------------------------------------------
class MetronomeStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 100;

    explicit MetronomeStrip(SonobusAudioProcessor& p)
        : StripBase(juce::Colour(0xffe08b3e), width), processor(p)
    {
        insertHeaderLabel.setText(TRANS("Metronome"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Click"), juce::dontSendNotification);
        footerTag = "MET";
        footerName = TRANS("Metronome");

        power.setTooltip(TRANS("Metronome Enabled"));
        powerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetEnabled, power);
        addAndMakeVisible(power);

        // Hidden proxy slider: the SliderAttachment needs a real Slider, but
        // the UI shows the prominent direct-numeric BpmEntry instead of a
        // rotary dial. BpmEntry reads/writes through this slider.
        bpm.setSliderStyle(juce::Slider::LinearHorizontal);
        bpm.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        bpm.setTitle(TRANS("Tempo"));
        bpmAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetTempo, bpm);
        addChildComponent(bpm); // never visible
        bpmEntry.onChange = [this](double v) { bpm.setValue(v, juce::sendNotificationSync); };
        bpmEntry.getValue = [this] { return bpm.getValue(); };
        bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
        addAndMakeVisible(bpmEntry);

        {
            const auto& presets = SonoAudio::Metronome::getTimeSignaturePresets();
            for (int i = 0; i < (int) presets.size(); ++i)
                timeSigBox.addItem(i == 0 ? TRANS("No Accent") : juce::String(presets[(size_t) i].label), i + 1);
        }
        timeSigBox.setJustificationType(juce::Justification::centred);
        timeSigBox.setColour(juce::ComboBox::backgroundColourId, console::well.brighter(0.03f));
        timeSigBox.setColour(juce::ComboBox::outlineColourId, console::border);
        timeSigBox.setColour(juce::ComboBox::textColourId, console::textBright);
        timeSigBox.setColour(juce::ComboBox::arrowColourId, console::textDim);
        timeSigBox.setTitle(TRANS("Time Signature"));
        timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
        timeSigAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetTimeSig, timeSigBox);
        addAndMakeVisible(timeSigBox);

        syncHost.setButtonText(TRANS("Sync Host"));
        syncAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSyncMetToHost, syncHost);
        syncHost.setVisible(p.wrapperType != juce::AudioProcessor::wrapperType_Standalone);
        addChildComponent(syncHost);

        record.setButtonText(TRANS("Record"));
        record.setTooltip(TRANS("Record Metronome to File"));
        recordAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetIsRecorded, record);
        addAndMakeVisible(record);

        sendsPowerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sendsPower);
        addAndMakeVisible(sendsPower);

        sendRow.setButtonText(TRANS("Send to All"));
        sendRow.setTooltip(TRANS("Send Metronome Audio"));
        sendAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sendRow);
        addAndMakeVisible(sendRow);

        streamRow.setButtonText(TRANS("Stream Output"));
        streamRow.setTooltip(TRANS("Send Metronome to Stream"));
        streamRowAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetSendToStream, streamRow);
        addAndMakeVisible(streamRow);

        muteButton.setButtonText("M");
        muteButton.setTooltip(TRANS("Mute Metronome"));
        muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetMuted, muteButton);
        streamButton.setButtonText("STR");
        streamButton.setTooltip(TRANS("Send Metronome to Stream"));
        streamBtnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetSendToStream, streamButton);
        onButton.setButtonText("ON");
        onButton.setTooltip(TRANS("Metronome Enabled"));
        onAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetEnabled, onButton);
        sndButton.setButtonText("SND");
        sndButton.setTooltip(TRANS("Send Metronome Audio"));
        sndAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sndButton);
        for (auto* b : { &muteButton, &streamButton, &onButton, &sndButton })
            addAndMakeVisible(b);

        // paramMetGain is 0..1 (max = 0 dB). The range must match exactly:
        // with 0..2 the +6 dB tick would sit at the top and drags past 1.0
        // normalise out of the parameter's 0..1 domain.
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Metronome Gain"));
        gainAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetGain, fader);

        panBar.onValueChange = [this] {
            processor.setMetronomePan((float)panBar.getValue());
            panPlate.setText(panText(panBar.getValue()));
        };
        meter.setMeterSource(&processor.getMetronomeMeterSource(), 1);
        lufsPlate.onResetLufs = [this] { processor.resetMetronomeLoudness(); };
        setChannelMode(1);
        startTimerHz(10);
    }

    void layoutContent() override
    {
        power.setBounds(insertHeaderRect.getX() + 2, insertHeaderRect.getY() + 4, 13, bands::insertHeader - 8);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 18, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 21, bands::insertHeader);
        auto well = insertWellRect.reduced(4, 4);
        bpm.setBounds(0, 0, 0, 0);
        const int bpmH = juce::jmin(52, juce::jmax(34, well.getHeight() - 50));
        bpmEntry.setBounds(well.removeFromTop(bpmH));
        well.removeFromTop(4);
        if (well.getHeight() >= 20) {
            timeSigBox.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())));
            well.removeFromTop(4);
        } else {
            timeSigBox.setBounds(0, 0, 0, 0);
        }
        if (syncHost.isVisible() && well.getHeight() > 42) {
            syncHost.setBounds(well.removeFromTop(20).reduced(0, 1));
            well.removeFromTop(2);
        } else {
            syncHost.setBounds(0, 0, 0, 0);
        }
        record.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())).reduced(0, 1));
        sendsPower.setBounds(sendsHeaderRect.getX() + 2, sendsHeaderRect.getY() + 3, 13, bands::sendsHeader - 6);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 17, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 20, bands::sendsHeader);
        auto sendsWell = sendsWellRect.reduced(4, 0).withTrimmedTop(6);
        sendRow.setBounds(sendsWell.removeFromTop(20));
        sendsWell.removeFromTop(4);
        streamRow.setBounds(sendsWell.removeFromTop(juce::jmin(20, sendsWell.getHeight())));
        auto buttonsArea = buttonsRect.reduced(4, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        muteButton.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        streamButton.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        auto row2 = buttonsArea.removeFromTop(17);
        onButton.setBounds(row2.removeFromLeft(row2.getWidth() / 2).reduced(1, 0));
        sndButton.setBounds(row2.reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Metronome"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Click"), juce::dontSendNotification);
        footerName = TRANS("Metronome");
        power.setTooltip(TRANS("Metronome Enabled"));
        bpm.setTitle(TRANS("Tempo"));
        bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
        timeSigBox.changeItemText(1, TRANS("No Accent"));
        timeSigBox.setTitle(TRANS("Time Signature"));
        timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
        syncHost.setButtonText(TRANS("Sync Host"));
        record.setButtonText(TRANS("Record"));
        record.setTooltip(TRANS("Record Metronome to File"));
        sendRow.setButtonText(TRANS("Send to All"));
        sendRow.setTooltip(TRANS("Send Metronome Audio"));
        streamRow.setButtonText(TRANS("Stream Output"));
        streamRow.setTooltip(TRANS("Send Metronome to Stream"));
        muteButton.setTooltip(TRANS("Mute Metronome"));
        streamButton.setTooltip(TRANS("Send Metronome to Stream"));
        onButton.setTooltip(TRANS("Metronome Enabled"));
        sndButton.setTooltip(TRANS("Send Metronome Audio"));
        fader.setTitle(TRANS("Metronome Gain"));
        repaint();
    }

private:
    void timerCallback() override
    {
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(processor.getMetronomePan(), juce::dontSendNotification);
        panPlate.setText(panText(panBar.getValue()));
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        bpmEntry.refreshDisplay();
        lufsPlate.setIntegratedLufs(processor.getMetronomeIntegratedLufs());
    }

    // ---------------------------------------------------------------------
    // BpmEntry: prominent direct-numeric tempo input. Large bold BPM number
    // with a subtle 'BPM' caption below; single/double click enters keyboard
    // editing, compact '-' / '+' buttons nudge by 1 BPM.
    // ---------------------------------------------------------------------
    class BpmEntry final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        static constexpr double minBpm = 20.0;
        static constexpr double maxBpm = 300.0;

        std::function<void(double)> onChange;
        std::function<double()> getValue;

        BpmEntry()
        {
            value.setJustificationType(juce::Justification::centred);
            value.setFont(console::stripFont(15.5f, juce::Font::bold));
            value.setColour(juce::Label::textColourId, console::textBright);
            value.setColour(juce::Label::textWhenEditingColourId, console::textBright);
            value.setColour(juce::Label::backgroundWhenEditingColourId, console::well.brighter(0.06f));
            value.setColour(juce::Label::outlineWhenEditingColourId, console::blue);
            value.setEditable(true, true, false);
            value.onTextChange = [this] { commitText(); };
            addAndMakeVisible(value);
            minus.onClick = [this] { nudge(-1.0); };
            plus.onClick = [this] { nudge(1.0); };
            minus.setTooltip(TRANS("Decrease tempo by 1 BPM"));
            plus.setTooltip(TRANS("Increase tempo by 1 BPM"));
            addAndMakeVisible(minus);
            addAndMakeVisible(plus);
        }

        void refreshDisplay()
        {
            if (value.isBeingEdited() || !getValue)
                return;
            const int shown = juce::roundToInt(getValue());
            if (value.getText().getIntValue() != shown)
                value.setText(juce::String(shown), juce::dontSendNotification);
        }

        void paint(juce::Graphics& g) override
        {
            const bool editing = value.isBeingEdited();
            const bool hovered = isMouseOver(true);
            auto box = value.getBounds().toFloat().reduced(0.5f);
            g.setColour(console::well);
            g.fillRoundedRectangle(box, 4.0f);
            g.setColour(editing ? console::blue : hovered ? console::blue.withAlpha(0.5f) : console::border);
            g.drawRoundedRectangle(box, 4.0f, 1.0f);
            // subtle caption below the value
            g.setColour(console::textFaint);
            g.setFont(console::stripFont(8.5f, juce::Font::bold));
            g.drawText("BPM", captionRect, juce::Justification::centred, false);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            const int nudgeW = juce::jmin(16, area.getWidth() / 4);
            // 'BPM' caption sits in a fixed strip at the bottom; the '-' / value
            // / '+' row above it shares identical top Y, height and bottom Y.
            captionRect = area.removeFromBottom(11);
            area.removeFromBottom(1);
            auto row = area;
            minus.setBounds(row.removeFromLeft(nudgeW).reduced(1, 0));
            plus.setBounds(row.removeFromRight(nudgeW).reduced(1, 0));
            value.setBounds(row);
        }

    private:
        double clampBpm(double v) const { return juce::jlimit(minBpm, maxBpm, v); }

        void commitText()
        {
            const auto text = value.getText().trim();
            if (text.isEmpty())
                return;
            if (!text.containsAnyOf("0123456789")) {
                refreshDisplay(); // unparsable: restore the current value
                return;
            }
            const double bpm = clampBpm((double)text.getFloatValue());
            if (onChange)
                onChange(bpm);
            value.setText(juce::String(juce::roundToInt(bpm)), juce::dontSendNotification);
        }

        void nudge(double delta)
        {
            if (getValue && onChange) {
                const double bpm = clampBpm(juce::roundToInt(getValue()) + delta);
                onChange(bpm);
            }
            refreshDisplay();
        }

        struct NudgeButton final : juce::Button
        {
            explicit NudgeButton(const juce::String& n) : juce::Button(n) {}
            void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
            {
                auto b = getLocalBounds().toFloat().reduced(0.5f);
                g.setColour(console::sectionHeader.brighter(pressed ? -0.1f : hovered ? 0.14f : 0.05f));
                g.fillRoundedRectangle(b, 4.0f);
                g.setColour(hovered ? console::blue : console::border);
                g.drawRoundedRectangle(b, 4.0f, 1.0f);
                g.setColour(hovered || pressed ? console::textBright : console::textDim);
                g.setFont(console::stripFont(11.5f, juce::Font::bold));
                g.drawText(getName(), b.toNearestInt(), juce::Justification::centred, false);
            }
        };

        juce::Label value;
        NudgeButton minus { "-" }, plus { "+" };
        juce::Rectangle<int> captionRect;
    };

    SonobusAudioProcessor& processor;
    PowerIcon power, sendsPower;
    juce::Slider bpm;
    BpmEntry bpmEntry;
    juce::ComboBox timeSigBox;
    StudioButton syncHost { {}, console::blue }, record { {}, console::blue };
    StudioButton sendRow { {}, console::blue };
    StudioButton preFaderButton { {}, console::amberSolo };
    StudioButton streamRow { {}, juce::Colour(0xff2ea67a) };
    StudioButton muteButton { "M", console::redMute };
    StudioButton streamButton { "STR", juce::Colour(0xff2ea67a) };
    StudioButton onButton { "ON", console::blue }, sndButton { "SND", console::amberSolo };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> powerAttach, syncAttach, recordAttach, sendsPowerAttach, sendAttach, streamRowAttach, muteAttach, streamBtnAttach, onAttach, sndAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> bpmAttach, gainAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> timeSigAttach;
};

// ---------------------------------------------------------------------------
// SharedReverbStrip
// ---------------------------------------------------------------------------
class SharedReverbStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 100;

    SharedReverbStrip(SonobusAudioProcessor& p, std::function<void()> openSharedReverbIn)
        : StripBase(juce::Colour(0xff39b5b0), width), processor(p), openSharedReverb(std::move(openSharedReverbIn))
    {
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Status"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerTag = "FX";
        footerName = TRANS("Shared Reverb");

        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
        addButton.onClick = [this] { openReverbPicker(addButton); };
        addAndMakeVisible(addButton);

        reverbSlot.slot = 0;
        reverbSlot.dragEnabled = false;
        reverbSlot.emptyHint = TRANS("+ Select reverb...");
        reverbSlot.updateTooltip();
        reverbSlot.onAdd = [this](int, juce::Component& anchor) { openReverbPicker(anchor); };
        reverbSlot.onOpenEditor = [this](int) { openSharedReverbPluginEditor(); };
        reverbSlot.onToggleBypass = [this](int, bool state) {
            processor.setSharedReverbBypassed(state);
            timerCallback();
        };
        reverbSlot.onContextMenu = [this](int, juce::Point<int> screenPos) {
            showReverbContextMenu(screenPos);
        };
        addAndMakeVisible(reverbSlot);

        status.setFont(console::stripFont(9.5f));
        status.setColour(juce::Label::textColourId, console::textDim);
        status.setJustificationType(juce::Justification::centredLeft);
        status.setMinimumHorizontalScale(0.85f);
        addAndMakeVisible(status);

        hostButton.setButtonText(TRANS("Host Reverb"));
        hostButton.setTooltip(TRANS("Start or stop hosting the shared reverb"));
        hostButton.setClickingTogglesState(false);
        hostButton.onClick = [this] { handleHostButton(); };
        addAndMakeVisible(hostButton);

        // Role-aware Sends section: host controls vs listener status
        sendMuteButton.setButtonText(TRANS("Mute Send"));
        sendMuteButton.setTooltip(TRANS("Mute shared reverb send to the room"));
        sendMuteButton.onClick = [this] {
            processor.setSharedReverbSendMuted(sendMuteButton.getToggleState());
        };
        addChildComponent(sendMuteButton);

        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            processor.setSharedReverbPreFader(preFaderButton.getToggleState());
        };
        addChildComponent(preFaderButton);

        listenerStatus.setFont(console::stripFont(10.0f));
        listenerStatus.setColour(juce::Label::textColourId, console::textDim);
        listenerStatus.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(listenerStatus);

        // Buttons section aligned with PeerStrip / SelfStreamStrip
        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        mute.onClick = [this] {
            processor.setSharedReverbHearEnabled(!mute.getToggleState());
        };
        fx.setButtonText("FX");
        fx.setClickingTogglesState(false);
        fx.setTooltip(TRANS("Open shared reverb setup"));
        fx.onClick = [this] {
            if (openSharedReverb)
                openSharedReverb();
        };
        addAndMakeVisible(mute);
        addAndMakeVisible(fx);

        panBar.setEnabled(false);
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 0.5);
        fader.setTitle(TRANS("Shared reverb wet level"));
        fader.onValueChange = [this] {
            processor.sharedReverbLevel = (float)fader.getValue();
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        lufsPlate.onResetLufs = [this] { processor.resetSharedReverbLoudness(processor.isSharedReverbHosting()); };
        startTimerHz(10);
        timerCallback();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setFont(console::stripFont(9.0f, juce::Font::bold));
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 6, insertHeaderRect.getY(),
                                    insertHeaderRect.getWidth() - 26, bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 16, insertHeaderRect.getY() + 4,
                            13, bands::insertHeader - 8);

        auto well = insertWellRect;
        if (well.getHeight() < 90) {
            well = well.reduced(3, 3);
            reverbSlot.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())));
            well.removeFromTop(2);
            status.setBounds(well.removeFromTop(juce::jmin(16, well.getHeight())));
            well.removeFromTop(2);
            hostButton.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())).reduced(2, 0));
        } else {
            well = well.reduced(3, 5);
            reverbSlot.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())));
            well.removeFromTop(5);
            status.setBounds(well.removeFromTop(juce::jmin(24, well.getHeight())));
            well.removeFromTop(5);
            hostButton.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())).reduced(2, 0));
        }

        sendsHeaderLabel.setBounds(sendsHeaderRect);
        sendMuteButton.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(6).withHeight(20));
        preFaderButton.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(30).withHeight(20));
        listenerStatus.setBounds(sendsWellRect.reduced(4, 4));

        auto buttonsArea = buttonsRect.reduced(4, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerName = TRANS("Shared Reverb");
        addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
        reverbSlot.emptyHint = TRANS("+ Select reverb...");
        reverbSlot.updateTooltip();
        hostButton.setTooltip(TRANS("Start or stop hosting the shared reverb"));
        sendMuteButton.setButtonText(TRANS("Mute Send"));
        sendMuteButton.setTooltip(TRANS("Mute shared reverb send to the room"));
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        fx.setTooltip(TRANS("Open shared reverb setup"));
        fader.setTitle(TRANS("Shared reverb wet level"));
        timerCallback();
        repaint();
    }

private:
    class ReverbEditorWindow final : public juce::DocumentWindow
    {
    public:
        explicit ReverbEditorWindow(const juce::String& title)
            : juce::DocumentWindow(title, roomstyle::inkBg, closeButton)
        {
            setUsingNativeTitleBar(true);
            setAlwaysOnTop(true);
        }

        ~ReverbEditorWindow() override
        {
            clearContentComponent();
        }

        void closeButtonPressed() override { setVisible(false); }
    };

    void openSharedReverbPluginEditor()
    {
        processor.showSharedReverbPluginEditor([](auto& plugin) {
            auto* content = plugin.hasEditor() ? plugin.createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(plugin);
            auto editor = std::make_unique<ReverbEditorWindow>(plugin.getName());
            editor->setResizable(content->isResizable(), false);
            editor->setContentOwned(content, true);
            editor->centreWithSize(editor->getWidth(), editor->getHeight());
            return editor;
        });
    }

    void openReverbPicker(juce::Component& anchor)
    {
        const auto currentId = processor.getSharedReverbPluginIdentifier();
        const auto actionText = processor.hasSharedReverbPlugin() ? TRANS("Replace") : TRANS("Load");
        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        roomplugins::InlinePickerPopover::show(
            anchor,
            TRANS("Shared Reverb Plugin"),
            true,
            currentId,
            [safe](const juce::PluginDescription& desc,
                   std::shared_ptr<juce::AudioPluginFormatManager> formats,
                   roomplugins::InlinePickerPopover::DoneCallback done) {
                if (!safe) {
                    if (done)
                        done({});
                    return;
                }
                const double sampleRate = safe->processor.getSampleRate();
                const int blockSize = safe->processor.getCurrSamplesPerBlock();
                if (sampleRate <= 0.0 || blockSize <= 0) {
                    if (done)
                        done(TRANS("Audio device stopped."));
                    return;
                }
                if (!formats) {
                    formats = std::make_shared<juce::AudioPluginFormatManager>();
                    formats->addDefaultFormats();
                }
                formats->createPluginInstanceAsync(
                    desc, sampleRate, blockSize,
                    [safe, formats, desc, done = std::move(done)](
                        std::unique_ptr<juce::AudioPluginInstance> plugin,
                        const juce::String& error) mutable {
                        juce::ignoreUnused(formats);
                        if (!safe)
                            return;
                        if (!plugin) {
                            if (done)
                                done(error.isNotEmpty() ? error : TRANS("Could not load plugin."));
                            return;
                        }
                        const auto oldId = safe->processor.getSharedReverbPluginIdentifier();
                        const auto newId = desc.createIdentifierString();
                        if (!safe->processor.setSharedReverbPlugin(std::move(plugin))) {
                            if (done)
                                done(TRANS("The reverb plugin must support stereo input and output."));
                            return;
                        }
                        if (oldId != newId) {
                            safe->processor.setSharedReverbWetOnlyConfirmed(false);
                            safe->processor.setSharedReverbBypassed(false);
                        }
                        safe->timerCallback();
                        if (done)
                            done({});
                    });
            },
            actionText);
    }

    void handleHostButton()
    {
        if (!processor.hasSharedReverbPlugin()) {
            openReverbPicker(reverbSlot);
            return;
        }
        if (processor.isSharedReverbHosting()) {
            processor.requestSharedReverb(false);
            return;
        }
        if (processor.isSharedReverbWetOnlyConfirmed()) {
            processor.requestSharedReverb(true);
            return;
        }
        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        roomplugins::WetOnlyConfirmPopover::show(
            hostButton,
            processor.getSharedReverbPluginName(),
            [safe] {
                if (safe)
                    safe->openSharedReverbPluginEditor();
            },
            [safe] {
                if (!safe)
                    return;
                safe->processor.setSharedReverbWetOnlyConfirmed(true);
                safe->processor.requestSharedReverb(true);
            });
    }

    void showReverbContextMenu(juce::Point<int> screenPos)
    {
        if (!processor.hasSharedReverbPlugin())
            return;

        const bool wasBypassed = processor.isSharedReverbBypassed();
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Open Plugin UI"));
        menu.addItem(2, TRANS("Bypass"), true, wasBypassed);
        menu.addSeparator();
        menu.addItem(3, TRANS("Replace Plugin..."));
        menu.addItem(4, TRANS("Remove Plugin"));
        menu.addSeparator();
        menu.addItem(5, TRANS("Shared Reverb Setup..."));

        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, wasBypassed](int result) {
                if (!safe || result == 0)
                    return;
                switch (result) {
                    case 1:
                        safe->openSharedReverbPluginEditor();
                        break;
                    case 2:
                        safe->processor.setSharedReverbBypassed(!wasBypassed);
                        safe->timerCallback();
                        break;
                    case 3:
                        safe->openReverbPicker(safe->reverbSlot);
                        break;
                    case 4:
                        safe->processor.clearSharedReverbPlugin();
                        safe->timerCallback();
                        break;
                    case 5:
                        if (safe->openSharedReverb)
                            safe->openSharedReverb();
                        break;
                    default:
                        break;
                }
            });
    }

    void timerCallback() override
    {
        const bool hosting = processor.isSharedReverbHosting();
        const bool available = processor.isSharedReverbAvailable();
        const auto hostName = processor.getSharedReverbHost();
        const bool bypassed = processor.isSharedReverbBypassed();

        const auto* plugin = processor.getSharedReverbPlugin();
        const bool hasPlugin = plugin != nullptr;
        const juce::String pluginName = hasPlugin ? plugin->getName() : juce::String();
        bool editorOpen = false;
        if (plugin != nullptr) {
            if (auto* ed = plugin->getActiveEditor())
                if (auto* top = ed->getTopLevelComponent())
                    editorOpen = top->isVisible();
        }

        if (reverbSlot.occupied != hasPlugin
            || reverbSlot.bypassed != bypassed
            || reverbSlot.pluginName != pluginName
            || reverbSlot.editorOpen != editorOpen) {
            reverbSlot.occupied = hasPlugin;
            reverbSlot.bypassed = bypassed;
            reverbSlot.pluginName = pluginName;
            reverbSlot.editorOpen = editorOpen;
            reverbSlot.updateTooltip();
            reverbSlot.repaint();
        }

        juce::String statusText;
        if (hosting) {
            statusText = bypassed
                ? TRANS("Hosting") + juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed")
                : TRANS("Hosting");
        } else if (hostName.isNotEmpty()) {
            statusText = TRANS("Host:") + " " + hostName;
        } else if (available) {
            statusText = TRANS("Ready");
        } else {
            statusText = TRANS("Unavailable");
        }
        status.setText(statusText, juce::dontSendNotification);

        hostButton.setButtonText(hosting ? TRANS("Hosting") : TRANS("Host Reverb"));
        hostButton.setToggleState(hosting, juce::dontSendNotification);
        hostButton.setEnabled(available && (hosting || hostName.isEmpty()));

        // Role-aware sends band
        sendsHeaderLabel.setText(hosting ? TRANS("Host Send") : TRANS("Status"),
                                 juce::dontSendNotification);
        sendMuteButton.setVisible(hosting);
        preFaderButton.setVisible(hosting);
        listenerStatus.setVisible(!hosting);
        if (hosting) {
            sendMuteButton.setToggleState(processor.isSharedReverbSendMuted(), juce::dontSendNotification);
            preFaderButton.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
        } else {
            listenerStatus.setText(hostName.isNotEmpty()
                                       ? TRANS("Receiving")
                                       : (available ? TRANS("Room Idle") : TRANS("Offline")),
                                   juce::dontSendNotification);
        }

        mute.setToggleState(!processor.isSharedReverbHearEnabled(), juce::dontSendNotification);
        if (!fader.isMouseButtonDown(true)) {
            const float level = processor.sharedReverbLevel.get();
            if (std::abs((float)fader.getValue() - level) > 0.001f)
                fader.setValue(level, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(level), 1));
        }
        panPlate.setText("ST");
        lufsPlate.setIntegratedLufs(processor.getSharedReverbIntegratedLufs(hosting));

        const int meterKey = hosting ? 1 : 0;
        if (meterKey != lastMeterHosting) {
            lastMeterHosting = meterKey;
            auto& wanted = hosting ? processor.getSharedReverbHostMeterSource()
                                   : processor.getSharedReverbSendMeterSource();
            const int revChans = hosting ? 2 : 1;
            meter.setMeterSource(&wanted, revChans);
            setChannelMode(revChans);
        }
    }

    SonobusAudioProcessor& processor;
    std::function<void()> openSharedReverb;
    int lastMeterHosting = -1;
    juce::TextButton addButton;
    InsertSlotRow reverbSlot;
    juce::Label status;
    StudioButton hostButton { {}, console::blue };
    StudioButton sendMuteButton { {}, console::amberSolo };
    StudioButton preFaderButton { {}, console::amberSolo };
    juce::Label listenerStatus;
    StudioButton mute { "M", console::redMute };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// MasterStrip
// ---------------------------------------------------------------------------
class MasterStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 100;

    explicit MasterStrip(SonobusAudioProcessor& p,
                         std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xffc9535b), width),
          processor(p),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(p.getMasterInsert(), TRANS("Master"))
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Bus"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        footerTag = "M";
        footerName = TRANS("Master");

        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState();
            if (auto insert = processor.getMasterInsert().lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    if (insert->getPlugin(i))
                        insert->setBypassed(i, makeBypassed);
            insertRack.refresh();
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<MasterStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, processor.getMasterInsert(), footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        addAndMakeVisible(insertRack);

        busLabel.setText(TRANS("Stereo Bus"), juce::dontSendNotification);
        busLabel.setFont(console::stripFont(10.0f, juce::Font::bold));
        busLabel.setColour(juce::Label::textColourId, accent);
        busLabel.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(busLabel);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Main Receive Mute"));
        muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMainRecvMute, mute);
        addAndMakeVisible(mute);

        fx.setButtonText("FX");
        fx.setClickingTogglesState(false);
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        addAndMakeVisible(fx);

        panBar.setEnabled(false);
        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Output Level"));
        fader.onValueChange = [this] {
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        wetAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramWet, fader);
        panPlate.setText("ST");
        meter.setMeterSource(&processor.getOutputMeterSource(), 2);
        lufsPlate.onResetLufs = [this] { processor.resetOutputLoudness(); };
        setChannelMode(2);
        startTimerHz(20);
        timerCallback();
    }

    ~MasterStrip() override
    {
        stopTimer();
        insertWindow.reset();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setFont(console::stripFont(9.0f, juce::Font::bold));
        bypassAll.setBounds(insertHeaderRect.getX() + 2, insertHeaderRect.getY() + 4, 13, bands::insertHeader - 8);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 18, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 49, bands::insertHeader);
        presetButton.setBounds(insertHeaderRect.getRight() - 30, insertHeaderRect.getY() + 4, 13, bands::insertHeader - 8);
        addButton.setBounds(insertHeaderRect.getRight() - 15, insertHeaderRect.getY() + 4, 13, bands::insertHeader - 8);
        insertRack.setBounds(insertWellRect.reduced(4, 2));
        busLabel.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(8).withHeight(20));
        sendsHeaderLabel.setBounds(sendsHeaderRect);
        auto buttonsArea = buttonsRect.reduced(4, 4);
        mute.setBounds(buttonsArea.removeFromTop(19).reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Bus"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        footerName = TRANS("Master");
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        busLabel.setText(TRANS("Stereo Bus"), juce::dontSendNotification);
        mute.setTooltip(TRANS("Main Receive Mute"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Output Level"));
        insertRack.setChannelName(TRANS("Master"));
        insertRack.refreshLocalizedText();
        if (insertWindow) {
            insertWindow->setName(TRANS("Master") + " - " + TRANS("Inserts"));
            if (auto* view = dynamic_cast<roompeerreceive::View*>(insertWindow->getContentComponent()))
                view->refreshLocalizedText();
        }
        repaint();
    }

private:
    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(processor.getMasterInsert(), TRANS("Master"));
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(TRANS("Master") + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(processor.getMasterInsert(), TRANS("Master"),
                                                                   roompeerreceive::View::masterScopeKey()), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

    void timerCallback() override
    {
        lufsPlate.setIntegratedLufs(processor.getOutputIntegratedLufs());
        if (isShowing())
            insertRack.refresh();
    }

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll;
    PresetIcon presetButton;
    juce::TextButton addButton;
    InsertRack insertRack;
    juce::Label busLabel;
    StudioButton mute { "M", console::redMute };
    StudioButton fx { "FX", console::blue };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> wetAttach;
};

// ---------------------------------------------------------------------------
// View: peer bay (scrollable) + divider + pinned right bus bay
// ---------------------------------------------------------------------------
class View final : public juce::Component,
                   public juce::DragAndDropContainer,
                   private juce::Timer
{
public:
    static constexpr int busWidth = 12 + MetronomeStrip::width + 5 + SharedReverbStrip::width + 5 + MasterStrip::width;
    static constexpr int embeddedMinWidth = busWidth + 4 + 5 + SelfStreamStrip::width + 5;

    explicit View(SonobusAudioProcessor& p, std::function<void()> openSharedReverbFn = {},
                  std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {},
                  std::function<juce::StringArray()> getInputChannelNamesFnIn = {})
        : processor(p), openInsertsFn(std::move(openInsertsFnIn)),
          getInputChannelNamesFn(std::move(getInputChannelNamesFnIn))
    {
        setLookAndFeel(&lookAndFeel);
        empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
        empty.setFont(console::stripFont(13.0f));
        empty.setColour(juce::Label::textColourId, console::textFaint);
        empty.setJustificationType(juce::Justification::centred);
        // the empty-state label belongs to the View (not the scrollable desk)
        // so it stays centred over the peer bay at any desk size
        addAndMakeVisible(empty);
        empty.setVisible(false);
        viewport.setViewedComponent(&desk, false);
        viewport.setScrollBarsShown(false, true, false, false);
        viewport.setScrollBarThickness(10);
        addAndMakeVisible(viewport);
        selfStrip = std::make_unique<SelfStreamStrip>(processor, openInsertsFn);
        desk.addAndMakeVisible(*selfStrip);
        inputsStrip = std::make_unique<LocalInputsStrip>(processor, getInputChannelNamesFn);
        desk.addChildComponent(*inputsStrip);
        inputsStrip->setVisible(false);
        metStrip = std::make_unique<MetronomeStrip>(processor);
        reverbStrip = std::make_unique<SharedReverbStrip>(processor, std::move(openSharedReverbFn));
        masterStrip = std::make_unique<MasterStrip>(processor, openInsertsFn);
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            busBay.addAndMakeVisible(*strip);
        addAndMakeVisible(busBay);
        refresh();
        // No fixed size is forced here: when embedded in a parent Component the
        // parent assigns the bounds and resized() lays everything out inside them.
        if (getWidth() == 0 || getHeight() == 0)
            setSize(820, 610);
        startTimerHz(20);
    }

    ~View() override
    {
        stopTimer();
        // peer strip insert windows close with their owning strips
        strips.clear();
        setLookAndFeel(nullptr);
    }

    // Re-applies every localizable static string after a language change.
    void refreshLocalizedText()
    {
        empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
        if (inputsStrip)
            inputsStrip->refreshLocalizedText();
        selfStrip->refreshLocalizedText();
        for (const auto& strip : strips)
            strip->refreshLocalizedText();
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            strip->refreshLocalizedText();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::bg);
        // 4px dark vertical divider between the peer bay and the bus bay
        g.setColour(console::border);
        g.fillRect(dividerX, 0, 4, getHeight());
        g.setColour(juce::Colour(0x0dffffff));
        g.fillRect(dividerX + 3, 0, 1, getHeight());
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto busArea = area.removeFromRight(busWidth);
        dividerX = area.getRight() - 4;
        area.removeFromRight(4);
        viewport.setBounds(area);
        busBay.setBounds(busArea);
        // empty-state label centred over the peer bay
        empty.setBounds(area);
        layoutDesk();
        layoutBusBay();
    }

private:
    void timerCallback() override
    {
        if (isShowing())
            refresh();
    }

    void refresh()
    {
        const int inputCount = processor.getMixerInputChannelCount();
        if (inputCount != lastInputCount) {
            lastInputCount = inputCount;
            const bool showInputs = inputCount > 1;
            inputsStrip->syncChannelCount(inputCount);
            inputsStrip->setVisible(showInputs);
            layoutDesk();
            layoutBusBay();
        }
        const auto peers = processor.getMixerPeers();
        if (peers.size() == strips.size() &&
            std::equal(peers.begin(), peers.end(), strips.begin(), [](const auto& peer, const auto& strip) {
                return strip->matches(peer);
            })) {
            for (size_t i = 0; i < peers.size(); ++i)
                strips[i]->refresh(peers[i], (int)i);
            return;
        }
        std::vector<std::unique_ptr<PeerStrip>> ordered;
        for (size_t i = 0; i < peers.size(); ++i) {
            const auto& peer = peers[i];
            auto existing = std::find_if(strips.begin(), strips.end(), [&](const auto& strip) {
                return strip && strip->matches(peer);
            });
            if (existing != strips.end())
                ordered.push_back(std::move(*existing));
            else {
                ordered.push_back(std::make_unique<PeerStrip>(processor, peer, openInsertsFn));
                desk.addAndMakeVisible(*ordered.back());
            }
            ordered.back()->refresh(peer, (int)i);
        }
        strips = std::move(ordered);
        layoutDesk();
    }

    // Exact shared geometry for peer strips and bus strips: same top Y and
    // same height on both sides of the divider, so every horizontal band
    // (inserts/sends headers, colour bar, pan, buttons, fader, footer) aligns
    // to the exact pixel across the entire console. The horizontal scrollbar
    // inset is applied identically on both bays.
    int stripHeightForWidth(int deskContentWidth) const
    {
        const bool needsHBar = viewport.isHorizontalScrollBarShown()
            && deskContentWidth > viewport.getWidth();
        const int sbHeight = needsHBar ? viewport.getScrollBarThickness() : 0;
        // When embedded at compact heights the strips shrink (the fader band
        // absorbs the slack because it is the only flexible band); only at
        // window-scale heights do we enforce the comfortable minimum.
        const int available = viewport.getHeight() - sbHeight;
        if (available < bands::stripMinHeight)
            return juce::jmax(180, available);
        return available;
    }

    void layoutDesk()
    {
        constexpr int gap = 5;
        constexpr int bayGap = 8;
        // the 'You (Stream)' strip is always pinned at the far left of the
        // console, ahead of every peer strip, even with zero remote peers
        const int inputsWidth = inputsStrip->isVisible() ? inputsStrip->getPreferredWidth() + bayGap : 0;
        const int contentWidth = gap + inputsWidth + SelfStreamStrip::width + gap
                               + (int)strips.size() * (PeerStrip::width + gap);
        const int stripHeight = stripHeightForWidth(contentWidth);
        int x = gap;
        if (inputsStrip->isVisible()) {
            inputsStrip->setBounds(x, 0, inputsStrip->getPreferredWidth(), stripHeight);
            x += inputsStrip->getPreferredWidth() + bayGap;
        }
        selfStrip->setBounds(x, 0, SelfStreamStrip::width, stripHeight);
        x += SelfStreamStrip::width + gap;
        for (const auto& strip : strips) {
            strip->setBounds(x, 0, PeerStrip::width, stripHeight);
            x += PeerStrip::width + gap;
        }
        empty.setVisible(false); // self strip keeps the console meaningful even when empty
        desk.setSize(juce::jmax(x, viewport.getWidth()), stripHeight);
    }

    void layoutBusBay()
    {
        // busBay-local coordinates: strips start at x = padding, y = 0 so the
        // top of each bus strip aligns exactly with the peer strips (desk
        // children also start at y = 0 and both containers share the same
        // View-space top edge).
        constexpr int padding = 6;
        constexpr int gap = 5;
        constexpr int bayGap = 8;
        const int inputsWidth = inputsStrip->isVisible() ? inputsStrip->getPreferredWidth() + bayGap : 0;
        const int deskContentWidth = gap + inputsWidth + SelfStreamStrip::width + gap
                                   + (int)strips.size() * (PeerStrip::width + gap);
        const int stripHeight = stripHeightForWidth(deskContentWidth);
        int x = padding;
        metStrip->setBounds(x, 0, MetronomeStrip::width, stripHeight);
        x += MetronomeStrip::width + gap;
        reverbStrip->setBounds(x, 0, SharedReverbStrip::width, stripHeight);
        x += SharedReverbStrip::width + gap;
        masterStrip->setBounds(x, 0, MasterStrip::width, stripHeight);
    }

    roomstyle::RoomLookAndFeel lookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Component desk, busBay;
    juce::Viewport viewport;
    juce::Label empty;
    std::unique_ptr<SelfStreamStrip> selfStrip;
    std::unique_ptr<LocalInputsStrip> inputsStrip;
    std::unique_ptr<MetronomeStrip> metStrip;
    std::unique_ptr<SharedReverbStrip> reverbStrip;
    std::unique_ptr<MasterStrip> masterStrip;
    std::vector<std::unique_ptr<PeerStrip>> strips;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::function<juce::StringArray()> getInputChannelNamesFn;
    int dividerX = 0;
    int lastInputCount = -1;
};
} // namespace roommixer
