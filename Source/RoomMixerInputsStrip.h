// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Studio One-style Inputs bay for the SonoRoom console mixer.
// Shown at the far left of the peer bay only when more than one input
// channel is active. One narrow vertical channel strip per input.

#include "RoomMixerInsertRack.h"

namespace roommixer
{

class LocalInputsStrip final : public juce::Component, private juce::Timer
{
public:
    static constexpr int channelWidth = 66;
    static constexpr int channelGap = 2;
    static constexpr juce::uint32 accentArgb = 0xff38bdf8;

    explicit LocalInputsStrip(SonobusAudioProcessor& p,
                              std::function<juce::StringArray()> getInputChannelNamesFnIn = {})
        : processor(p),
          getInputChannelNamesFn(std::move(getInputChannelNamesFnIn))
    {
        headerLabel.setText(TRANS("Inputs"), juce::dontSendNotification);
        headerLabel.setFont(console::stripFont(9.5f, juce::Font::bold));
        headerLabel.setColour(juce::Label::textColourId, console::textBright.withAlpha(0.90f));
        headerLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(headerLabel);

        muteSend.setButtonText("M");
        muteSend.setTooltip(TRANS("Main Send Mute"));
        muteSendAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMainSendMute, muteSend);
        addAndMakeVisible(muteSend);

        allOn.setButtonText(TRANS("All On"));
        allOn.setClickingTogglesState(false);
        allOn.setTooltip(TRANS("Unmute all inputs"));
        allOn.onClick = [this] {
            processor.unmuteAllInputChannels();
            refreshStateOnly();
        };
        addAndMakeVisible(allOn);

        startTimerHz(30);
        refreshNow();
    }

    ~LocalInputsStrip() override
    {
        stopTimer();
    }

    int getPreferredWidth() const
    {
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
        for (auto& channel : channels)
            channel->refreshLocalizedText();
        inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
        refreshLabels();
        refreshStateOnly();
        repaint();
    }

    void resized() override
    {
        auto header = getLocalBounds().withHeight(bands::insertHeader);
        auto btns = header.reduced(4, 3);
        allOn.setBounds(btns.removeFromRight(44));
        btns.removeFromRight(2);
        muteSend.setBounds(btns.removeFromRight(18));
        const int labelRight = juce::jmax(6, muteSend.getX() - 2);
        headerLabel.setBounds(6, 0, labelRight - 6, bands::insertHeader);

        const int stripH = juce::jmax(0, getHeight() - bands::insertHeader);
        for (int i = 0; i < (int) channels.size(); ++i)
            channels[(size_t) i]->setBounds(1 + i * (channelWidth + channelGap),
                                            bands::insertHeader, channelWidth, stripH);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::border);
        g.setColour(console::sectionHeader);
        g.fillRect(1, 1, getWidth() - 2, bands::insertHeader - 2);
        g.setColour(console::border);
        g.fillRect(1, bands::insertHeader - 1, getWidth() - 2, 1);
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
    }

