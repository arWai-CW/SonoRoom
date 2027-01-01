// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Studio One-style Inputs bay for the SonoRoom console mixer.
// Shown at the far left of the console for every active input channel.
// Provides per-channel input gain (bound to group gain on single-channel/single-group
// setups and independent per-channel trim on multi-input interfaces), rehearsal
// headphone self-monitoring (bound to paramDry with speaker feedback warning),
// and zero-latency built-in JUCE DSP input dynamics (Noise Gate + Compressor).

#include "RoomMixerInsertRack.h"

namespace roommixer
{

class LocalInputsStrip final : public juce::Component
{
public:
    static constexpr int channelWidth = 72;
    static constexpr int channelGap = 2;
    static constexpr int collapsedWidth = 0;
    static constexpr int minChannelWidth = 56;
    static constexpr juce::uint32 accentArgb = 0xff38bdf8;

    explicit LocalInputsStrip(SonobusAudioProcessor& p,
                              std::function<juce::StringArray()> getInputChannelNamesFnIn = {})
        : processor(p),
          getInputChannelNamesFn(std::move(getInputChannelNamesFnIn))
    {
        collapsed = processor.isMixerInputBayCollapsed();

        collapseButton.setWantsKeyboardFocus(true);
        collapseButton.setMouseClickGrabsKeyboardFocus(false);
        collapseButton.onClick = [this] {
            const bool next = !collapsed;
            processor.setMixerInputBayCollapsed(next);
            setCollapsed(next, true);
        };
        addAndMakeVisible(collapseButton);

        headerLabel.setText(TRANS("Inputs"), juce::dontSendNotification);
        headerLabel.setFont(console::stripFont(11.5f, juce::Font::bold));
        headerLabel.setColour(juce::Label::textColourId, console::textBright.withAlpha(0.90f));
        headerLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(headerLabel);

        muteSend.setButtonText("M");
        muteSend.setIcon(StudioButton::Icon::micMute);
        muteSend.setTooltip(TRANS("Main Send Mute"));
        muteSendAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMainSendMute, muteSend);
        muteSend.onClick = [this] {
            processor.getUndoManager().beginNewTransaction(TRANS("Main Send Mute"));
        };
        addAndMakeVisible(muteSend);

        allOn.setButtonText(TRANS("All On"));
        allOn.setClickingTogglesState(false);
        allOn.setTooltip(TRANS("Unmute all inputs"));
        allOn.onClick = [this] { requestUnmuteAll(); };
        addAndMakeVisible(allOn);

        // Built-in zero-latency input dynamics bar (Gate / Comp / FX panel)
        gateToggle.setButtonText(TRANS("Gate"));
        gateToggle.setClickingTogglesState(false);
        gateToggle.setTooltip(TRANS("Toggle built-in input Noise Gate (0 ms latency)"));
        gateToggle.onClick = [this] {
            auto next = processor.getInputDynamicsParams();
            next.gateEnabled = !next.gateEnabled;
            requestDynamicsChange(TRANS("Input Noise Gate"), next);
        };
        addAndMakeVisible(gateToggle);

        compToggle.setButtonText(TRANS("Comp"));
        compToggle.setClickingTogglesState(false);
        compToggle.setTooltip(TRANS("Toggle built-in input Compressor (0 ms latency)"));
        compToggle.onClick = [this] {
            auto next = processor.getInputDynamicsParams();
            next.compEnabled = !next.compEnabled;
            requestDynamicsChange(TRANS("Input Compressor"), next);
        };
        addAndMakeVisible(compToggle);

        dynPanelButton.setButtonText("FX");
        dynPanelButton.setClickingTogglesState(false);
        dynPanelButton.setTooltip(TRANS("Input Dynamics settings & presets (Gate / Comp)"));
        dynPanelButton.onClick = [this] { openDynamicsPanel(); };
        addAndMakeVisible(dynPanelButton);

        // Rehearsal headphone self-monitor control bound directly to paramDry
        selfMonLabel.setText(TRANS("Self Mon"), juce::dontSendNotification);
        selfMonLabel.setFont(console::stripFont(9.5f, juce::Font::bold));
        selfMonLabel.setColour(juce::Label::textColourId, console::textDim);
        selfMonLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(selfMonLabel);

        selfMonDbPlate.setTooltip(TRANS("Self-Monitor level (double-click to mute)"));
        selfMonDbPlate.onDoubleClick = [this] { resetSelfMonitorToOff(); };
        addAndMakeVisible(selfMonDbPlate);

        selfMonSlider.setTooltip(
            TRANS("Rehearsal headphone self-monitor (local output only, does not affect peers or stream)"));
        selfMonSlider.setTitle(TRANS("Self Monitor"));
        selfMonSlider.setRange(0.0, 1.0, 0.0);
        selfMonSlider.setSkewFactor(0.5);
        selfMonSlider.setDoubleClickReturnValue(true, 0.0);
        selfMonSlider.onDragStart = [this] { processor.getUndoManager().beginNewTransaction(TRANS("Self Monitor")); };
        selfMonSlider.onValueChange = [this] {
            const float val = static_cast<float>(selfMonSlider.getValue());
            updateSelfMonReadout(val);
            maybeShowHeadphoneWarning(val);
        };
        selfMonAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramDry, selfMonSlider);
        addAndMakeVisible(selfMonSlider);
        updateSelfMonReadout(static_cast<float>(selfMonSlider.getValue()));

        // Speaker feedback guard banner (shown once in standalone mode on first self-monitor raise)
        feedbackWarnLabel.setText(TRANS("Use headphones"), juce::dontSendNotification);
        feedbackWarnLabel.setFont(console::stripFont(9.0f, juce::Font::bold));
        feedbackWarnLabel.setColour(juce::Label::textColourId, console::latencyWarn.brighter(0.15f));
        feedbackWarnLabel.setJustificationType(juce::Justification::centredLeft);
        feedbackWarnLabel.setTooltip(TRANS("Use headphones when self-monitoring to avoid speaker feedback"));
        addChildComponent(feedbackWarnLabel);

        feedbackOffButton.setButtonText(TRANS("Off"));
        feedbackOffButton.setClickingTogglesState(false);
        feedbackOffButton.setTooltip(TRANS("Reset Self-Monitor to off (-inf dB)"));
        feedbackOffButton.onClick = [this] {
            resetSelfMonitorToOff();
            dismissHeadphoneWarning();
        };
        addChildComponent(feedbackOffButton);

        feedbackOkButton.setButtonText("OK");
        feedbackOkButton.setClickingTogglesState(false);
        feedbackOkButton.setTooltip(TRANS("Dismiss headphone reminder"));
        feedbackOkButton.onClick = [this] { dismissHeadphoneWarning(); };
        addChildComponent(feedbackOkButton);

        laneViewport.setViewedComponent(&laneContainer, false);
        laneViewport.setScrollBarsShown(false, true, false, false);
        laneViewport.setScrollBarThickness(6);
        laneViewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        addAndMakeVisible(laneViewport);

