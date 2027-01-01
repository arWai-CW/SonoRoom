// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomMicTestLatency.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

#include <functional>

class RoomMicTest : public juce::Component, private juce::ChangeListener
{
public:
    explicit RoomMicTest(SonobusAudioProcessor& p, juce::AudioDeviceManager* deviceManagerIn = nullptr,
                         std::function<void()> onOpenAudioSettingsIn = {})
        : processor(p), deviceManager(deviceManagerIn), onOpenAudioSettings(std::move(onOpenAudioSettingsIn))
    {
        setLookAndFeel(&roomLookAndFeel);
        setWantsKeyboardFocus(false);

        inputDeviceLabel.setFont(roomstyle::roomFont(12.5f, juce::Font::bold));
        inputDeviceLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);
        outputDeviceLabel.setFont(roomstyle::roomFont(12.5f, juce::Font::bold));
        outputDeviceLabel.setColour(juce::Label::textColourId, roomstyle::textSecondary);

        for (auto* box : {&inputDeviceBox, &outputDeviceBox}) {
            box->setWantsKeyboardFocus(true);
            box->setMouseClickGrabsKeyboardFocus(false);
        }
        inputDeviceBox.onChange = [this] { applyDeviceSelection(true); };
        outputDeviceBox.onChange = [this] { applyDeviceSelection(false); };

        testSoundButton.setWantsKeyboardFocus(true);
        testSoundButton.setMouseClickGrabsKeyboardFocus(false);
        testSoundButton.onClick = [this] {
            if (deviceManager != nullptr && canPlayTestSound())
                deviceManager->playTestSound();
        };

        testSoundHint.setFont(roomstyle::roomFont(12.0f));
        testSoundHint.setColour(juce::Label::textColourId, roomstyle::textMuted);

        level.setFont(roomstyle::roomFont(13.0f, juce::Font::bold));
        level.setColour(juce::Label::textColourId, roomstyle::textSecondary);
        monitor.setColour(juce::ToggleButton::textColourId, roomstyle::textPrimary);
        monitor.setWantsKeyboardFocus(true);
        monitor.setMouseClickGrabsKeyboardFocus(false);
        hint.setFont(roomstyle::roomFont(12.0f));
        hint.setColour(juce::Label::textColourId, roomstyle::textMuted);
        meter.setMeterSource(&processor.getInputMeterSource());
        monitor.onClick = [this] { processor.setMicTestLoopback(monitor.getToggleState()); };

        audioSettingsButton.setWantsKeyboardFocus(true);
        audioSettingsButton.setMouseClickGrabsKeyboardFocus(false);
        audioSettingsButton.onClick = [this] {
            if (!onOpenAudioSettings)
                return;
            auto cb = onOpenAudioSettings;
            juce::MessageManager::callAsync([cb = std::move(cb)] { cb(); });
        };

        for (auto* child : std::initializer_list<juce::Component*>{
                 &inputDeviceLabel, &inputDeviceBox, &outputDeviceLabel, &outputDeviceBox, &testSoundButton,
                 &testSoundHint, &level, &meter, &monitor, &hint, &audioSettingsButton})
            addAndMakeVisible(child);

        const bool standalone = isStandaloneDeviceMode();
        inputDeviceLabel.setVisible(standalone);
        inputDeviceBox.setVisible(standalone);
        outputDeviceLabel.setVisible(standalone);
        outputDeviceBox.setVisible(standalone);
        testSoundButton.setVisible(standalone);
        testSoundHint.setVisible(standalone);
        audioSettingsButton.setVisible(static_cast<bool>(onOpenAudioSettings));

        if (deviceManager != nullptr) {
            if (auto* deviceType = deviceManager->getCurrentDeviceTypeObject())
                deviceType->scanForDevices();
            deviceManager->addChangeListener(this);
        }

