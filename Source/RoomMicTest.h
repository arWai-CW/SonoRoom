#pragma once

class RoomMicTest : public juce::Component
{
public:
    explicit RoomMicTest(SonobusAudioProcessor& p) : processor(p)
    {
        meter.setMeterSource(&processor.getInputMeterSource());
        monitor.onClick = [this] { processor.setMicTestLoopback(monitor.getToggleState()); };
        for (auto* child : std::initializer_list<juce::Component*> { &level, &meter, &monitor, &hint })
            addAndMakeVisible(child);
        setSize(500, 144);
    }

    ~RoomMicTest() override { processor.setMicTestLoopback(false); }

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
    SonobusAudioProcessor& processor;
    juce::Label level { {}, TRANS("Microphone input level") };
    foleys::LevelMeter meter { foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal };
    juce::ToggleButton monitor { TRANS("Hear my microphone") };
    juce::Label hint { {}, TRANS("Use headphones to avoid feedback.") };
};