        syncCollapsedUi();
        refreshNow();
    }

    ~LocalInputsStrip() override = default;

    std::function<void(bool)> onCollapsedChanged;

    void setCollapsed(bool shouldCollapse, bool notify = false)
    {
        if (collapsed == shouldCollapse) {
            syncCollapsedUi();
            return;
        }
        collapsed = shouldCollapse;
        syncCollapsedUi();
        resized();
        repaint();
        if (notify && onCollapsedChanged)
            onCollapsedChanged(collapsed);
    }

    bool isCollapsed() const { return collapsed; }

    int getPreferredWidth() const
    {
        if (collapsed)
            return collapsedWidth;
        const int n = juce::jmax(2, lastNumInputs);
        return 2 + n * channelWidth + (n - 1) * channelGap;
    }

    void syncChannelCount(int numInputs)
    {
        numInputs = juce::jlimit(0, roominput::maxChannels, numInputs);
        const int n = juce::jmax(1, numInputs);
        bool changed = false;
        if (n != lastNumInputs) {
            lastNumInputs = n;
            changed = true;
        }
        if (numInputs != rowCount) {
            rowCount = numInputs;
            rebuildChannels(numInputs);
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
            refreshLabels();
            nameRefreshTick = 0;
            changed = true;
        }
        if (changed)
            resized();
    }

    void refreshLocalizedText()
    {
        headerLabel.setText(TRANS("Inputs"), juce::dontSendNotification);
        muteSend.setTooltip(TRANS("Main Send Mute"));
        allOn.setButtonText(TRANS("All On"));
        allOn.setTooltip(TRANS("Unmute all inputs"));
        gateToggle.setButtonText(TRANS("Gate"));
        gateToggle.setTooltip(TRANS("Toggle built-in input Noise Gate (0 ms latency)"));
        compToggle.setButtonText(TRANS("Comp"));
        compToggle.setTooltip(TRANS("Toggle built-in input Compressor (0 ms latency)"));
        dynPanelButton.setTooltip(TRANS("Input Dynamics settings & presets (Gate / Comp)"));
        selfMonLabel.setText(TRANS("Self Mon"), juce::dontSendNotification);
        selfMonDbPlate.setTooltip(TRANS("Self-Monitor level (double-click to mute)"));
        selfMonSlider.setTooltip(
            TRANS("Rehearsal headphone self-monitor (local output only, does not affect peers or stream)"));
        selfMonSlider.setTitle(TRANS("Self Monitor"));
        feedbackWarnLabel.setText(TRANS("Use headphones"), juce::dontSendNotification);
        feedbackWarnLabel.setTooltip(TRANS("Use headphones when self-monitoring to avoid speaker feedback"));
        feedbackOffButton.setButtonText(TRANS("Off"));
        feedbackOffButton.setTooltip(TRANS("Reset Self-Monitor to off (-inf dB)"));
        feedbackOkButton.setTooltip(TRANS("Dismiss headphone reminder"));
        for (auto& channel : channels)
            channel->refreshLocalizedText();
        inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
        refreshLabels();
        refreshStateOnly();
        syncCollapsedUi();
        repaint();
    }

    void resized() override
    {
        if (collapsed) {
            const int bw = 24;
            collapseButton.setBounds((getWidth() - bw) / 2, 1, bw, bw);
            return;
        }

        auto area = getLocalBounds();
        auto header = area.removeFromTop(bands::insertHeader);
        auto btns = header.reduced(3, 1);
        collapseButton.setBounds(btns.removeFromLeft(24));
        btns.removeFromLeft(2);

        const bool showAllOn = getWidth() >= 92;
        allOn.setVisible(showAllOn);
        if (showAllOn) {
            allOn.setBounds(btns.removeFromRight(44));
            btns.removeFromRight(2);
        }
        muteSend.setBounds(btns.removeFromRight(24));

        const bool showLabel = getWidth() >= 110;
        headerLabel.setVisible(showLabel);
        if (showLabel) {
            const int labelX = collapseButton.getRight() + 4;
            const int labelRight = muteSend.getX() - 2;
            headerLabel.setBounds(labelX, 0, juce::jmax(0, labelRight - labelX), bands::insertHeader);
        }

        // Dynamics bar (Gate / Comp / FX + live GR indicator strip)
        dynBarBounds = area.removeFromTop(kDynBarHeight);
        {
            auto row = dynBarBounds.reduced(3, 3);
            row.removeFromBottom(3); // reserve space for GR bar
            const int fxW = 24;
            dynPanelButton.setBounds(row.removeFromRight(fxW));
            row.removeFromRight(2);
            const int half = juce::jmax(20, (row.getWidth() - 2) / 2);
            gateToggle.setBounds(row.removeFromLeft(half));
            row.removeFromLeft(2);
            compToggle.setBounds(row);
        }

        // Self-Monitor bar (paramDry)
        selfMonBarBounds = area.removeFromTop(kSelfMonBarHeight);
        {
            auto sm = selfMonBarBounds.reduced(4, 2);
            auto topRow = sm.removeFromTop(16);
            const int plateW = juce::jmin(48, juce::jmax(34, topRow.getWidth() / 2));
            selfMonDbPlate.setBounds(topRow.removeFromRight(plateW));
            topRow.removeFromRight(2);
            selfMonLabel.setBounds(topRow);
            sm.removeFromTop(2);
            selfMonSlider.setBounds(sm);
        }

        // Optional first-use headphone feedback warning banner
        if (feedbackWarningVisible) {
            feedbackWarnBounds = area.removeFromTop(kFeedbackWarnHeight);
            auto wb = feedbackWarnBounds.reduced(4, 3);
            feedbackOkButton.setBounds(wb.removeFromRight(24));
            wb.removeFromRight(2);
            feedbackOffButton.setBounds(wb.removeFromRight(28));
            wb.removeFromRight(3);
            feedbackWarnLabel.setBounds(wb);
        } else {
            feedbackWarnBounds = {};
        }

        auto body = area;
        laneViewport.setBounds(body);

        const int n = (int) channels.size();
        const int availW = juce::jmax(0, body.getWidth() - 2);
        const int gapTotal = juce::jmax(0, n - 1) * channelGap;
        const int laneW = n > 0
            ? juce::jmax(minChannelWidth, (availW - gapTotal) / n)
            : minChannelWidth;
        const int totalW = n > 0 ? 2 + n * laneW + gapTotal : availW;
        const bool needsScroll = totalW > body.getWidth();
        const int sbH = needsScroll ? laneViewport.getScrollBarThickness() : 0;
        const int innerH = juce::jmax(0, body.getHeight() - sbH);
        laneContainer.setSize(juce::jmax(totalW, body.getWidth()), innerH);
        for (int i = 0; i < n; ++i)
            channels[(size_t) i]->setBounds(1 + i * (laneW + channelGap), 0, laneW, innerH);
        if (!needsScroll)
            laneViewport.setViewPosition(0, 0);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::border);
        g.setColour(console::sectionHeader);
        g.fillRect(1, 1, getWidth() - 2, bands::insertHeader - 2);
        g.setColour(console::border);
        g.fillRect(1, bands::insertHeader - 1, getWidth() - 2, 1);

        if (collapsed) {
            paintCollapsedRail(g);
            return;
        }

        // Dynamics bar background + live GR indicator
        if (!dynBarBounds.isEmpty()) {
            g.setColour(console::stripSurface);
            g.fillRect(dynBarBounds.withTrimmedLeft(1).withTrimmedRight(1));
            g.setColour(console::border);
            g.fillRect(1, dynBarBounds.getBottom() - 1, getWidth() - 2, 1);

            const auto grTrack = juce::Rectangle<int>(dynBarBounds.getX() + 3, dynBarBounds.getBottom() - 4,
                                                      juce::jmax(0, dynBarBounds.getWidth() - 6), 2);
            g.setColour(console::well);
            g.fillRect(grTrack);
            if (currentGrDb > 0.1f && grTrack.getWidth() > 0) {
                const float frac = juce::jlimit(0.0f, 1.0f, currentGrDb / 24.0f);
                const int fillW = juce::jmax(2, juce::roundToInt(frac * (float)grTrack.getWidth()));
                g.setColour(console::latencyWarn);
                g.fillRect(grTrack.getRight() - fillW, grTrack.getY(), fillW, grTrack.getHeight());
            }
        }

        // Self-Monitor bar background
        if (!selfMonBarBounds.isEmpty()) {
            g.setColour(console::well);
            g.fillRect(selfMonBarBounds.withTrimmedLeft(1).withTrimmedRight(1));
            g.setColour(console::border);
            g.fillRect(1, selfMonBarBounds.getBottom() - 1, getWidth() - 2, 1);
        }

        // Headphone feedback warning banner
        if (feedbackWarningVisible && !feedbackWarnBounds.isEmpty()) {
            auto wb = feedbackWarnBounds.withTrimmedLeft(1).withTrimmedRight(1);
            g.setColour(juce::Colour(0xff382913));
            g.fillRect(wb);
            g.setColour(console::latencyWarn.withAlpha(0.75f));
            g.fillRect(wb.getX(), wb.getY(), 2, wb.getHeight());
            g.setColour(console::border);
            g.fillRect(1, wb.getBottom() - 1, getWidth() - 2, 1);
        }
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
    }

    void tickMeters(double timestampSec)
    {
        const double dtSec = (lastVBlankSec >= 0.0 && timestampSec > lastVBlankSec)
                                 ? juce::jlimit(0.001, 0.1, timestampSec - lastVBlankSec)
                                 : (1.0 / 60.0);
        lastVBlankSec = timestampSec;
        auto& postSrc = processor.getPostInputMeterSource();
        auto& preSrc = processor.getInputMeterSource();
        for (int ch = 0; ch < (int)channels.size(); ++ch) {
            const float peak = (ch < postSrc.getNumChannels()) ? postSrc.getRecentPeak(ch) : preSrc.getRecentPeak(ch);
            channels[(size_t)ch]->pushLevel(peak, dtSec);
        }
        const float gr = processor.getInputDynamicsGainReductionDb();
        if (std::abs(gr - currentGrDb) > 0.05f || (gr == 0.0f && currentGrDb != 0.0f)) {
            currentGrDb = gr;
            if (!collapsed && !dynBarBounds.isEmpty())
                repaint(dynBarBounds);
        }
        updateCombinedLevel(dtSec);
    }

    void resetMeterTimestamp() { lastVBlankSec = -1.0; }

    void refreshNow()
    {
        const int numInputs = processor.getMixerInputChannelCount();
        if (numInputs != rowCount) {
            rowCount = numInputs;
            lastNumInputs = juce::jmax(1, numInputs);
            rebuildChannels(numInputs);
            resized();
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray{};
            refreshLabels();
            nameRefreshTick = 0;
        } else if (++nameRefreshTick >= 5) {
            nameRefreshTick = 0;
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray{};
            refreshLabels();
        }
        refreshStateOnly();
    }

