// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomPeerNetworkHistory.h"
#include "RoomPeerTransferRate.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

#include <cmath>
#include <functional>

class RoomPeerConnectionBadge : public juce::Label
{
public:
    RoomPeerConnectionBadge()
    {
        setFont(roomstyle::roomFont(12.0f));
        setColour(juce::Label::textColourId, roomstyle::textPrimary);
        setJustificationType(juce::Justification::centred);
        setInterceptsMouseClicks(true, false);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onClick;

    void setFailedState(bool shouldShowFailed) { failed = shouldShowFailed; repaint(); }

    int preferredWidth() const
    {
        const int textW = juce::jmax(
            juce::GlyphArrangement::getStringWidthInt(getFont(), getText().isNotEmpty() ? getText() : TRANS("Relayed")),
            juce::GlyphArrangement::getStringWidthInt(getFont(), TRANS("Relayed")));
        return juce::jmin(136, 12 + textW + 12);
    }

    void mouseEnter(const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent&) override { hovered = false; repaint(); }
    void mouseDown(const juce::MouseEvent&) override { activate(); }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey) {
            activate();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        const float radius = bounds.getHeight() * 0.5f;
        const auto accent = failed ? roomstyle::redDestruct : roomstyle::violetAccent;
        g.setColour(accent.withAlpha(hovered ? 0.28f : 0.15f));
        g.fillRoundedRectangle(bounds, radius);
        if (hovered || hasKeyboardFocus(true))
        {
            g.setColour(accent.withAlpha(hasKeyboardFocus(true) ? 0.85f : 0.5f));
            g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
        }
        auto* focus = roomstyle::FocusVisibleTracker::getOrCreate();
        if (hasKeyboardFocus(true) && focus != nullptr && focus->isKeyboardFocusVisible())
        {
            g.setColour(roomstyle::focusRing);
            g.drawRoundedRectangle(bounds.reduced(1.0f), radius - 1.0f, 2.0f);
        }
        g.setColour(findColour(juce::Label::textColourId));
        g.setFont(getFont());
        auto textArea = bounds.reduced(6.0f, 0.0f);
        textArea.removeFromRight(9.0f);
        g.drawFittedText(getText(), textArea.toNearestInt(), juce::Justification::centred, 1, 0.7f);
        // subtle chevron: this pill is a transport-mode selector
        const float cx = bounds.getRight() - 7.0f;
        const float cy = bounds.getCentreY() + 0.5f;
        juce::Path chevron;
        chevron.startNewSubPath(cx - 3.0f, cy - 1.5f);
        chevron.lineTo(cx, cy + 1.8f);
        chevron.lineTo(cx + 3.0f, cy - 1.5f);
        g.setColour(roomstyle::textSecondary.interpolatedWith(roomstyle::textPrimary, hovered ? 1.0f : 0.35f));
        g.strokePath(chevron, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::button);
    }

private:
    void activate()
    {
        if (isEnabled() && onClick)
            onClick();
    }

    bool hovered = false;
    bool failed = false;
};

