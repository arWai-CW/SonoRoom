// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include "RoomPeerTransferRate.h"
#include "RoomStyle.h"
#include "SonobusPluginProcessor.h"

#include <array>
#include <cmath>

class RoomPeerNetworkStats : public juce::Component
{
public:
    static constexpr int rowHeight = 17;
    static constexpr int height = rowHeight * 8;

    RoomPeerNetworkStats()
    {
        setInterceptsMouseClicks(false, false);
        for (auto& row : rows) {
            row.setFont(roomstyle::roomFont(14.0f));
            row.setColour(juce::Label::textColourId, roomstyle::textSecondary);
            row.setBorderSize(juce::BorderSize<int>());
            row.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(row);
        }
        rows[1].setFont(roomstyle::roomFont(14.0f, juce::Font::bold));
        rows[1].setColour(juce::Label::textColourId, roomstyle::textPrimary);
    }

    void setStatus(const juce::String& status)
    {
        setRow(0, status);
        for (std::size_t i = 1; i < rows.size(); ++i)
            setRow(i, {});
        resetRates();
    }

    void resetRates()
    {
        sendRate = {};
        receiveRate = {};
    }

    void update(SonobusAudioProcessor& processor, int index,
                const SonobusAudioProcessor::LatencyInfo& latency, float bufferMs)
    {
        using Processor = SonobusAudioProcessor;
        using juce::String;

        const bool havePing = available(latency.pingMs);
        bool initCompleted = false;
        const auto bufferMode = processor.getRemotePeerAutoresizeBufferMode(index, initCompleted);
        String mode = TRANS("Auto");
        if (bufferMode == Processor::AutoNetBufferModeOff)
            mode = TRANS("Fixed");
        else if (bufferMode == Processor::AutoNetBufferModeAutoIncreaseOnly)
            mode = TRANS("Auto+");
        else if (bufferMode == Processor::AutoNetBufferModeInitAuto)
            mode = TRANS("Initial Auto");

        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        const auto sent = sendRate.sample(processor.getRemotePeerBytesSent(index), nowMs);
        const auto received = receiveRate.sample(processor.getRemotePeerBytesReceived(index), nowMs);
        const auto sendFormat = processor.getAudioCodeFormatName(processor.getRemotePeerAudioCodecFormat(index));
        Processor::AudioCodecFormatInfo receiveFormat;
        processor.getRemotePeerReceiveAudioCodecFormat(index, receiveFormat);

        setRow(0, processor.getRemotePeerRelayed(index) ? TRANS("Relayed") : TRANS("Direct"));
        setRow(1, TRANS("Est. Incoming:") + " " + milliseconds(latency.incomingMs, havePing));
        setRow(2, (latency.estimated ? TRANS("Est. audio RTT") : TRANS("Audio RTT"))
                  + ": " + milliseconds(latency.totalRoundtripMs, havePing || latency.isreal));
        setRow(3, TRANS("Network ping (RTT)") + ": " + milliseconds(latency.pingMs, havePing));
        setRow(4, TRANS("Jitter Buffer") + ": " + milliseconds(bufferMs) + " (" + mode + ")");
        setRow(5, TRANS("Dropped") + ": " + String(processor.getRemotePeerPacketsDropped(index))
                  + "  /  " + TRANS("Resent") + ": " + String(processor.getRemotePeerPacketsResent(index)));
        setRow(6, transfer(TRANS("Send"), sent, sendFormat));
        setRow(7, transfer(TRANS("Receive"), received, receiveFormat.name));
    }

    void resized() override
    {
        auto area = getLocalBounds();
        for (auto& row : rows)
            row.setBounds(area.removeFromTop(rowHeight));
    }

    static bool available(float value)
    {
        return std::isfinite(value) && value > 0.0f;
    }

private:
    static juce::String milliseconds(float value, bool ready = true)
    {
        return ready && available(value) ? juce::String(value, 1) + " ms" : juce::String::fromUTF8("—");
    }

    static juce::String transfer(const juce::String& direction, std::optional<double> rate, const juce::String& format)
    {
        const auto value = rate ? juce::String(*rate, 1) + " kb/s" : juce::String::fromUTF8("—");
        return direction + ": " + value + (format.isNotEmpty() ? " | " + format : juce::String());
    }

    void setRow(std::size_t index, const juce::String& text)
    {
        rows[index].setText(text, juce::dontSendNotification);
    }

    std::array<juce::Label, 8> rows;
    sonoroom::PeerTransferRate sendRate, receiveRate;
};