private:
    static constexpr int kDynBarHeight = 28;
    static constexpr int kSelfMonBarHeight = 40;
    static constexpr int kFeedbackWarnHeight = 28;

    static juce::String formatGainDb(float gain)
    {
        if (gain <= 0.0005f)
            return juce::String::fromUTF8("-\xe2\x88\x9e");
        const float db = juce::Decibels::gainToDecibels(gain, -60.0f);
        if (db <= -59.5f)
            return juce::String::fromUTF8("-\xe2\x88\x9e");
        if (std::abs(db) < 0.05f)
            return "0.0 dB";
        return (db > 0.0f ? "+" : "") + juce::String(db, 1) + " dB";
    }

    static juce::String collapseGlyph(bool isCollapsed)
    {
        return juce::String::fromUTF8(isCollapsed ? "\xC2\xBB" : "\xC2\xAB");
    }

    class CollapseButton final : public juce::Button
    {
    public:
        CollapseButton() : juce::Button("collapseInputs")
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
        {
            auto b = getLocalBounds().toFloat().reduced(1.0f);
            g.setColour(pressed ? console::sectionHeader.brighter(0.16f)
                                : hovered ? console::sectionHeader.brighter(0.22f)
                                          : console::sectionHeader);
            g.fillRoundedRectangle(b, 4.0f);
            g.setColour(hovered ? console::blue : console::border);
            g.drawRoundedRectangle(b, 4.0f, 1.0f);
            g.setColour(console::textBright);
            g.setFont(console::stripFont(13.0f, juce::Font::bold));
            g.drawText(getButtonText(), b.toNearestInt(), juce::Justification::centred, false);
            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(console::blue);
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 3.0f, 2.0f);
            }
        }
    };

    // Compact horizontal slider for Self-Monitor (paramDry)
    class SelfMonitorSlider final : public juce::Slider
    {
    public:
        SelfMonitorSlider() : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox)
        {
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void paint(juce::Graphics& g) override
        {
            auto b = getLocalBounds().toFloat().reduced(1.0f, 3.0f);
            const float cy = b.getCentreY();
            const float trackH = 5.0f;
            auto track = juce::Rectangle<float>(b.getX(), cy - trackH * 0.5f, b.getWidth(), trackH);

            g.setColour(juce::Colour(0xff131519));
            g.fillRoundedRectangle(track, 2.5f);
            g.setColour(console::border);
            g.drawRoundedRectangle(track, 2.5f, 1.0f);

            const double prop = valueToProportionOfLength(getValue());
            const float fillW = (float)prop * track.getWidth();
            if (fillW > 1.0f) {
                g.setColour(juce::Colour(accentArgb));
                g.fillRoundedRectangle(track.withWidth(fillW), 2.5f);
            }

            const float thumbW = 9.0f;
            const float thumbH = juce::jmin(14.0f, b.getHeight());
            const float thumbX =
                juce::jlimit(track.getX(), track.getRight() - thumbW, track.getX() + fillW - thumbW * 0.5f);
            const auto thumb = juce::Rectangle<float>(thumbX, cy - thumbH * 0.5f, thumbW, thumbH);
            g.setColour(isMouseOverOrDragging() ? console::textBright : juce::Colour(0xffb8c0cc));
            g.fillRoundedRectangle(thumb, 2.5f);
            g.setColour(console::border);
            g.drawRoundedRectangle(thumb, 2.5f, 1.0f);

            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(console::blue);
                g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 3.0f, 1.5f);
            }
        }
    };

    // Compact vertical input gain fader (0.0 .. 4.0, default 1.0 = 0.0 dB)
    class InputGainFader final : public juce::Slider
    {
    public:
        InputGainFader() : juce::Slider(juce::Slider::LinearVertical, juce::Slider::NoTextBox)
        {
            setRange(roominput::ChannelGainController::minGain, roominput::ChannelGainController::maxGain, 0.0);
            setSkewFactorFromMidPoint(1.0);
            setDoubleClickReturnValue(true, 1.0);
            setWantsKeyboardFocus(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        std::function<void(float startGain, float endGain)> onUserChangeCommitted;

        void mouseDown(const juce::MouseEvent& e) override
        {
            dragStartValue = (float)getValue();
            dragActive = true;
            juce::Slider::mouseDown(e);
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            juce::Slider::mouseUp(e);
            if (dragActive) {
                dragActive = false;
                const float endVal = (float)getValue();
                if (std::abs(endVal - dragStartValue) > 1e-5f && onUserChangeCommitted)
                    onUserChangeCommitted(dragStartValue, endVal);
            }
        }

        void mouseDoubleClick(const juce::MouseEvent& e) override
        {
            const float before = (float)getValue();
            juce::Slider::mouseDoubleClick(e);
            const float after = (float)getValue();
            if (std::abs(after - before) > 1e-5f && onUserChangeCommitted)
                onUserChangeCommitted(before, after);
        }

        void paint(juce::Graphics& g) override
        {
            auto b = getLocalBounds().toFloat();
            const float padY = 8.0f;
            if (b.getHeight() <= padY * 2.0f + 4.0f)
                return;

            const float cx = b.getCentreX();
            const float top = b.getY() + padY;
            const float bottom = b.getBottom() - padY;
            const float trackH = bottom - top;

            // 0 dB unity tick mark
            const float unityY = bottom - (float)valueToProportionOfLength(1.0) * trackH;
            g.setColour(console::textDim.withAlpha(0.55f));
            g.fillRect(b.getX() + 1.0f, unityY - 0.5f, b.getWidth() - 2.0f, 1.0f);

            // recessed groove
            const auto groove = juce::Rectangle<float>(cx - 2.0f, top, 4.0f, trackH);
            g.setColour(juce::Colour(0xff131519));
            g.fillRoundedRectangle(groove, 2.0f);
            g.setColour(console::border);
            g.drawRoundedRectangle(groove, 2.0f, 1.0f);

            const float prop = (float)valueToProportionOfLength(getValue());
            const float capY = bottom - prop * trackH;

            // active fill from bottom to cap
            if (bottom - capY > 1.0f) {
                g.setColour(juce::Colour(accentArgb).withAlpha(isEnabled() ? 0.65f : 0.25f));
                g.fillRoundedRectangle(juce::Rectangle<float>(cx - 1.5f, capY, 3.0f, bottom - capY), 1.5f);
            }

            // silver metallic fader cap
            const float capW = juce::jmin(18.0f, b.getWidth() - 2.0f);
            const float capH = 11.0f;
            const auto cap = juce::Rectangle<float>(cx - capW * 0.5f, capY - capH * 0.5f, capW, capH);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xffd0d6e0), cap.getX(), cap.getY(),
                                                   juce::Colour(0xff8c94a3), cap.getX(), cap.getBottom(), false));
            g.fillRoundedRectangle(cap, 2.0f);
            g.setColour(console::border);
            g.drawRoundedRectangle(cap, 2.0f, 1.0f);
            g.setColour(juce::Colour(0xff1b1e24));
            g.fillRect(cap.getX() + 2.0f, capY - 0.75f, cap.getWidth() - 4.0f, 1.5f);

            if (roomstyle::shouldDrawFocusRing(*this)) {
                g.setColour(console::blue);
                g.drawRoundedRectangle(b.reduced(0.5f), 3.0f, 1.5f);
            }
        }

    private:
        float dragStartValue = 1.0f;
        bool dragActive = false;
    };

    // Compact CallOutBox panel for built-in Noise Gate + Compressor parameters & presets
    class InputDynamicsPanel final : public juce::Component, private juce::Timer
    {
    public:
        explicit InputDynamicsPanel(SonobusAudioProcessor& p) : processor(p)
        {
            setSize(272, 336);

            titleLabel.setText(TRANS("Input Dynamics (0 ms)"), juce::dontSendNotification);
            titleLabel.setFont(console::stripFont(12.0f, juce::Font::bold));
            titleLabel.setColour(juce::Label::textColourId, console::textBright);
            addAndMakeVisible(titleLabel);

            grLabel.setFont(console::stripFont(10.0f, juce::Font::bold));
            grLabel.setColour(juce::Label::textColourId, console::latencyWarn);
            grLabel.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(grLabel);

            vocalPresetBtn.setButtonText(TRANS("Vocal"));
            vocalPresetBtn.setClickingTogglesState(false);
            vocalPresetBtn.onClick = [this] { applyPreset(roominput::InputDynamicsPreset::Vocal); };
            addAndMakeVisible(vocalPresetBtn);

            instPresetBtn.setButtonText(TRANS("Instrument"));
            instPresetBtn.setClickingTogglesState(false);
            instPresetBtn.onClick = [this] { applyPreset(roominput::InputDynamicsPreset::Instrument); };
            addAndMakeVisible(instPresetBtn);

            bypassPresetBtn.setButtonText(TRANS("Bypass"));
            bypassPresetBtn.setClickingTogglesState(false);
            bypassPresetBtn.onClick = [this] { applyPreset(roominput::InputDynamicsPreset::Bypass); };
            addAndMakeVisible(bypassPresetBtn);

            gateHeaderBtn.setButtonText(TRANS("Noise Gate"));
            gateHeaderBtn.setClickingTogglesState(true);
            gateHeaderBtn.onClick = [this] { pushParamsFromUi(); };
            addAndMakeVisible(gateHeaderBtn);

            compHeaderBtn.setButtonText(TRANS("Compressor"));
            compHeaderBtn.setClickingTogglesState(true);
            compHeaderBtn.onClick = [this] { pushParamsFromUi(); };
            addAndMakeVisible(compHeaderBtn);

            setupRow(gateThreshLabel, gateThreshSlider, TRANS("Threshold"), -80.0, 0.0, 0.5, " dB");
            setupRow(gateRatioLabel, gateRatioSlider, TRANS("Ratio"), 1.0, 20.0, 0.1, ":1");
            setupRow(gateAttackLabel, gateAttackSlider, TRANS("Attack"), 0.5, 100.0, 0.5, " ms");
            setupRow(gateReleaseLabel, gateReleaseSlider, TRANS("Release"), 10.0, 1000.0, 5.0, " ms");

            setupRow(compThreshLabel, compThreshSlider, TRANS("Threshold"), -60.0, 0.0, 0.5, " dB");
            setupRow(compRatioLabel, compRatioSlider, TRANS("Ratio"), 1.0, 20.0, 0.1, ":1");
            setupRow(compAttackLabel, compAttackSlider, TRANS("Attack"), 0.5, 200.0, 0.5, " ms");
            setupRow(compReleaseLabel, compReleaseSlider, TRANS("Release"), 10.0, 1000.0, 5.0, " ms");
            setupRow(compMakeupLabel, compMakeupSlider, TRANS("Makeup"), 0.0, 18.0, 0.5, " dB");

            syncFromProcessor();
            startTimerHz(20);
        }

        ~InputDynamicsPanel() override { stopTimer(); }

        std::function<void(const juce::String&, const roominput::InputDynamicsParams&)> onParamsChanged;

        void resized() override
        {
            auto area = getLocalBounds().reduced(10, 8);
            auto header = area.removeFromTop(20);
            grLabel.setBounds(header.removeFromRight(84));
            titleLabel.setBounds(header);
            area.removeFromTop(6);

            // Preset buttons
            auto presetRow = area.removeFromTop(22);
            const int pw = (presetRow.getWidth() - 8) / 3;
            vocalPresetBtn.setBounds(presetRow.removeFromLeft(pw));
            presetRow.removeFromLeft(4);
            instPresetBtn.setBounds(presetRow.removeFromLeft(pw));
            presetRow.removeFromLeft(4);
            bypassPresetBtn.setBounds(presetRow);
            area.removeFromTop(8);

            // Gate section
            gateHeaderBtn.setBounds(area.removeFromTop(22));
            area.removeFromTop(4);
            layoutRow(area, gateThreshLabel, gateThreshSlider);
            layoutRow(area, gateRatioLabel, gateRatioSlider);
            layoutRow(area, gateAttackLabel, gateAttackSlider);
            layoutRow(area, gateReleaseLabel, gateReleaseSlider);
            area.removeFromTop(8);

            // Compressor section
            compHeaderBtn.setBounds(area.removeFromTop(22));
            area.removeFromTop(4);
            layoutRow(area, compThreshLabel, compThreshSlider);
            layoutRow(area, compRatioLabel, compRatioSlider);
            layoutRow(area, compAttackLabel, compAttackSlider);
            layoutRow(area, compReleaseLabel, compReleaseSlider);
            layoutRow(area, compMakeupLabel, compMakeupSlider);
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(console::stripSurface);
            g.setColour(console::border);
            g.drawRect(getLocalBounds());
        }

    private:
        void setupRow(juce::Label& lbl, juce::Slider& s, const juce::String& name, double lo, double hi, double step,
                      const juce::String& suffix)
        {
            lbl.setText(name, juce::dontSendNotification);
            lbl.setFont(console::stripFont(10.0f));
            lbl.setColour(juce::Label::textColourId, console::textDim);
            addAndMakeVisible(lbl);

            s.setSliderStyle(juce::Slider::LinearHorizontal);
            s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 54, 18);
            s.setRange(lo, hi, step);
            s.setTextValueSuffix(suffix);
            s.setColour(juce::Slider::trackColourId, console::blue);
            s.setColour(juce::Slider::thumbColourId, console::textBright);
            s.setColour(juce::Slider::textBoxTextColourId, console::textBright);
            s.setColour(juce::Slider::textBoxBackgroundColourId, console::well);
            s.setColour(juce::Slider::textBoxOutlineColourId, console::border);
            s.onValueChange = [this] {
                if (!syncing)
                    pushParamsFromUi();
            };
            addAndMakeVisible(s);
        }

        static void layoutRow(juce::Rectangle<int>& area, juce::Label& lbl, juce::Slider& s)
        {
            auto r = area.removeFromTop(20);
            lbl.setBounds(r.removeFromLeft(66));
            s.setBounds(r);
            area.removeFromTop(2);
        }

        void syncFromProcessor()
        {
            syncing = true;
            const auto p = processor.getInputDynamicsParams();
            gateHeaderBtn.setToggleState(p.gateEnabled, juce::dontSendNotification);
            gateThreshSlider.setValue(p.gateThresholdDb, juce::dontSendNotification);
            gateRatioSlider.setValue(p.gateRatio, juce::dontSendNotification);
            gateAttackSlider.setValue(p.gateAttackMs, juce::dontSendNotification);
            gateReleaseSlider.setValue(p.gateReleaseMs, juce::dontSendNotification);

            compHeaderBtn.setToggleState(p.compEnabled, juce::dontSendNotification);
            compThreshSlider.setValue(p.compThresholdDb, juce::dontSendNotification);
            compRatioSlider.setValue(p.compRatio, juce::dontSendNotification);
            compAttackSlider.setValue(p.compAttackMs, juce::dontSendNotification);
            compReleaseSlider.setValue(p.compReleaseMs, juce::dontSendNotification);
            compMakeupSlider.setValue(p.compMakeupDb, juce::dontSendNotification);
            syncing = false;
        }

        void applyPreset(roominput::InputDynamicsPreset preset)
        {
            const auto p = roominput::InputDynamicsParams::forPreset(preset);
            if (onParamsChanged)
                onParamsChanged(TRANS("Input Dynamics Preset"), p);
            else
                processor.setInputDynamicsParams(p);
            syncFromProcessor();
        }

        void pushParamsFromUi()
        {
            roominput::InputDynamicsParams p;
            p.gateEnabled = gateHeaderBtn.getToggleState();
            p.gateThresholdDb = (float)gateThreshSlider.getValue();
            p.gateRatio = (float)gateRatioSlider.getValue();
            p.gateAttackMs = (float)gateAttackSlider.getValue();
            p.gateReleaseMs = (float)gateReleaseSlider.getValue();

            p.compEnabled = compHeaderBtn.getToggleState();
            p.compThresholdDb = (float)compThreshSlider.getValue();
            p.compRatio = (float)compRatioSlider.getValue();
            p.compAttackMs = (float)compAttackSlider.getValue();
            p.compReleaseMs = (float)compReleaseSlider.getValue();
            p.compMakeupDb = (float)compMakeupSlider.getValue();

            if (onParamsChanged)
                onParamsChanged(TRANS("Input Dynamics"), p);
            else
                processor.setInputDynamicsParams(p);
        }

        void timerCallback() override
        {
            const float gr = processor.getInputDynamicsGainReductionDb();
            const juce::String txt = gr > 0.1f ? (juce::String(-gr, 1) + " dB GR") : "0.0 dB GR";
            if (grLabel.getText() != txt)
                grLabel.setText(txt, juce::dontSendNotification);
        }

        SonobusAudioProcessor& processor;
        bool syncing = false;
        juce::Label titleLabel;
        juce::Label grLabel;
        StudioButton vocalPresetBtn{"Vocal", console::blue};
        StudioButton instPresetBtn{"Instrument", console::blue};
        StudioButton bypassPresetBtn{"Bypass", console::redMute};
        StudioButton gateHeaderBtn{"Noise Gate", console::blue};
        StudioButton compHeaderBtn{"Compressor", console::blue};
        juce::Label gateThreshLabel, gateRatioLabel, gateAttackLabel, gateReleaseLabel;
        juce::Slider gateThreshSlider, gateRatioSlider, gateAttackSlider, gateReleaseSlider;
        juce::Label compThreshLabel, compRatioLabel, compAttackLabel, compReleaseLabel, compMakeupLabel;
        juce::Slider compThreshSlider, compRatioSlider, compAttackSlider, compReleaseSlider, compMakeupSlider;
    };

    class InputChannelStrip final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        InputChannelStrip(SonobusAudioProcessor& p, int ch) : processor(p), channel(ch)
        {
            solo.setButtonText("S");
            solo.setClickingTogglesState(false);
            solo.setTooltip(TRANS("Solo this input (mute others)"));
            solo.onClick = [this] {
                if (onSoloRequested)
                    onSoloRequested(channel);
            };
            addAndMakeVisible(solo);

            mute.setButtonText("M");
            mute.setIcon(StudioButton::Icon::micMute);
            mute.setClickingTogglesState(false);
            mute.setTooltip(TRANS("Mute this input"));
            mute.onClick = [this] {
                if (onMuteRequested)
                    onMuteRequested(channel, !processor.isInputChannelMuted(channel));
            };
            addAndMakeVisible(mute);

            gainFader.setTooltip(TRANS("Input gain (double-click to reset to 0.0 dB)"));
            gainFader.setTitle(TRANS("Input Gain"));
            gainFader.onValueChange = [this] {
                const float g = (float)gainFader.getValue();
                processor.setInputChannelGain(channel, g);
                gainPlate.setText(formatGainDb(g));
            };
            gainFader.onUserChangeCommitted = [this](float startVal, float endVal) {
                if (onGainCommitted)
                    onGainCommitted(channel, startVal, endVal);
            };
            addAndMakeVisible(gainFader);

            gainPlate.setTooltip(TRANS("Input gain (double-click to reset to 0.0 dB)"));
            gainPlate.onDoubleClick = [this] {
                const float before = processor.getInputChannelGain(channel);
                if (std::abs(before - 1.0f) > 1e-5f) {
                    processor.setInputChannelGain(channel, 1.0f);
                    gainFader.setValue(1.0, juce::dontSendNotification);
                    gainPlate.setText(formatGainDb(1.0f));
                    if (onGainCommitted)
                        onGainCommitted(channel, before, 1.0f);
                }
            };
            addAndMakeVisible(gainPlate);
        }

        std::function<void(int, bool)> onMuteRequested;
        std::function<void(int)> onSoloRequested;
        std::function<void(int, float, float)> onGainCommitted;

        void setPerChannelControlsEnabled(bool enabled)
        {
            solo.setEnabled(enabled);
            mute.setEnabled(enabled);
            solo.setAlpha(enabled ? 1.0f : 0.45f);
            mute.setAlpha(enabled ? 1.0f : 0.45f);
        }

        void refreshLocalizedText()
        {
            solo.setTooltip(TRANS("Solo this input (mute others)"));
            mute.setTooltip(TRANS("Mute this input"));
            gainFader.setTooltip(TRANS("Input gain (double-click to reset to 0.0 dB)"));
            gainFader.setTitle(TRANS("Input Gain"));
            gainPlate.setTooltip(TRANS("Input gain (double-click to reset to 0.0 dB)"));
            setTooltip(hoveringDbBox ? TRANS("Peak level (click to reset)") : labelText);
        }

        std::function<void()> onStateChanged;

        void setLabelText(const juce::String& text)
        {
            if (labelText != text) {
                labelText = text;
                if (!hoveringDbBox)
                    setTooltip(labelText);
                repaint();
            }
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const bool overDb = dbBoxRect().contains(e.getPosition());
            hoveringDbBox = overDb;
            setTooltip(overDb ? TRANS("Peak level (click to reset)") : labelText);
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            hoveringDbBox = false;
            setTooltip(labelText);
        }

        void pushLevel(float peak, double dtSec = (1.0 / 30.0))
        {
            const float frames30 = (float)(juce::jlimit(0.001, 0.1, dtSec) * 30.0);
            const float decayed = level * std::pow(0.86f, frames30) - 0.004f * frames30;
            float next = juce::jmax(peak, decayed);
            if (next < 0.001f)
                next = 0.0f;

            bool meterChanged = false;
            bool dbBoxChanged = false;
            if (std::abs(next - level) > 0.0005f || (next == 0.0f && level != 0.0f)) {
                level = next;
                meterChanged = true;
            }
            // latched peak hold for the dB box
            if (peak > peakHold) {
                peakHold = peak;
                dbBoxChanged = true;
            }
            // decaying floating peak-hold line for the meter
            if (level >= holdLevel) {
                if (std::abs(level - holdLevel) > 0.0005f) {
                    holdLevel = level;
                    meterChanged = true;
                }
                holdSec = 1.0;
            } else if (holdSec > 0.0) {
                holdSec = juce::jmax(0.0, holdSec - juce::jlimit(0.001, 0.1, dtSec));
            } else {
                float nextHold = juce::jmax(0.0f, holdLevel * std::pow(0.94f, frames30) - 0.003f * frames30);
                if (nextHold < 0.001f)
                    nextHold = 0.0f;
                if (std::abs(nextHold - holdLevel) > 0.0005f || (nextHold == 0.0f && holdLevel != 0.0f)) {
                    holdLevel = nextHold;
                    meterChanged = true;
                }
            }
            if (meterChanged)
                repaint(meterRect().expanded(1));
            if (dbBoxChanged)
                repaint(dbBoxRect().expanded(1));
        }

        void syncFromProcessor()
        {
            const bool mutedNow = processor.isInputChannelMuted(channel);
            const bool onlyNow = processor.isInputChannelOnlyUnmuted(channel);
            bool changed = false;
            if (mute.getToggleState() != mutedNow) {
                mute.setToggleState(mutedNow, juce::dontSendNotification);
                changed = true;
            }
            if (solo.getToggleState() != onlyNow) {
                solo.setToggleState(onlyNow, juce::dontSendNotification);
                changed = true;
            }
            if (muted != mutedNow) {
                muted = mutedNow;
                changed = true;
            }
            if (!gainFader.isMouseButtonDown()) {
                const float g = processor.getInputChannelGain(channel);
                if (std::abs((float)gainFader.getValue() - g) > 1e-4f)
                    gainFader.setValue(g, juce::dontSendNotification);
                gainPlate.setText(formatGainDb(g));
            }
            if (changed)
                repaint();
        }

        void resized() override
        {
            const int half = juce::jmax(20, (getWidth() - 7) / 2);
            solo.setBounds(2, 1, half, 24);
            mute.setBounds(2 + half + 2, 1, half, 24);

            gainPlate.setBounds(gainPlateRect());
            gainFader.setBounds(faderRect());
        }

        void mouseDown(const juce::MouseEvent& e) override
        {
            if (dbBoxRect().contains(e.getPosition())) {
                peakHold = 0.0f;
                repaint();
            }
        }

        void paint(juce::Graphics& g) override
        {
            const int w = getWidth();
            g.fillAll(console::stripSurface);

            // 1. top S / M control bar
            g.setColour(console::stripSurface);
            g.fillRect(0, 0, w, 26);

            // 2. 2px accent divider
            g.setColour(juce::Colour(accentArgb).withAlpha(muted ? 0.28f : 1.0f));
            g.fillRect(0, 26, w, 2);

            // 3. channel name bar
            g.setColour(console::sectionHeader);
            g.fillRect(0, 28, w, 20);
            g.setColour(muted ? console::textFaint : console::textBright);
            g.setFont(console::stripFont(9.5f, juce::Font::bold));
            g.drawFittedText(labelText, juce::Rectangle<int>(2, 28, w - 4, 20),
                             juce::Justification::centred, 1);

            // 4. clickable peak-hold dB box
            const auto dbBox = dbBoxRect();
            g.setColour(console::well);
            g.fillRect(dbBox);
            g.setColour(console::border);
            g.drawRect(dbBox);
            const float peakHoldDb = peakHold > 0.0f
                ? juce::Decibels::gainToDecibels(peakHold, -60.0f)
                : -60.0f;
            juce::String dbText;
            if (peakHoldDb <= -60.0f)
                dbText = juce::String::fromUTF8("-\xe2\x88\x9e");
            else if (peakHoldDb >= 0.0f)
                dbText = "+" + juce::String(peakHoldDb, 1);
            else
                dbText = juce::String(peakHoldDb, 1);
            g.setColour(peakHoldDb >= 0.0f ? juce::Colour(0xfff05252)
                                           : (muted ? console::textFaint : console::textDim.brighter(0.25f)));
            g.setFont(console::stripFont(9.0f, juce::Font::bold));
            g.drawFittedText(dbText, dbBox.reduced(1, 0), juce::Justification::centred, 1);

            // 5. tall vertical Studio One segmented peak meter (right of gain fader)
            paintMeter(g, meterRect());

            // 6. aligned bottom footer
            const auto footer = footerRect();
            const auto tagRect = footer.withTrimmedBottom(27);
            const auto plateRect = footer.withTrimmedTop(bands::footer - 27);
            g.setColour(console::sectionHeader.darker(0.08f));
            g.fillRect(tagRect);
            g.setColour(muted ? console::textFaint : console::textBright.withAlpha(0.90f));
            g.setFont(console::stripFont(9.5f, juce::Font::bold));
            g.drawFittedText("IN " + juce::String(channel + 1), tagRect.reduced(2, 0),
                             juce::Justification::centred, 1);

            const juce::String plateText = TRANS("In") + " " + juce::String(channel + 1);
            if (muted) {
                g.setColour(juce::Colour(0xff252930));
                g.fillRect(plateRect);
                g.setColour(console::textDim);
                g.setFont(console::stripFont(12.0f, juce::Font::bold));
                g.drawFittedText(plateText, plateRect.reduced(2, 1), juce::Justification::centred, 1);
            } else {
                const juce::Colour accent(accentArgb);
                g.setGradientFill(juce::ColourGradient(accent.brighter(0.08f), (float) plateRect.getX(), (float) plateRect.getY(),
                                                       accent.darker(0.08f), (float) plateRect.getX(), (float) plateRect.getBottom(), false));
                g.fillRect(plateRect);
                g.setColour(juce::Colour(0xff0e1014));
                g.setFont(console::stripFont(12.0f, juce::Font::bold));
                g.drawFittedText(plateText, plateRect.reduced(2, 1), juce::Justification::centred, 1, 0.78f);
            }
            // crisp 1px footer borders and plate top highlight, drawn after fills
            g.setColour(console::border);
            g.fillRect(footer.getX(), footer.getY(), footer.getWidth(), 1);
            g.fillRect(footer.getX(), plateRect.getY(), footer.getWidth(), 1);
            if (!muted) {
                g.setColour(juce::Colour(0x28ffffff));
                g.fillRect(plateRect.getX(), plateRect.getY() + 1, plateRect.getWidth(), 1);
            }
        }

    private:
        struct MeterAnchor { float db; float frac; };
        static const MeterAnchor* meterAnchors()
        {
            static const MeterAnchor anchors[] = {
                { 0.0f, 1.00f }, { -3.0f, 0.93f }, { -6.0f, 0.86f },
                { -9.0f, 0.79f }, { -12.0f, 0.72f }, { -24.0f, 0.48f },
                { -36.0f, 0.26f }, { -48.0f, 0.12f }, { -60.0f, 0.00f }
            };
            return anchors;
        }

        static float dbToMeterFraction(float db)
        {
            if (db >= 0.0f) return 1.0f;
            if (db <= -60.0f) return 0.0f;
            const MeterAnchor* a = meterAnchors();
            for (int i = 0; i < 8; ++i) {
                if (db <= a[i].db && db >= a[i + 1].db) {
                    const float t = (a[i].db - db) / (a[i].db - a[i + 1].db);
                    return a[i].frac + t * (a[i + 1].frac - a[i].frac);
                }
            }
            return 0.0f;
        }

        static float fractionToDb(float f)
        {
            if (f >= 1.0f) return 0.0f;
            if (f <= 0.0f) return -60.0f;
            const MeterAnchor* a = meterAnchors();
            for (int i = 0; i < 8; ++i) {
                if (f <= a[i].frac && f >= a[i + 1].frac) {
                    const float t = (a[i].frac - f) / (a[i].frac - a[i + 1].frac);
                    return a[i].db + t * (a[i + 1].db - a[i].db);
                }
            }
            return -60.0f;
        }

        juce::Rectangle<int> dbBoxRect() const
        {
            return juce::Rectangle<int>(2, 50, juce::jmax(0, getWidth() - 4), 18);
        }

        juce::Rectangle<int> gainPlateRect() const
        {
            const int footerY = getHeight() - bands::footer;
            return juce::Rectangle<int>(2, juce::jmax(70, footerY - 18), juce::jmax(0, getWidth() - 4), 16);
        }

        juce::Rectangle<int> faderRect() const
        {
            const int top = 70;
            const int bottom = gainPlateRect().getY() - 2;
            const int faderW = juce::jmin(22, juce::jmax(16, (getWidth() - 6) / 3));
            return juce::Rectangle<int>(2, top, faderW, juce::jmax(0, bottom - top));
        }

        juce::Rectangle<int> meterRect() const
        {
            const auto fr = faderRect();
            const int x = fr.getRight() + 2;
            const int w = juce::jmax(0, getWidth() - x - 2);
            return juce::Rectangle<int>(x, fr.getY(), w, fr.getHeight());
        }

        juce::Rectangle<int> footerRect() const
        {
            return juce::Rectangle<int>(0, juce::jmax(0, getHeight() - bands::footer),
                                        getWidth(), bands::footer);
        }

        void paintMeter(juce::Graphics& g, juce::Rectangle<int> area)
        {
            if (area.getWidth() < 8 || area.getHeight() < 8)
                return;
            g.setColour(juce::Colour(0xff131519));
            g.fillRect(area);
            g.setColour(console::border);
            g.drawRect(area);

            const float innerTop = (float) area.getY() + 2.0f;
            const float innerBottom = (float) area.getBottom() - 2.0f;
            const float innerH = innerBottom - innerTop;
            if (innerH < 6.0f)
                return;

            const bool showScale = area.getWidth() >= 28;
            const int scaleW = showScale ? 16 : 0;
            const int ledX = area.getX() + (showScale ? scaleW : 2);
            const int ledW = juce::jmax(0, area.getRight() - ledX - 2);

            const float levelDb = level > 0.0f ? juce::Decibels::gainToDecibels(level, -60.0f) : -60.0f;
            const float litFraction = dbToMeterFraction(levelDb);

            if (showScale) {
                static const float scaleDbs[] = {0.0f, -3.0f, -6.0f, -9.0f, -12.0f, -24.0f, -36.0f, -48.0f, -60.0f};
                g.setFont(console::stripFont(7.5f));
                float lastLabelY = -1000.0f;
                for (const float db : scaleDbs) {
                    const float y = innerBottom - dbToMeterFraction(db) * innerH;
                    if (y - lastLabelY < 10.0f)
                        continue;
                    lastLabelY = y;
                    if (db == 0.0f)
                        g.setColour(console::textBright.withAlpha(0.85f));
                    else
                        g.setColour(muted ? juce::Colour(0xff4a88b8).withAlpha(0.55f) : juce::Colour(0xff4a88b8));
                    const juce::String txt = db == 0.0f ? "0" : juce::String((int)db);
                    g.drawFittedText(txt, juce::Rectangle<int>(area.getX() + 1, (int)(y - 5.0f), scaleW - 2, 10),
                                     juce::Justification::centred, 1);
                }
            }

            if (ledW > 2) {
                const int n = juce::jmax(1, (int) (innerH / 4.0f));
                for (int i = 0; i < n; ++i) {
                    const float f0 = (float) i / (float) n;
                    const float f1 = (float) (i + 1) / (float) n;
                    const float yTop = innerBottom - f1 * innerH;
                    const float yBot = innerBottom - f0 * innerH;
                    const float segH = juce::jmax(1.0f, (yBot - yTop) - 2.0f);
                    const juce::Rectangle<float> seg((float) ledX, yTop, (float) ledW, segH);
                    const bool topSeg = (i == n - 1);
                    const bool lit = ((f0 + f1) * 0.5f) <= litFraction;
                    const float segDb = fractionToDb((f0 + f1) * 0.5f);

                    juce::Colour c;
                    if (topSeg) {
                        c = lit ? juce::Colour(0xffef4444) : juce::Colour(0xff8e96a3);
                    } else if (!lit) {
                        c = juce::Colour(0xff173b56);
                    } else {
                        if (segDb >= -1.0f)
                            c = juce::Colour(0xffef4444);
                        else if (segDb >= -6.0f)
                            c = juce::Colour(0xffe8b339);
                        else
                            c = juce::Colour(0xff2ea8f0);
                        if (muted)
                            c = c.withAlpha(c.getFloatAlpha() * 0.38f);
                    }
                    g.setColour(c);
                    g.fillRect(seg);
                }

                if (holdLevel > 0.0005f) {
                    const float holdDb = juce::Decibels::gainToDecibels(holdLevel, -60.0f);
                    const float holdFrac = dbToMeterFraction(holdDb);
                    const float y = juce::jlimit(innerTop, innerBottom - 1.0f, innerBottom - holdFrac * innerH);
                    juce::Colour hc = holdDb >= 0.0f ? juce::Colour(0xffef4444) : juce::Colour(0xffdbeafe);
                    if (muted)
                        hc = hc.withAlpha(0.45f);
                    g.setColour(hc);
                    g.fillRect(juce::Rectangle<float>((float) ledX, y - 1.0f, (float) ledW, 1.5f));
                }
            }
        }

        SonobusAudioProcessor& processor;
        int channel = 0;
        juce::String labelText;
        bool muted = false;
        bool hoveringDbBox = false;
        float level = 0.0f;
        float peakHold = 0.0f;
        float holdLevel = 0.0f;
        double holdSec = 0.0;
        StudioButton solo { "S", console::amberSolo };
        StudioButton mute { "M", console::redMute };
        InputGainFader gainFader;
        ValuePlate gainPlate;
    };

    static std::vector<bool> captureMuteMask(SonobusAudioProcessor* proc, int count)
    {
        std::vector<bool> mask;
        if (!proc)
            return mask;
        mask.reserve((size_t) juce::jmax(0, count));
        for (int i = 0; i < count; ++i)
            mask.push_back(proc->isInputChannelMuted(i));
        return mask;
    }

    static void applyMuteMask(SonobusAudioProcessor* proc, const std::vector<bool>& mask)
    {
        if (!proc)
            return;
        for (int i = 0; i < (int) mask.size(); ++i)
            proc->setInputChannelMuted(i, mask[(size_t) i]);
    }

    void refreshAfterUndo()
    {
        refreshStateOnly();
        repaint();
    }

    template <typename MutateFn> void performMuteMaskChange(const juce::String& actionName, MutateFn&& mutate)
    {
        const int count = juce::jmax(1, (int) channels.size());
        auto before = captureMuteMask(&processor, count);
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        mutate(*proc);
        auto after = captureMuteMask(proc, count);
        if (before == after) {
            refreshAfterUndo();
            return;
        }
        roomundo::performValueChange(proc->getUndoManager(), actionName, std::move(before), std::move(after),
                                     [proc, safe](const std::vector<bool>& mask) {
                                         applyMuteMask(proc, mask);
                                         if (safe)
                                             safe->refreshAfterUndo();
                                     });
    }

    void requestMuteChange(int channel, bool newMuted)
    {
        performMuteMaskChange(TRANS("Mute Input"), [channel, newMuted](SonobusAudioProcessor& proc) {
            proc.setInputChannelMuted(channel, newMuted);
        });
    }

    void requestSoloChange(int channel)
    {
        performMuteMaskChange(TRANS("Solo Input"),
                              [channel](SonobusAudioProcessor& proc) { proc.toggleInputChannelOnly(channel); });
    }

    void requestUnmuteAll()
    {
        performMuteMaskChange(TRANS("Unmute All Inputs"),
                              [](SonobusAudioProcessor& proc) { proc.unmuteAllInputChannels(); });
    }

    void requestGainUndoCommit(int channel, float beforeGain, float afterGain)
    {
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        roomundo::performValueChange(proc->getUndoManager(), TRANS("Input Gain"), beforeGain, afterGain,
                                     [proc, safe, channel](const float& g) {
                                         proc->setInputChannelGain(channel, g);
                                         if (safe)
                                             safe->refreshAfterUndo();
                                     });
    }

    void requestDynamicsChange(const juce::String& actionName, const roominput::InputDynamicsParams& nextParams)
    {
        const auto before = processor.getInputDynamicsParams();
        const auto after = roominput::InputDynamicsParams::clamped(nextParams);
        if (before == after) {
            refreshStateOnly();
            return;
        }
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        roomundo::performValueChange(proc->getUndoManager(), actionName, before, after,
                                     [proc, safe](const roominput::InputDynamicsParams& p) {
                                         proc->setInputDynamicsParams(p);
                                         if (safe)
                                             safe->refreshAfterUndo();
                                     });
    }

    void openDynamicsPanel()
    {
        auto panel = std::make_unique<InputDynamicsPanel>(processor);
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        panel->onParamsChanged = [safe](const juce::String& actionName, const roominput::InputDynamicsParams& p) {
            if (safe)
                safe->requestDynamicsChange(actionName, p);
        };
        juce::CallOutBox::launchAsynchronously(std::move(panel), dynPanelButton.getScreenBounds(), nullptr);
    }

    void updateSelfMonReadout(float gain) { selfMonDbPlate.setText(formatGainDb(gain)); }

    void resetSelfMonitorToOff()
    {
        processor.getUndoManager().beginNewTransaction(TRANS("Self Monitor"));
        if (auto* param = processor.getValueTreeState().getParameter(SonobusAudioProcessor::paramDry))
            param->setValueNotifyingHost(0.0f);
        selfMonSlider.setValue(0.0, juce::dontSendNotification);
        updateSelfMonReadout(0.0f);
    }

    void maybeShowHeadphoneWarning(float gain)
    {
        if (gain <= 0.001f) {
            if (feedbackWarningVisible)
                dismissHeadphoneWarning();
            return;
        }
        if (headphoneWarningShown || !juce::JUCEApplicationBase::isStandaloneApp())
            return;
        headphoneWarningShown = true;
        feedbackWarningVisible = true;
        syncCollapsedUi();
        resized();
        repaint();
    }

    void dismissHeadphoneWarning()
    {
        if (!feedbackWarningVisible)
            return;
        feedbackWarningVisible = false;
        syncCollapsedUi();
        resized();
        repaint();
    }

    void syncCollapsedUi()
    {
        headerLabel.setVisible(!collapsed);
        muteSend.setVisible(!collapsed);
        allOn.setVisible(!collapsed);
        gateToggle.setVisible(!collapsed);
        compToggle.setVisible(!collapsed);
        dynPanelButton.setVisible(!collapsed);
        selfMonLabel.setVisible(!collapsed);
        selfMonDbPlate.setVisible(!collapsed);
        selfMonSlider.setVisible(!collapsed);
        const bool showWarn = !collapsed && feedbackWarningVisible;
        feedbackWarnLabel.setVisible(showWarn);
        feedbackOffButton.setVisible(showWarn);
        feedbackOkButton.setVisible(showWarn);
        laneViewport.setVisible(!collapsed);
        collapseButton.setButtonText(collapseGlyph(collapsed));
        const auto tip = collapsed ? TRANS("Expand Input Meters") : TRANS("Collapse Input Meters");
        collapseButton.setTooltip(tip);
        collapseButton.setTitle(tip);
        collapseButton.setDescription(tip);
    }

    void paintCollapsedRail(juce::Graphics& g)
    {
        const int w = getWidth();
        const int h = getHeight();
        if (h <= bands::insertHeader)
            return;

        const int footerH = 27;
        const int barX = juce::jmax(4, w / 2 - 5);
        const int barW = juce::jmin(12, juce::jmax(4, w - 8));
        const int barTop = bands::insertHeader + 6;
        const int barBottom = juce::jmax(barTop, h - footerH - 6);
        const auto bar = juce::Rectangle<int>(barX, barTop, barW, barBottom - barTop);
        if (bar.getHeight() >= 8) {
            g.setColour(juce::Colour(0xff131519));
            g.fillRect(bar);
            g.setColour(console::border);
            g.drawRect(bar);

            const float innerTop = (float) bar.getY() + 2.0f;
            const float innerBottom = (float) bar.getBottom() - 2.0f;
            const float innerH = innerBottom - innerTop;
            const float levelDb = combinedLevel > 0.0f
                ? juce::Decibels::gainToDecibels(combinedLevel, -60.0f)
                : -60.0f;
            const float litFraction = juce::jlimit(0.0f, 1.0f, (levelDb + 60.0f) / 60.0f);
            const int n = juce::jmax(1, (int) (innerH / 4.0f));
            for (int i = 0; i < n; ++i) {
                const float f0 = (float) i / (float) n;
                const float f1 = (float) (i + 1) / (float) n;
                const float yTop = innerBottom - f1 * innerH;
                const float yBot = innerBottom - f0 * innerH;
                const float segH = juce::jmax(1.0f, (yBot - yTop) - 2.0f);
                const auto seg = juce::Rectangle<float>((float) bar.getX() + 2.0f, yTop,
                                                        (float) juce::jmax(0, bar.getWidth() - 4), segH);
                const bool topSeg = (i == n - 1);
                const bool lit = ((f0 + f1) * 0.5f) <= litFraction;
                const float segDb = -60.0f + ((f0 + f1) * 0.5f) * 60.0f;
                juce::Colour c;
                if (topSeg) {
                    c = lit ? juce::Colour(0xffef4444) : juce::Colour(0xff8e96a3);
                } else if (!lit) {
                    c = juce::Colour(0xff173b56);
                } else {
                    if (segDb >= -1.0f)
                        c = juce::Colour(0xffef4444);
                    else if (segDb >= -6.0f)
                        c = juce::Colour(0xffe8b339);
                    else
                        c = juce::Colour(accentArgb);
                }
                g.setColour(c);
                g.fillRect(seg);
            }

            if (combinedHoldLevel > 0.0005f) {
                const float holdDb = juce::Decibels::gainToDecibels(combinedHoldLevel, -60.0f);
                const float holdFrac = juce::jlimit(0.0f, 1.0f, (holdDb + 60.0f) / 60.0f);
                const float y = juce::jlimit(innerTop, innerBottom - 1.0f, innerBottom - holdFrac * innerH);
                g.setColour(holdDb >= 0.0f ? juce::Colour(0xffef4444) : juce::Colour(0xffdbeafe));
                g.fillRect(juce::Rectangle<float>((float) bar.getX() + 2.0f, y - 1.0f,
                                                  (float) juce::jmax(0, bar.getWidth() - 4), 1.5f));
            }
        }

        const auto plate = juce::Rectangle<int>(1, juce::jmax(bands::insertHeader, h - footerH), w - 2, footerH);
        const juce::Colour accent(accentArgb);
        g.setGradientFill(juce::ColourGradient(accent.brighter(0.08f), (float) plate.getX(), (float) plate.getY(),
                                               accent.darker(0.08f), (float) plate.getX(), (float) plate.getBottom(), false));
        g.fillRect(plate);
        g.setColour(juce::Colour(0xff0e1014));
        g.setFont(console::stripFont(10.0f, juce::Font::bold));
        g.drawFittedText("IN", plate.reduced(1, 1), juce::Justification::centred, 1, 0.78f);
        g.setColour(console::border);
        g.fillRect(plate.getX(), plate.getY(), plate.getWidth(), 1);
        g.setColour(juce::Colour(0x28ffffff));
        g.fillRect(plate.getX(), plate.getY() + 1, plate.getWidth(), 1);
    }

    juce::String nameForChannel(int ch) const
    {
        juce::String name = processor.getInputChannelCustomName(ch);
        if (name.isEmpty() && ch >= 0 && ch < inputNames.size())
            name = inputNames[ch];
        if (name.isEmpty())
            name = TRANS("In") + " " + juce::String(ch + 1);
        return name;
    }

    void rebuildChannels(int numInputs)
    {
        laneContainer.removeAllChildren();
        channels.clear();
        channels.reserve((size_t) juce::jmax(0, numInputs));
        const bool perChannelEnabled = numInputs >= 2;
        for (int ch = 0; ch < numInputs; ++ch) {
            auto strip = std::make_unique<InputChannelStrip>(processor, ch);
            strip->onStateChanged = [this] { refreshStateOnly(); };
            strip->onMuteRequested = [this](int c, bool muted) { requestMuteChange(c, muted); };
            strip->onSoloRequested = [this](int c) { requestSoloChange(c); };
            strip->onGainCommitted = [this](int c, float before, float after) {
                requestGainUndoCommit(c, before, after);
            };
            strip->setPerChannelControlsEnabled(perChannelEnabled);
            laneContainer.addAndMakeVisible(*strip);
            channels.push_back(std::move(strip));
        }
    }

    void refreshLabels()
    {
        for (int ch = 0; ch < (int) channels.size(); ++ch)
            channels[(size_t) ch]->setLabelText(nameForChannel(ch));
    }

    void refreshStateOnly()
    {
        const bool perChannelEnabled = rowCount >= 2;
        for (auto& channel : channels) {
            channel->setPerChannelControlsEnabled(perChannelEnabled);
            channel->syncFromProcessor();
        }
        allOn.setEnabled(processor.hasAnyInputChannelMuted());

        const auto dyn = processor.getInputDynamicsParams();
        if (gateToggle.getToggleState() != dyn.gateEnabled)
            gateToggle.setToggleState(dyn.gateEnabled, juce::dontSendNotification);
        if (compToggle.getToggleState() != dyn.compEnabled)
            compToggle.setToggleState(dyn.compEnabled, juce::dontSendNotification);
        const bool anyDyn = dyn.gateEnabled || dyn.compEnabled;
        if (dynPanelButton.getToggleState() != anyDyn)
            dynPanelButton.setToggleState(anyDyn, juce::dontSendNotification);
        updateSelfMonReadout(static_cast<float>(selfMonSlider.getValue()));
    }

    void updateCombinedLevel(double dtSec = (1.0 / 30.0))
    {
        const int numInputs = processor.getMixerInputChannelCount();
        auto& postSrc = processor.getPostInputMeterSource();
        auto& preSrc = processor.getInputMeterSource();
        float peak = 0.0f;
        for (int ch = 0; ch < numInputs; ++ch) {
            const float p = (ch < postSrc.getNumChannels()) ? postSrc.getRecentPeak(ch) : preSrc.getRecentPeak(ch);
            peak = juce::jmax(peak, p);
        }

        const float frames30 = (float)(juce::jlimit(0.001, 0.1, dtSec) * 30.0);
        bool repaintNeeded = false;
        const float decayed = juce::jmax(0.0f, combinedLevel * std::pow(0.86f, frames30) - 0.004f * frames30);
        const float next = juce::jmax(peak, decayed);
        if (std::abs(next - combinedLevel) > 0.0005f || (next < 0.001f && combinedLevel != 0.0f)) {
            combinedLevel = next < 0.001f ? 0.0f : next;
            repaintNeeded = true;
        }
        if (combinedLevel >= combinedHoldLevel) {
            if (std::abs(combinedLevel - combinedHoldLevel) > 0.0005f)
                repaintNeeded = true;
            combinedHoldLevel = combinedLevel;
            combinedHoldSec = 1.0;
        } else if (combinedHoldSec > 0.0) {
            combinedHoldSec = juce::jmax(0.0, combinedHoldSec - juce::jlimit(0.001, 0.1, dtSec));
        } else {
            float nextHold = juce::jmax(0.0f, combinedHoldLevel * std::pow(0.94f, frames30) - 0.003f * frames30);
            if (nextHold < 0.001f)
                nextHold = 0.0f;
            if (std::abs(nextHold - combinedHoldLevel) > 0.0005f || (nextHold == 0.0f && combinedHoldLevel != 0.0f)) {
                combinedHoldLevel = nextHold;
                repaintNeeded = true;
            }
        }
        if (collapsed && repaintNeeded)
            repaint();
    }

    SonobusAudioProcessor& processor;
    std::function<juce::StringArray()> getInputChannelNamesFn;
    juce::StringArray inputNames;
    std::vector<std::unique_ptr<InputChannelStrip>> channels;
    int rowCount = -1;
    int lastNumInputs = 2;
    int nameRefreshTick = 0;
    bool collapsed = false;
    bool headphoneWarningShown = false;
    bool feedbackWarningVisible = false;
    float currentGrDb = 0.0f;
    float combinedLevel = 0.0f;
    float combinedHoldLevel = 0.0f;
    double combinedHoldSec = 0.0;
    double lastVBlankSec = -1.0;
    juce::Rectangle<int> dynBarBounds;
    juce::Rectangle<int> selfMonBarBounds;
    juce::Rectangle<int> feedbackWarnBounds;
    juce::Label headerLabel;
    StudioButton muteSend { "M", console::redMute };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteSendAttach;
    StudioButton allOn { "All On", console::blue };
    CollapseButton collapseButton;
    StudioButton gateToggle{"Gate", console::blue};
    StudioButton compToggle{"Comp", console::blue};
    StudioButton dynPanelButton{"FX", console::blue};
    juce::Label selfMonLabel;
    ValuePlate selfMonDbPlate;
    SelfMonitorSlider selfMonSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> selfMonAttach;
    juce::Label feedbackWarnLabel;
    StudioButton feedbackOffButton{"Off", console::redMute};
    StudioButton feedbackOkButton{"OK", console::blue};
    juce::Component laneContainer;
    juce::Viewport laneViewport;
};

} // namespace roommixer
