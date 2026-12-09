#pragma once

#include "RoomPeerReceiveView.h"
#include "SonobusPluginProcessor.h"

namespace roommixer
{
class Strip final : public juce::Component
{
public:
    using Peer = SonobusAudioProcessor::MixerPeer;
    using Control = SonobusAudioProcessor::MixerControl;
    static constexpr int width = 368;
    static constexpr int height = 618;

    Strip(SonobusAudioProcessor& p, const Peer& peer)
        : processor(p), target(peer.insert), inserts(target)
    {
        name.setFont(roomstyle::roomFont(17.0f, juce::Font::bold));
        mute.setButtonText(TRANS("Mute"));
        solo.setButtonText(TRANS("Solo"));
        pan.setRange(-1, 1, 0.01);
        pan.setDoubleClickReturnValue(true, 0.0);
        pan.setTitle(TRANS("Pan"));
        pan.setTooltip(TRANS("Pan"));
        rightPan.setRange(-1, 1, 0.01);
        rightPan.setDoubleClickReturnValue(true, 1.0);
        rightPan.setTitle(TRANS("Right pan"));
        rightPan.setTooltip(TRANS("Right pan"));
        gain.setRange(0.0, 2.0);
        gain.setSkewFactor(0.4);
        gain.setDoubleClickReturnValue(true, 1.0);
        gain.setTitle(TRANS("Level"));
        gain.setTextBoxStyle(juce::Slider::TextBoxRight, false, 70, 24);
        gain.textFromValueFunction = [](double value) {
            return juce::Decibels::toString(juce::Decibels::gainToDecibels(value), 1);
        };
        gain.valueFromTextFunction = [](const juce::String& text) {
            return juce::Decibels::decibelsToGain(text.getDoubleValue());
        };
        pan.onValueChange = [this] { change(Control::pan, pan.getValue()); };
        rightPan.onValueChange = [this] { change(Control::rightPan, rightPan.getValue()); };
        gain.onValueChange = [this] { change(Control::gain, gain.getValue()); };
        mute.onClick = [this] { change(Control::mute, mute.getToggleState()); };
        solo.onClick = [this] { change(Control::solo, solo.getToggleState()); };
        for (auto* control : std::initializer_list<juce::Component*>{
                &name, &inserts, &panLabel, &pan, &rightPan, &gain, &mute, &solo})
            addAndMakeVisible(control);
        panLabel.setText(TRANS("Pan"), juce::dontSendNotification);
        refresh(peer);
    }

    bool matches(const Peer& peer) const
    {
        return !target.owner_before(peer.insert) && !peer.insert.owner_before(target);
    }

