#pragma once

#include "RoomStyle.h"

class RoomMicTest : public juce::Component
{
public:
    explicit RoomMicTest(SonobusAudioProcessor& p) : processor(p)
    {
        setLookAndFeel(&roomLookAndFeel);
        level.setFont(roomstyle::roomFont(13.5f, juce::Font::bold));
        level.setColour(juce::Label::textColourId, roomstyle::textSecondary);
        monitor.setColour(juce::ToggleButton::textColourId, roomstyle::textPrimary);
        hint.setFont(roomstyle::roomFont(12.5f));
        hint.setColour(juce::Label::textColourId, roomstyle::textMuted);
        meter.setMeterSource(&processor.getInputMeterSource());
        monitor.onClick = [this] { processor.setMicTestLoopback(monitor.getToggleState()); };
        for (auto* child : std::initializer_list<juce::Component*> { &level, &meter, &monitor, &hint })
            addAndMakeVisible(child);
        setSize(500, 144);
    }

    ~RoomMicTest() override
    {
        processor.setMicTestLoopback(false);
        setLookAndFeel(nullptr);
    }

    // Re-applies static localized strings after a live language change.
    void refreshLocalizedText()
    {
        level.setText(TRANS("Microphone input level"), juce::dontSendNotification);
        monitor.setButtonText(TRANS("Hear my microphone"));
        hint.setText(TRANS("Use headphones to avoid feedback."), juce::dontSendNotification);
    }

    void visibilityChanged() override
    {
        if (!isShowing()) {
            monitor.setToggleState(false, juce::dontSendNotification);
            processor.setMicTestLoopback(false);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16);
        level.setBounds(area.removeFromTop(24));
        meter.setBounds(area.removeFromTop(20));
        monitor.setBounds(area.removeFromTop(32));
        hint.setBounds(area);
    }

private:
    roomstyle::RoomLookAndFeel roomLookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Label level { {}, TRANS("Microphone input level") };
    foleys::LevelMeter meter { foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal };
    juce::ToggleButton monitor { TRANS("Hear my microphone") };
    juce::Label hint { {}, TRANS("Use headphones to avoid feedback.") };
};