        refreshLocalizedText();
        refreshDeviceState();
        setSize(420, getPreferredHeight());
    }

    ~RoomMicTest() override
    {
        if (deviceManager != nullptr)
            deviceManager->removeChangeListener(this);
        processor.setMicTestLoopback(false);
        setLookAndFeel(nullptr);
    }

    bool isStandaloneDeviceMode() const noexcept { return deviceManager != nullptr; }

    bool canPlayTestSound() const noexcept { return outputDeviceReady; }

    sonoroom::DriverLatencySummary getLatencySummary() const noexcept { return latencySummary; }

    int getPreferredHeight() const noexcept
    {
        if (!isStandaloneDeviceMode())
            return onOpenAudioSettings ? 250 : 210;
        return onOpenAudioSettings ? 404 : 364;
    }

    // Re-applies static and dynamic localized strings after a live language change.
    void refreshLocalizedText()
    {
        inputDeviceLabel.setText(TRANS("Input device"), juce::dontSendNotification);
        outputDeviceLabel.setText(TRANS("Output device"), juce::dontSendNotification);
        inputDeviceBox.setTitle(TRANS("Input device"));
        inputDeviceBox.setTooltip(TRANS("Select microphone or audio input device"));
        inputDeviceBox.setTextWhenNothingSelected(TRANS("None"));
        inputDeviceBox.setTextWhenNoChoicesAvailable(TRANS("No input devices"));
        outputDeviceBox.setTitle(TRANS("Output device"));
        outputDeviceBox.setTooltip(TRANS("Select headphones or speaker output device"));
        outputDeviceBox.setTextWhenNothingSelected(TRANS("None"));
        outputDeviceBox.setTextWhenNoChoicesAvailable(TRANS("No output devices"));

        testSoundButton.setButtonText(TRANS("Play test sound"));
        testSoundButton.setTitle(TRANS("Play test sound"));
        level.setText(TRANS("Microphone input level"), juce::dontSendNotification);
        monitor.setButtonText(TRANS("Hear my microphone"));
        monitor.setTitle(TRANS("Hear my microphone"));
        monitor.setTooltip(TRANS("Hear my microphone"));
        hint.setText(TRANS("Use headphones to avoid feedback."), juce::dontSendNotification);
        audioSettingsButton.setButtonText(TRANS("Audio settings..."));
        audioSettingsButton.setTitle(TRANS("Open full Audio Settings"));
        audioSettingsButton.setTooltip(TRANS("Open full Audio Settings"));

        updateTestSoundHint();
        repaint();
    }

    void refreshDeviceState()
    {
        isSyncingDevices = true;
        outputDeviceReady = false;

        if (deviceManager != nullptr) {
            const auto setup = deviceManager->getAudioDeviceSetup();
            juce::StringArray inputNames;
            juce::StringArray outputNames;
            if (auto* deviceType = deviceManager->getCurrentDeviceTypeObject()) {
                inputNames = deviceType->getDeviceNames(true);
                outputNames = deviceType->getDeviceNames(false);
            }

            populateDeviceBox(inputDeviceBox, inputNames, setup.inputDeviceName);
            populateDeviceBox(outputDeviceBox, outputNames, setup.outputDeviceName);

            auto* device = deviceManager->getCurrentAudioDevice();
            outputDeviceReady = device != nullptr && device->getActiveOutputChannels().countNumberOfSetBits() > 0;
            testSoundButton.setEnabled(outputDeviceReady);

            if (device != nullptr) {
                latencySummary = sonoroom::computeDriverLatency(
                    device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples(),
                    device->getInputLatencyInSamples(), device->getOutputLatencyInSamples(), true);
            } else {
                latencySummary =
                    sonoroom::computeDriverLatency(processor.getSampleRate(), processor.getBlockSize(), 0, 0, true);
            }
        } else {
            latencySummary =
                sonoroom::computeDriverLatency(processor.getSampleRate(), processor.getBlockSize(), 0, 0, false);
        }

        isSyncingDevices = false;
        updateTestSoundHint();
        repaint();
    }

    void visibilityChanged() override
    {
        if (!isShowing()) {
            monitor.setToggleState(false, juce::dontSendNotification);
            processor.setMicTestLoopback(false);
        }
    }

    void paint(juce::Graphics& g) override
    {
        if (latencyCardBounds.isEmpty())
            return;

        using namespace roomstyle;
        auto card = latencyCardBounds.toFloat();
        g.setColour(surface);
        g.fillRoundedRectangle(card, 10.0f);
        g.setColour(edge);
        g.drawRoundedRectangle(card.reduced(0.5f), 10.0f, 1.0f);

        auto inner = card.reduced(12.0f, 8.0f);
        auto headerRow = inner.removeFromTop(20.0f);

        const auto badgeText = healthBadgeText(latencySummary.health);
        const auto badgeColour = healthBadgeColour(latencySummary.health);
        const auto badgeFont = roomFont(11.5f, juce::Font::bold);
        const float badgeW = juce::jlimit(
            54.0f, 108.0f, static_cast<float>(juce::GlyphArrangement::getStringWidthInt(badgeFont, badgeText)) + 18.0f);
        auto badgeBounds = headerRow.removeFromRight(badgeW).reduced(0.0f, 1.0f);

        g.setFont(roomFont(12.0f, juce::Font::bold));
        g.setColour(textSecondary);
        const auto heading =
            latencySummary.driverReported ? TRANS("Driver-reported latency") : TRANS("Host buffer latency");
        g.drawFittedText(heading, headerRow.toNearestInt(), juce::Justification::centredLeft, 1, 0.75f);

        // Health badge pill
        const float pillRadius = badgeBounds.getHeight() * 0.5f;
        g.setColour(badgeColour.withAlpha(0.20f));
        g.fillRoundedRectangle(badgeBounds, pillRadius);
        g.setColour(badgeColour.withAlpha(0.75f));
        g.drawRoundedRectangle(badgeBounds.reduced(0.5f), pillRadius, 1.0f);
        g.setFont(badgeFont);
        g.setColour(badgeColour);
        g.drawFittedText(badgeText, badgeBounds.toNearestInt(), juce::Justification::centred, 1, 0.8f);

        inner.removeFromTop(3.0f);
        auto totalRow = inner.removeFromTop(20.0f);
        g.setFont(roomFont(14.5f, juce::Font::bold));
        g.setColour(latencySummary.available ? textPrimary : textMuted);
        const auto totalLabel = latencySummary.driverReported ? TRANS("Round-trip") : TRANS("Est. round-trip");
        const auto totalValue =
            latencySummary.available ? formatMs(latencySummary.roundTripMs) : juce::String::fromUTF8("\xE2\x80\x94");
        g.drawFittedText(totalLabel + ": " + totalValue, totalRow.toNearestInt(), juce::Justification::centredLeft, 1,
                         0.75f);

        auto detailRow = inner;
        g.setFont(roomFont(11.5f));
        g.setColour(textSecondary);
        juce::String detailText;
        if (latencySummary.available) {
            const auto rateKhz = juce::String(latencySummary.sampleRate / 1000.0, 1) + " kHz";
            if (latencySummary.driverReported) {
                detailText = TRANS("In") + ": " + formatMs(latencySummary.inputMs) + "  \xC2\xB7  " + TRANS("Out") +
                             ": " + formatMs(latencySummary.outputMs) + "  \xC2\xB7  " + TRANS("Buffer") + ": " +
                             formatMs(latencySummary.bufferMs);
            } else {
                detailText = TRANS("Buffer") + ": " + formatMs(latencySummary.bufferMs) + " (" +
                             juce::String(latencySummary.bufferSizeSamples) + " @ " + rateKhz + ")";
            }
        } else {
            detailText = TRANS("Audio device not active");
        }
        g.drawFittedText(detailText, detailRow.toNearestInt(), juce::Justification::centredLeft, 1, 0.7f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16);

        if (isStandaloneDeviceMode()) {
            inputDeviceLabel.setBounds(area.removeFromTop(18));
            inputDeviceBox.setBounds(area.removeFromTop(30));
            area.removeFromTop(8);

            outputDeviceLabel.setBounds(area.removeFromTop(18));
            outputDeviceBox.setBounds(area.removeFromTop(30));
            area.removeFromTop(8);

            auto testRow = area.removeFromTop(30);
            testSoundButton.setBounds(testRow.removeFromLeft(juce::jmin(156, testRow.getWidth())));
            testRow.removeFromLeft(10);
            testSoundHint.setBounds(testRow);
            area.removeFromTop(12);
        }

        level.setBounds(area.removeFromTop(20));
        meter.setBounds(area.removeFromTop(20));
        area.removeFromTop(6);
        monitor.setBounds(area.removeFromTop(28));
        hint.setBounds(area.removeFromTop(18));
        area.removeFromTop(12);

        latencyCardBounds = area.removeFromTop(74);

        if (audioSettingsButton.isVisible()) {
            area.removeFromTop(10);
            audioSettingsButton.setBounds(area.removeFromTop(30));
        }
    }

    // Accessors for deterministic unit tests.
    const juce::ComboBox& getInputDeviceBox() const noexcept { return inputDeviceBox; }
    const juce::ComboBox& getOutputDeviceBox() const noexcept { return outputDeviceBox; }
    const juce::TextButton& getTestSoundButton() const noexcept { return testSoundButton; }
    const juce::TextButton& getAudioSettingsButton() const noexcept { return audioSettingsButton; }
    const juce::Label& getTestSoundHint() const noexcept { return testSoundHint; }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        lastDeviceError.clear();
        refreshDeviceState();
    }

    static void populateDeviceBox(juce::ComboBox& box, const juce::StringArray& names, const juce::String& activeName)
    {
        box.clear(juce::dontSendNotification);
        int selectedId = 0;
        for (int i = 0; i < names.size(); ++i) {
            const int id = i + 1;
            box.addItem(names[i], id);
            if (names[i] == activeName)
                selectedId = id;
        }
        box.setEnabled(!names.isEmpty());
        if (selectedId > 0)
            box.setSelectedId(selectedId, juce::dontSendNotification);
        else
            box.setSelectedId(0, juce::dontSendNotification);
    }

    void applyDeviceSelection(bool isInput)
    {
        if (isSyncingDevices || deviceManager == nullptr)
            return;

        auto& box = isInput ? inputDeviceBox : outputDeviceBox;
        const auto selectedName = box.getText();
        if (selectedName.isEmpty())
            return;

        auto setup = deviceManager->getAudioDeviceSetup();
        bool separateIO = true;
        if (auto* deviceType = deviceManager->getCurrentDeviceTypeObject())
            separateIO = deviceType->hasSeparateInputsAndOutputs();

        if (!separateIO) {
            setup.inputDeviceName = selectedName;
            setup.outputDeviceName = selectedName;
            setup.useDefaultInputChannels = true;
            setup.useDefaultOutputChannels = true;
        } else if (isInput) {
            setup.inputDeviceName = selectedName;
            setup.useDefaultInputChannels = true;
        } else {
            setup.outputDeviceName = selectedName;
            setup.useDefaultOutputChannels = true;
        }

        lastDeviceError = deviceManager->setAudioDeviceSetup(setup, true);
        refreshDeviceState();
    }

    void updateTestSoundHint()
    {
        if (!isStandaloneDeviceMode())
            return;

        if (lastDeviceError.isNotEmpty()) {
            testSoundHint.setColour(juce::Label::textColourId, roomstyle::redMutedText);
            testSoundHint.setText(lastDeviceError, juce::dontSendNotification);
            testSoundButton.setTooltip(outputDeviceReady ? TRANS("Play a short tone through the selected output device")
                                                         : TRANS("No output device available"));
        } else if (!outputDeviceReady) {
            testSoundHint.setColour(juce::Label::textColourId, roomstyle::textMuted);
            testSoundHint.setText(TRANS("No output device available"), juce::dontSendNotification);
            testSoundButton.setTooltip(TRANS("No output device available"));
        } else {
            testSoundHint.setColour(juce::Label::textColourId, roomstyle::textMuted);
            testSoundHint.setText({}, juce::dontSendNotification);
            testSoundButton.setTooltip(TRANS("Play a short tone through the selected output device"));
        }
    }

    static juce::String formatMs(double ms)
    {
        const auto text = juce::String(ms, 1);
        return (text.endsWith(".0") ? text.dropLastCharacters(2) : text) + " ms";
    }

    static juce::String healthBadgeText(sonoroom::DriverLatencyHealth health)
    {
        switch (health) {
        case sonoroom::DriverLatencyHealth::Good:
            return TRANS("Low");
        case sonoroom::DriverLatencyHealth::Moderate:
            return TRANS("Moderate");
        case sonoroom::DriverLatencyHealth::High:
            return TRANS("High");
        default:
            return juce::String::fromUTF8("\xE2\x80\x94");
        }
    }

    static juce::Colour healthBadgeColour(sonoroom::DriverLatencyHealth health)
    {
        switch (health) {
        case sonoroom::DriverLatencyHealth::Good:
            return roomstyle::greenSpeak;
        case sonoroom::DriverLatencyHealth::Moderate:
            return roomstyle::latencyWarn;
        case sonoroom::DriverLatencyHealth::High:
            return roomstyle::redDestruct;
        default:
            return roomstyle::textMuted;
        }
    }

    roomstyle::RoomLookAndFeel roomLookAndFeel;
    SonobusAudioProcessor& processor;
    juce::AudioDeviceManager* deviceManager = nullptr;
    std::function<void()> onOpenAudioSettings;
    bool isSyncingDevices = false;
    bool outputDeviceReady = false;
    juce::String lastDeviceError;
    sonoroom::DriverLatencySummary latencySummary;
    juce::Rectangle<int> latencyCardBounds;

    juce::Label inputDeviceLabel{{}, TRANS("Input device")};
    juce::ComboBox inputDeviceBox;
    juce::Label outputDeviceLabel{{}, TRANS("Output device")};
    juce::ComboBox outputDeviceBox;
    juce::TextButton testSoundButton{TRANS("Play test sound")};
    juce::Label testSoundHint;
    juce::Label level { {}, TRANS("Microphone input level") };
    foleys::LevelMeter meter { foleys::LevelMeter::Horizontal | foleys::LevelMeter::Minimal };
    juce::ToggleButton monitor { TRANS("Hear my microphone") };
    juce::Label hint { {}, TRANS("Use headphones to avoid feedback.") };
    juce::TextButton audioSettingsButton{TRANS("Audio settings...")};
};
