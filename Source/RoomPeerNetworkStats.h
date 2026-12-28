// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomPeerNetworkHistory.h"
#include "RoomPeerTransferRate.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

#include <cmath>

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
        const int textW = juce::jmax(juce::GlyphArrangement::getStringWidthInt(getFont(), getText().isNotEmpty() ? getText() : TRANS("Relayed")),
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

class RoomPeerNetworkStats : public juce::Component
{
public:
    static constexpr int height = 166;

    RoomPeerNetworkStats() { setInterceptsMouseClicks(false, false); }

    void setStatus(const juce::String& statusText)
    {
        status = statusText;
        reset();
        setTitle(status);
        repaint();
    }

    void reset()
    {
        sendRate = {};
        receiveRate = {};
        history = {};
    }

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
        const auto mode = processor.getRemotePeerAutoresizeBufferMode(index, initCompleted);
        bufferMode = TRANS("Auto");
        if (mode == Processor::AutoNetBufferModeOff)
            bufferMode = TRANS("Fixed");
        else if (mode == Processor::AutoNetBufferModeAutoIncreaseOnly)
            bufferMode = TRANS("Auto Up");
        else if (mode == Processor::AutoNetBufferModeInitAuto)
            bufferMode = TRANS("Initial Auto");
        jitterMs = bufferMs;
        bufferText = milliseconds(bufferMs);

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

        setTitle(TRANS("Estimated incoming audio latency") + ": " + incomingText + ", " + TRANS("Network ping (RTT)")
            + ": " + pingText + ", " + lossText + ", " + rttText + ", " + TRANS("Jitter buffer") + ": "
            + bufferText + " (" + bufferMode + "), " + packetText + ", " + sendText + ", " + receiveText + ", "
            + codecText + (receiveCodecText.isEmpty() ? juce::String() : ", " + receiveCodecText));
        repaint();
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

        paintChart(g, area.removeFromTop(29.0f));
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

        auto jitter = area.removeFromTop(15.0f);
        draw(g, TRANS("Jitter buffer"), jitter.removeFromLeft(jitter.getWidth() * 0.42f), 12.0f, textSecondary);
        draw(g, bufferText + "  " + bufferMode, jitter, 12.0f, textPrimary, juce::Justification::centredRight);
        auto bar = area.removeFromTop(4.0f);
        g.setColour(edge);
        g.fillRoundedRectangle(bar, 2.0f);
        if (available(jitterMs)) {
            g.setColour(violetAccent.withAlpha(0.8f));
            g.fillRoundedRectangle(bar.withWidth(juce::jmin(1.0f, jitterMs / 100.0f) * bar.getWidth()), 2.0f);
        }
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
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::staticText);
    }

    static juce::String unavailable() { return juce::String::fromUTF8("—"); }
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

    juce::String status, incomingText, pingText, rttText, lossText, packetText, bufferText, bufferMode;
    juce::String sendText, receiveText, codecText, receiveCodecText;
    float incomingMs = 0.0f, jitterMs = 0.0f;
    sonoroom::PeerNetworkHistory history;
    sonoroom::PeerTransferRate sendRate, receiveRate;
};