class RoomPeerJitterModeBadge : public juce::Label
{
public:
    RoomPeerJitterModeBadge()
    {
        setFont(roomstyle::roomFont(11.0f, juce::Font::bold));
        setColour(juce::Label::textColourId, roomstyle::textPrimary);
        setJustificationType(juce::Justification::centred);
        setInterceptsMouseClicks(true, false);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onClick;

    void setManualOverrideState(bool shouldHighlight)
    {
        if (manualOverride != shouldHighlight) {
            manualOverride = shouldHighlight;
            repaint();
        }
    }

    int preferredWidth() const
    {
        const int textW =
            juce::GlyphArrangement::getStringWidthInt(getFont(), getText().isNotEmpty() ? getText() : TRANS("Auto"));
        return juce::jlimit(58, 126, 8 + textW + 16);
    }

    void mouseEnter(const juce::MouseEvent&) override
    {
        hovered = true;
        repaint();
    }
    void mouseExit(const juce::MouseEvent&) override
    {
        hovered = false;
        repaint();
    }
    void mouseDown(const juce::MouseEvent&) override { activate(); }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey) {
            activate();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat();
        const float radius = bounds.getHeight() * 0.5f;
        const auto accent = manualOverride ? roomstyle::latencyWarn : roomstyle::violetAccent;
        g.setColour(accent.withAlpha(hovered ? 0.30f : (manualOverride ? 0.24f : 0.16f)));
        g.fillRoundedRectangle(bounds, radius);
        if (hovered || manualOverride || hasKeyboardFocus(true)) {
            g.setColour(accent.withAlpha(hasKeyboardFocus(true) ? 0.85f : (manualOverride ? 0.72f : 0.5f)));
            g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
        }
        auto* focus = roomstyle::FocusVisibleTracker::getOrCreate();
        if (hasKeyboardFocus(true) && focus != nullptr && focus->isKeyboardFocusVisible()) {
            g.setColour(roomstyle::focusRing);
            g.drawRoundedRectangle(bounds.reduced(1.0f), radius - 1.0f, 2.0f);
        }
        g.setColour(manualOverride ? roomstyle::latencyWarn : findColour(juce::Label::textColourId));
        g.setFont(getFont());
        auto textArea = bounds.reduced(5.0f, 0.0f);
        textArea.removeFromRight(9.0f);
        g.drawFittedText(getText(), textArea.toNearestInt(), juce::Justification::centred, 1, 0.7f);

        const float cx = bounds.getRight() - 6.5f;
        const float cy = bounds.getCentreY() + 0.5f;
        juce::Path chevron;
        chevron.startNewSubPath(cx - 2.6f, cy - 1.3f);
        chevron.lineTo(cx, cy + 1.6f);
        chevron.lineTo(cx + 2.6f, cy - 1.3f);
        g.setColour((manualOverride ? roomstyle::latencyWarn : roomstyle::textSecondary)
                        .interpolatedWith(roomstyle::textPrimary, hovered ? 1.0f : 0.35f));
        g.strokePath(chevron, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::button);
    }

private:
    void activate()
    {
        if (isEnabled() && onClick)
            onClick();
    }

    bool hovered = false;
    bool manualOverride = false;
};

class RoomPeerNetworkStats : public juce::Component
{
public:
    static constexpr int height = 188;
    static constexpr double maxJitterBufferMs = 200.0;

    RoomPeerNetworkStats()
    {
        setInterceptsMouseClicks(false, true);

        jitterModeBadge.onClick = [this] { showJitterModeMenu(); };

        jitterSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        jitterSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        jitterSlider.setWantsKeyboardFocus(true);
        jitterSlider.setMouseClickGrabsKeyboardFocus(false);
        jitterSlider.setScrollWheelEnabled(false);
        jitterSlider.setRange(5.0, maxJitterBufferMs, 1.0);
        jitterSlider.setValue(30.0, juce::dontSendNotification);
        jitterSlider.onValueChange = [this] {
            if (isSyncingControls)
                return;
            const float targetMs = static_cast<float>(jitterSlider.getValue());
            applyManualJitterBufferMs(targetMs);
        };

        addAndMakeVisible(jitterModeBadge);
        addAndMakeVisible(jitterSlider);
        jitterModeBadge.setVisible(false);
        jitterSlider.setVisible(false);

        refreshLocalizedText();
    }

    std::function<void(SonobusAudioProcessor::AutoNetBufferMode)> onJitterModeChanged;
    std::function<void(float)> onJitterBufferMsChanged;

    void setStatus(const juce::String& statusText)
    {
        status = statusText;
        reset();
        jitterModeBadge.setVisible(false);
        jitterSlider.setVisible(false);
        setTitle(status);
        repaint();
    }

    void reset()
    {
        sendRate = {};
        receiveRate = {};
        history = {};
    }

    void refreshLocalizedText()
    {
        updateJitterControlPresentation();
        repaint();
    }

    void selectJitterMode(SonobusAudioProcessor::AutoNetBufferMode mode)
    {
        currentBufferMode = mode;
        updateJitterControlPresentation();
        if (onJitterModeChanged)
            onJitterModeChanged(mode);
    }