    void refresh(const Peer& peer)
    {
        name.setText(peer.name, juce::dontSendNotification);
        pan.setEnabled(peer.panChannels > 0);
        pan.setDoubleClickReturnValue(true, peer.panChannels == 2 ? -1.0 : 0.0);
        rightPan.setVisible(peer.panChannels == 2);
        if (!pan.isMouseButtonDown(true))
            pan.setValue(peer.pan, juce::dontSendNotification);
        if (!rightPan.isMouseButtonDown(true))
            rightPan.setValue(peer.rightPan, juce::dontSendNotification);
        if (!gain.isMouseButtonDown(true) && !dynamic_cast<juce::TextEditor*>(getCurrentlyFocusedComponent()))
            gain.setValue(peer.gain, juce::dontSendNotification);
        mute.setToggleState(peer.muted, juce::dontSendNotification);
        solo.setToggleState(peer.soloed, juce::dontSendNotification);
        peak = juce::jmax(peer.peak, peak * 0.78f);
        repaint(meter);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(roomstyle::surface);
        g.setColour(roomstyle::edge);
        g.drawRect(getLocalBounds());
        g.setColour(roomstyle::fieldBg);
        g.fillRect(meter);
        const float db = juce::Decibels::gainToDecibels(peak, -60.0f);
        const int length = juce::roundToInt(meter.getHeight() * juce::jlimit(0.0f, 1.0f, (db + 60) / 60));
        g.setColour(db >= 0.0f ? roomstyle::redDestruct : roomstyle::violetAccent);
        g.fillRect(meter.withTop(meter.getBottom() - length));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        name.setBounds(area.removeFromTop(27));
        inserts.setBounds(area.removeFromTop(398).expanded(12, 0));
        auto pans = area.removeFromTop(34);
        panLabel.setBounds(pans.removeFromLeft(44));
        pan.setBounds(pans.removeFromLeft(130));
        rightPan.setBounds(pans.removeFromLeft(130));
        auto buttons = area.removeFromBottom(28);
        mute.setBounds(buttons.removeFromLeft(90));
        solo.setBounds(buttons.removeFromLeft(85));
        auto levels = area.removeFromLeft(180);
        gain.setBounds(levels.removeFromLeft(125).reduced(10, 4));
        meter = levels.removeFromLeft(14).reduced(0, 6);
    }

private:
    void change(Control control, double value) { processor.setMixerPeerControl(target, control, value); }

    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    roompeerreceive::View inserts;
    juce::Label name, panLabel;
    juce::Slider pan { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::Slider rightPan { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
    juce::Slider gain { juce::Slider::LinearVertical, juce::Slider::TextBoxRight };
    juce::ToggleButton mute, solo;
    juce::Rectangle<int> meter;
    float peak = 0.0f;
};

class View final : public juce::Component, private juce::Timer
{
public:
    View(SonobusAudioProcessor& p, juce::Component& effects)
        : processor(p), reverb(effects), outAttachment(p.getValueTreeState(), SonobusAudioProcessor::paramWet, output)
    {
        setLookAndFeel(&lookAndFeel);
        master.setText(TRANS("Master / FX"), juce::dontSendNotification);
        master.setFont(roomstyle::roomFont(17.0f, juce::Font::bold));
        outputLabel.setText(TRANS("Main output level"), juce::dontSendNotification);
        empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
        output.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 84, 25);
        output.setTitle(TRANS("Main output level"));
        output.textFromValueFunction = [](double value) {
            return juce::Decibels::toString(juce::Decibels::gainToDecibels(value), 1);
        };
        output.valueFromTextFunction = [](const juce::String& text) {
            return juce::Decibels::decibelsToGain(text.getDoubleValue());
        };
        output.setDoubleClickReturnValue(true, 1.0);
        viewport.setViewedComponent(&desk, false);
        addAndMakeVisible(viewport);
        masterViewport.setViewedComponent(&masterPanel, false);
        addAndMakeVisible(masterViewport);
        for (auto* control : std::initializer_list<juce::Component*>{ &reverb, &master, &outputLabel, &output })
            masterPanel.addAndMakeVisible(control);
        desk.addAndMakeVisible(empty);
        refresh();
        setSize(690, Strip::height + 26);
        startTimerHz(20);
    }

    ~View() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        masterViewport.setBounds(area.removeFromRight(296));
        masterPanel.setSize(280, 510);
        auto masterArea = masterPanel.getLocalBounds().reduced(10, 8);
        master.setBounds(masterArea.removeFromTop(28));
        masterArea.removeFromTop(8);
        reverb.setBounds(masterArea.removeFromTop(reverb.getHeight()));
        masterArea.removeFromTop(8);
        outputLabel.setBounds(masterArea.removeFromTop(24));
        output.setBounds(masterArea.removeFromTop(238).removeFromLeft(125));
        viewport.setBounds(area);
        layoutDesk();
    }

private:
    void timerCallback() override
    {
        if (isShowing())
            refresh();
    }

    void refresh()
    {
        const auto peers = processor.getMixerPeers();
        if (peers.size() == strips.size() &&
            std::equal(peers.begin(), peers.end(), strips.begin(), [](const auto& peer, const auto& strip) {
                return strip->matches(peer);
            })) {
            for (size_t i = 0; i < peers.size(); ++i)
                strips[i]->refresh(peers[i]);
            return;
        }
        std::vector<std::unique_ptr<Strip>> ordered;
        for (const auto& peer : peers) {
            auto existing = std::find_if(strips.begin(), strips.end(), [&](const auto& strip) {
                return strip && strip->matches(peer);
            });
            if (existing != strips.end())
                ordered.push_back(std::move(*existing));
            else {
                ordered.push_back(std::make_unique<Strip>(processor, peer));
                desk.addAndMakeVisible(*ordered.back());
            }
            ordered.back()->refresh(peer);
        }
        strips = std::move(ordered);
        layoutDesk();
    }

    void layoutDesk()
    {
        constexpr int gap = 8;
        int x = gap;
        for (const auto& strip : strips) {
            strip->setBounds(x, gap, Strip::width, Strip::height);
            x += Strip::width + gap;
        }
        empty.setVisible(strips.empty());
        if (strips.empty()) {
            empty.setBounds(x + 8, gap, Strip::width - 16, 30);
            x += Strip::width + gap;
        }
        desk.setSize(x, Strip::height + gap * 2);
    }

    roomstyle::RoomLookAndFeel lookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Component& reverb;
    juce::Component desk, masterPanel;
    juce::Viewport viewport, masterViewport;
    juce::Label master, outputLabel, empty;
    juce::Slider output { juce::Slider::LinearVertical, juce::Slider::TextBoxBelow };
    juce::AudioProcessorValueTreeState::SliderAttachment outAttachment;
    std::vector<std::unique_ptr<Strip>> strips;
};
}