private:
    class InputChannelStrip final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        InputChannelStrip(SonobusAudioProcessor& p, int ch) : processor(p), channel(ch)
        {
            solo.setButtonText("S");
            solo.setClickingTogglesState(false);
            solo.setTooltip(TRANS("Solo this input (mute others)"));
            solo.onClick = [this] {
                processor.toggleInputChannelOnly(channel);
                syncFromProcessor();
                if (onStateChanged)
                    onStateChanged();
            };
            addAndMakeVisible(solo);

            mute.setButtonText("M");
            mute.setClickingTogglesState(false);
            mute.setTooltip(TRANS("Mute this input"));
            mute.onClick = [this] {
                processor.setInputChannelMuted(channel, !processor.isInputChannelMuted(channel));
                syncFromProcessor();
                if (onStateChanged)
                    onStateChanged();
            };
            addAndMakeVisible(mute);
        }

        void refreshLocalizedText()
        {
            solo.setTooltip(TRANS("Solo this input (mute others)"));
            mute.setTooltip(TRANS("Mute this input"));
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

        void pushLevel(float peak)
        {
            const float decayed = level * 0.86f - 0.004f;
            float next = juce::jmax(peak, decayed);
            if (next < 0.001f)
                next = 0.0f;

            bool changed = false;
            if (std::abs(next - level) > 0.0005f) {
                level = next;
                changed = true;
            }
            // latched peak hold for the dB box
            if (peak > peakHold) {
                peakHold = peak;
                changed = true;
            }
            // decaying floating peak-hold line for the meter
            if (level >= holdLevel) {
                if (std::abs(level - holdLevel) > 0.0005f) {
                    holdLevel = level;
                    changed = true;
                }
                holdTicks = 30;
            } else if (holdTicks > 0) {
                --holdTicks;
            } else {
                const float nextHold = juce::jmax(0.0f, holdLevel * 0.94f - 0.003f);
                if (std::abs(nextHold - holdLevel) > 0.0005f) {
                    holdLevel = nextHold;
                    changed = true;
                }
            }
            if (changed)
                repaint();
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
            if (changed)
                repaint();
        }

        void resized() override
        {
            const int half = juce::jmax(0, (getWidth() - 8) / 2);
            solo.setBounds(3, 3, half, 20);
            mute.setBounds(3 + half + 2, 3, half, 20);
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

            // 5. tall vertical Studio One segmented peak meter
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

        juce::Rectangle<int> meterRect() const
        {
            const int footerY = getHeight() - bands::footer;
            const int top = 70;
            return juce::Rectangle<int>(2, top, juce::jmax(0, getWidth() - 4),
                                        juce::jmax(0, footerY - top - 2));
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

            const int scaleW = 18;
            const int ledX = area.getX() + scaleW;
            const int ledW = juce::jmax(0, area.getRight() - ledX - 3);

            const float levelDb = level > 0.0f ? juce::Decibels::gainToDecibels(level, -60.0f) : -60.0f;
            const float litFraction = dbToMeterFraction(levelDb);

            // left scale labels (top-down, skipping labels that would collide)
            static const float scaleDbs[] = { 0.0f, -3.0f, -6.0f, -9.0f, -12.0f, -24.0f, -36.0f, -48.0f, -60.0f };
            g.setFont(console::stripFont(8.0f));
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
                const juce::String txt = db == 0.0f ? "0" : juce::String((int) db);
                g.drawFittedText(txt, juce::Rectangle<int>(area.getX() + 1, (int) (y - 5.0f), scaleW - 2, 10),
                                 juce::Justification::centred, 1);
            }

            // right segmented LED ladder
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

                // floating peak-hold line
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
        int holdTicks = 0;
        StudioButton solo { "S", console::amberSolo };
        StudioButton mute { "M", console::redMute };
    };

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
        channels.clear();
        removeAllChildren();
        addAndMakeVisible(headerLabel);
        addAndMakeVisible(muteSend);
        addAndMakeVisible(allOn);
        channels.reserve((size_t) juce::jmax(0, numInputs));
        for (int ch = 0; ch < numInputs; ++ch) {
            auto strip = std::make_unique<InputChannelStrip>(processor, ch);
            strip->onStateChanged = [this] { refreshStateOnly(); };
            addAndMakeVisible(*strip);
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
        for (auto& channel : channels)
            channel->syncFromProcessor();
        allOn.setEnabled(processor.hasAnyInputChannelMuted());
    }

    void refreshNow()
    {
        const int numInputs = processor.getMixerInputChannelCount();
        if (numInputs != rowCount) {
            rowCount = numInputs;
            lastNumInputs = juce::jmax(1, numInputs);
            rebuildChannels(numInputs);
            resized();
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
            refreshLabels();
            nameRefreshTick = 0;
        } else if (++nameRefreshTick >= 15) {
            nameRefreshTick = 0;
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
            refreshLabels();
        }
        for (int ch = 0; ch < (int) channels.size(); ++ch)
            channels[(size_t) ch]->pushLevel(processor.getInputMeterSource().getMaxLevel(ch));
        refreshStateOnly();
    }

    void timerCallback() override
    {
        if (!isShowing())
            return;
        refreshNow();
    }

    SonobusAudioProcessor& processor;
    std::function<juce::StringArray()> getInputChannelNamesFn;
    juce::StringArray inputNames;
    std::vector<std::unique_ptr<InputChannelStrip>> channels;
    int rowCount = -1;
    int lastNumInputs = 2;
    int nameRefreshTick = 0;
    juce::Label headerLabel;
    StudioButton muteSend { "M", console::redMute };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteSendAttach;
    StudioButton allOn { "All On", console::blue };
};

} // namespace roommixer