    void setManualJitterBufferMs(float targetMs)
    {
        const double clamped = juce::jlimit(static_cast<double>(minBufferMs),
                                            juce::jmax(maxJitterBufferMs, static_cast<double>(minBufferMs) + 1.0),
                                            static_cast<double>(targetMs));
        jitterSlider.setValue(clamped, juce::sendNotificationSync);
    }

    bool isChatManualOverrideActive() const noexcept
    {
        return chatModeActive && currentBufferMode == SonobusAudioProcessor::AutoNetBufferModeOff;
    }

    const RoomPeerJitterModeBadge& getJitterModeBadge() const noexcept { return jitterModeBadge; }
    const juce::Slider& getJitterSlider() const noexcept { return jitterSlider; }

    void update(SonobusAudioProcessor& processor, int index,
                const SonobusAudioProcessor::LatencyInfo& latency, float bufferMs)
    {
        using Processor = SonobusAudioProcessor;
        status.clear();
        const bool havePing = available(latency.pingMs);
        incomingMs = havePing && available(latency.incomingMs) ? latency.incomingMs : 0.0f;
        incomingText = wholeMilliseconds(incomingMs);
        pingText = milliseconds(latency.pingMs);
        rttText = (latency.estimated ? TRANS("Est. audio RTT") : TRANS("Audio RTT"))
            + ": " + milliseconds(havePing || latency.isreal ? latency.totalRoundtripMs : 0.0f);

        bool initCompleted = false;
        currentBufferMode = processor.getRemotePeerAutoresizeBufferMode(index, initCompleted);
        chatModeActive = processor.getSessionMode() == RoomSessionMode::Mode::Chat;
        minBufferMs = juce::jmax(5.0f, processor.getMinimumRemotePeerBufferTime());
        jitterMs = bufferMs;
        bufferText = milliseconds(bufferMs);

        isSyncingControls = true;
        const double sliderMax = juce::jmax(maxJitterBufferMs, static_cast<double>(minBufferMs) + 1.0);
        jitterSlider.setRange(static_cast<double>(minBufferMs), sliderMax, 1.0);
        if (!jitterSlider.isMouseButtonDown()) {
            const double clampedVal =
                juce::jlimit(static_cast<double>(minBufferMs), sliderMax,
                             available(bufferMs) ? static_cast<double>(bufferMs) : static_cast<double>(minBufferMs));
            jitterSlider.setValue(clampedVal, juce::dontSendNotification);
        }
        isSyncingControls = false;

        jitterModeBadge.setVisible(true);
        jitterSlider.setVisible(true);
        updateJitterControlPresentation();

        const auto dropped = processor.getRemotePeerPacketsDropped(index);
        const auto resent = processor.getRemotePeerPacketsResent(index);
        history.sample(available(incomingMs) ? std::optional<float>(incomingMs) : std::nullopt, dropped);
        const auto loss = history.lostBlocks();
        lossText = TRANS("Recent lost blocks") + ": " + (loss ? juce::String(*loss) : unavailable());
        packetText = TRANS("Dropped") + ": " + juce::String(dropped) + " / " + TRANS("Resent") + ": " + juce::String(resent);

        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        sendText = transfer(TRANS("Up"), sendRate.sample(processor.getRemotePeerBytesSent(index), nowMs));
        receiveText = transfer(TRANS("Down"), receiveRate.sample(processor.getRemotePeerBytesReceived(index), nowMs));
        const auto sendFormat = processor.getAudioCodeFormatName(processor.getRemotePeerAudioCodecFormat(index));
        Processor::AudioCodecFormatInfo receiveFormat;
        processor.getRemotePeerReceiveAudioCodecFormat(index, receiveFormat);
        const bool sameFormat = sendFormat == receiveFormat.name;
        codecText = sameFormat ? formatOrDash(sendFormat) : TRANS("Up") + ": " + formatOrDash(sendFormat);
        receiveCodecText = sameFormat ? juce::String() : TRANS("Down") + ": " + formatOrDash(receiveFormat.name);

        juce::String modeSummary = bufferMode;
        if (isChatManualOverrideActive())
            modeSummary += " - " + TRANS("Manual override");

        setTitle(TRANS("Estimated incoming audio latency") + ": " + incomingText + ", " + TRANS("Network ping (RTT)") +
                 ": " + pingText + ", " + lossText + ", " + rttText + ", " + TRANS("Jitter buffer") + ": " +
                 bufferText + " (" + modeSummary + "), " + packetText + ", " + sendText + ", " + receiveText + ", " +
                 codecText + (receiveCodecText.isEmpty() ? juce::String() : ", " + receiveCodecText));
        resized();
        repaint();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 7);
        area.removeFromTop(27); // paintChart
        area.removeFromTop(3);  // gap
        area.removeFromTop(37); // readings
        area.removeFromTop(13); // detail
        area.removeFromTop(12); // packetText
        area.removeFromTop(3);  // gap

        auto jitterRow = area.removeFromTop(20);
        const int pillW = juce::jmin(jitterRow.getWidth() / 2, jitterModeBadge.preferredWidth());
        jitterModeBadge.setBounds(jitterRow.removeFromRight(pillW).reduced(0, 1));

        jitterSlider.setBounds(area.removeFromTop(20));
    }

    void paint(juce::Graphics& g) override
    {
        using namespace roomstyle;
        auto area = getLocalBounds().toFloat();
        if (status.isNotEmpty()) {
            draw(g, status, area.removeFromTop(24.0f), 14.0f, textSecondary);
            return;
        }
        g.setColour(inkBg.withAlpha(0.48f));
        g.fillRoundedRectangle(area, 12.0f);
        area = area.reduced(10.0f, 7.0f);

        paintChart(g, area.removeFromTop(27.0f));
        area.removeFromTop(3.0f);
        auto readings = area.removeFromTop(37.0f);
        auto left = readings.removeFromLeft(readings.getWidth() * 0.5f).withTrimmedRight(5.0f);
        readings.removeFromLeft(5.0f);
        drawReading(g, left, TRANS("Est. latency"), incomingText, latencyColour(incomingMs));
        drawReading(g, readings, TRANS("Ping"), pingText, textPrimary);

        auto detail = area.removeFromTop(13.0f);
        draw(g, lossText, detail.removeFromLeft(detail.getWidth() * 0.5f).withTrimmedRight(3.0f), 12.0f, textSecondary);
        draw(g, rttText, detail.withTrimmedLeft(5.0f), 12.0f, textSecondary);
        draw(g, packetText, area.removeFromTop(12.0f), 12.0f, textSecondary);
        area.removeFromTop(3.0f);

        auto jitter = area.removeFromTop(20.0f);
        const float pillReserve =
            jitterModeBadge.isVisible() ? static_cast<float>(jitterModeBadge.getWidth() + 6) : 0.0f;
        jitter.removeFromRight(pillReserve);
        draw(g, TRANS("Jitter buffer"), jitter.removeFromLeft(jitter.getWidth() * 0.58f), 12.0f, textSecondary);
        draw(g, bufferText, jitter, 12.0f, isChatManualOverrideActive() ? latencyWarn : textPrimary,
             juce::Justification::centredRight);

        // Slider sits in the next 20 px row.
        area.removeFromTop(20.0f);
        area.removeFromTop(3.0f);

        auto rates = area.removeFromTop(12.0f);
        draw(g, sendText, rates.removeFromLeft(rates.getWidth() * 0.5f), 12.0f, textSecondary);
        draw(g, receiveText, rates, 12.0f, textSecondary, juce::Justification::centredRight);
        if (receiveCodecText.isEmpty()) {
            draw(g, codecText, area, 12.0f, textSecondary);
        } else {
            draw(g, codecText, area.removeFromTop(12.0f), 12.0f, textSecondary);
            draw(g, receiveCodecText, area, 12.0f, textSecondary);
        }
    }

    static bool available(float value) { return std::isfinite(value) && value > 0.0f; }

private:
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::group);
    }

    static juce::String modeLabel(SonobusAudioProcessor::AutoNetBufferMode mode)
    {
        using Processor = SonobusAudioProcessor;
        if (mode == Processor::AutoNetBufferModeOff)
            return TRANS("Fixed");
        if (mode == Processor::AutoNetBufferModeAutoIncreaseOnly)
            return TRANS("Auto Up");
        if (mode == Processor::AutoNetBufferModeInitAuto)
            return TRANS("Initial Auto");
        return TRANS("Auto");
    }

    void updateJitterControlPresentation()
    {
        using Processor = SonobusAudioProcessor;
        bufferMode = modeLabel(currentBufferMode);
        const bool isFixed = currentBufferMode == Processor::AutoNetBufferModeOff;
        const bool chatOverride = isChatManualOverrideActive();

        const juce::String pillText = chatOverride ? bufferMode + " \xC2\xB7 " + TRANS("Manual") : bufferMode;
        if (jitterModeBadge.getText() != pillText) {
            jitterModeBadge.setText(pillText, juce::dontSendNotification);
            resized();
        }
        jitterModeBadge.setManualOverrideState(chatOverride);
        jitterModeBadge.setTitle(TRANS("Jitter buffer mode") + ": " + bufferMode +
                                 (chatOverride ? " (" + TRANS("Manual override") + ")" : juce::String()));
        jitterModeBadge.setTooltip(
            chatOverride ? TRANS("Manual jitter buffer override is active in Chat mode. Room mode switches will not "
                                 "overwrite this peer's buffer.")
                         : TRANS("Click to choose jitter buffer mode (Auto, Auto Up, Initial Auto, or Fixed)."));

        jitterSlider.setTitle(TRANS("Manual jitter buffer"));
        jitterSlider.setTooltip(
            isFixed ? TRANS("Manual jitter buffer in milliseconds")
                    : TRANS("Drag to switch to Fixed mode and set manual jitter buffer in milliseconds"));

        const auto trackColour = chatOverride
                                     ? roomstyle::latencyWarn
                                     : (isFixed ? roomstyle::violetAccent : roomstyle::violetAccent.withAlpha(0.55f));
        const auto thumbColour =
            chatOverride ? roomstyle::latencyWarn : (isFixed ? juce::Colour(0xfff4f0ff) : roomstyle::textSecondary);
        jitterSlider.setColour(juce::Slider::trackColourId, trackColour);
        jitterSlider.setColour(juce::Slider::thumbColourId, thumbColour);
    }

    void showJitterModeMenu()
    {
        using Processor = SonobusAudioProcessor;
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Auto"), true, currentBufferMode == Processor::AutoNetBufferModeAutoFull);
        menu.addItem(2, TRANS("Auto Up"), true, currentBufferMode == Processor::AutoNetBufferModeAutoIncreaseOnly);
        menu.addItem(3, TRANS("Initial Auto"), true, currentBufferMode == Processor::AutoNetBufferModeInitAuto);
        menu.addItem(4, TRANS("Fixed"), true, currentBufferMode == Processor::AutoNetBufferModeOff);

        juce::Component::SafePointer<RoomPeerNetworkStats> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options()
                               .withTargetComponent(&jitterModeBadge)
                               .withMinimumWidth(juce::jmax(140, jitterModeBadge.getWidth())),
                           [safe](int result) {
                               if (!safe || result <= 0)
                                   return;
                               const auto mode = result == 2   ? Processor::AutoNetBufferModeAutoIncreaseOnly
                                                 : result == 3 ? Processor::AutoNetBufferModeInitAuto
                                                 : result == 4 ? Processor::AutoNetBufferModeOff
                                                               : Processor::AutoNetBufferModeAutoFull;
                               safe->selectJitterMode(mode);
                           });
    }

    void applyManualJitterBufferMs(float targetMs)
    {
        using Processor = SonobusAudioProcessor;
        if (currentBufferMode != Processor::AutoNetBufferModeOff) {
            currentBufferMode = Processor::AutoNetBufferModeOff;
            if (onJitterModeChanged)
                onJitterModeChanged(Processor::AutoNetBufferModeOff);
        }
        jitterMs = juce::jmax(minBufferMs, targetMs);
        bufferText = milliseconds(jitterMs);
        updateJitterControlPresentation();
        if (onJitterBufferMsChanged)
            onJitterBufferMsChanged(jitterMs);
        repaint();
    }

    static juce::String unavailable() { return juce::String::fromUTF8("\xE2\x80\x94"); }
    static juce::String formatOrDash(const juce::String& value) { return value.isEmpty() ? unavailable() : value; }
    static juce::String wholeMilliseconds(float value)
    {
        return available(value) ? juce::String(std::round(value), 1).dropLastCharacters(2) + " ms" : unavailable();
    }
    static juce::String milliseconds(float value)
    {
        if (!available(value))
            return unavailable();
        const auto text = juce::String(value, 1);
        return (text.endsWith(".0") ? text.dropLastCharacters(2) : text) + " ms";
    }
    static juce::String transfer(const juce::String& direction, std::optional<double> rate)
    {
        return direction + ": " + (rate ? juce::String(*rate, 1) + " kb/s" : unavailable());
    }

    static juce::Colour latencyColour(float ms)
    {
        if (!available(ms)) return roomstyle::textSecondary;
        if (ms <= 35.0f) return juce::Colour(0xff8bd3b2);
        if (ms <= 60.0f) return juce::Colour(0xffe7bc7e);
        return juce::Colour(0xffe998a6);
    }

    static void draw(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> bounds, float size,
                     juce::Colour colour, juce::Justification alignment = juce::Justification::centredLeft,
                     int style = juce::Font::plain)
    {
        g.setFont(roomstyle::roomFont(size, style));
        g.setColour(colour);
        g.drawFittedText(text, bounds.toNearestInt(), alignment, 1, 0.65f);
    }

    static void drawReading(juce::Graphics& g, juce::Rectangle<float> area, const juce::String& label,
                            const juce::String& value, juce::Colour colour)
    {
        draw(g, label, area.removeFromTop(11.0f), 12.0f, roomstyle::textSecondary);
        draw(g, value, area.removeFromTop(23.0f), 23.0f, colour, juce::Justification::centredLeft, juce::Font::bold);
        g.setColour(colour.withAlpha(0.35f));
        g.fillRect(area.removeFromTop(1.0f));
    }

    void paintChart(juce::Graphics& g, juce::Rectangle<float> area) const
    {
        g.setColour(roomstyle::violetAccent.withAlpha(0.12f));
        g.fillRoundedRectangle(area, 7.0f);
        auto plot = area.reduced(5.0f, 4.0f);
        g.setColour(roomstyle::violetAccent.withAlpha(0.20f));
        g.drawHorizontalLine(juce::roundToInt(plot.getCentreY()), plot.getX(), plot.getRight());

        constexpr auto count = sonoroom::PeerNetworkHistory::capacity;
        float maxMs = 75.0f;
        for (std::size_t i = 0; i < count; ++i)
            if (const auto sample = history.latencyAt(i))
                maxMs = juce::jmax(maxMs, *sample);

        std::optional<juce::Point<float>> previous;
        for (std::size_t i = 0; i < count; ++i) {
            if (const auto sample = history.latencyAt(i)) {
                const juce::Point<float> point(plot.getX() + plot.getWidth() * static_cast<float>(i) / (count - 1),
                                               plot.getBottom() - plot.getHeight() * *sample / maxMs);
                g.setColour(latencyColour(*sample));
                if (previous)
                    g.drawLine(juce::Line<float>(*previous, point), 1.5f);
                if (i == count - 1)
                    g.fillEllipse(point.x - 1.7f, point.y - 1.7f, 3.4f, 3.4f);
                previous = point;
            } else {
                previous.reset();
            }
        }
    }

    RoomPeerJitterModeBadge jitterModeBadge;
    juce::Slider jitterSlider;
    SonobusAudioProcessor::AutoNetBufferMode currentBufferMode = SonobusAudioProcessor::AutoNetBufferModeAutoFull;
    bool chatModeActive = false;
    bool isSyncingControls = false;
    float minBufferMs = 5.0f;

    juce::String status, incomingText, pingText, rttText, lossText, packetText, bufferText, bufferMode;
    juce::String sendText, receiveText, codecText, receiveCodecText;
    float incomingMs = 0.0f, jitterMs = 0.0f;
    sonoroom::PeerNetworkHistory history;
    sonoroom::PeerTransferRate sendRate, receiveRate;
};
