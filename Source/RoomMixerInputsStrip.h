// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Studio One-style Inputs bay for the SonoRoom console mixer.
// Shown at the far left of the console for every active input channel.
// One narrow vertical channel strip per input, collapsible into a slim
// combined-activity rail and width-resizable with horizontal scroll fallback.

#include "RoomMixerInsertRack.h"

namespace roommixer
{

class LocalInputsStrip final : public juce::Component, private juce::Timer
{
public:
    static constexpr int channelWidth = 66;
    static constexpr int channelGap = 2;
    static constexpr int collapsedWidth = 0;
    static constexpr int minChannelWidth = 52;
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

        laneViewport.setViewedComponent(&laneContainer, false);
        laneViewport.setScrollBarsShown(false, true, false, false);
        laneViewport.setScrollBarThickness(6);
        laneViewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        addAndMakeVisible(laneViewport);

        syncCollapsedUi();
        startTimerHz(10);
        refreshNow();
        meterVBlank = juce::VBlankAttachment(this, [this](double timestampSec) {
            onVBlankMeters(timestampSec);
        });
    }

    ~LocalInputsStrip() override
    {
        meterVBlank = {};
        stopTimer();
    }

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

        auto body = getLocalBounds().withTrimmedTop(bands::insertHeader);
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

        if (collapsed)
            paintCollapsedRail(g);
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
    }

private:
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
        }

        std::function<void(int, bool)> onMuteRequested;
        std::function<void(int)> onSoloRequested;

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
            if (changed)
                repaint();
        }

        void resized() override
        {
            const int half = juce::jmax(20, (getWidth() - 7) / 2);
            solo.setBounds(2, 1, half, 24);
            mute.setBounds(2 + half + 2, 1, half, 24);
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
        double holdSec = 0.0;
        StudioButton solo { "S", console::amberSolo };
        StudioButton mute { "M", console::redMute };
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

    void requestMuteChange(int channel, bool newMuted)
    {
        const int count = juce::jmax(1, (int) channels.size());
        auto before = captureMuteMask(&processor, count);
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        proc->setInputChannelMuted(channel, newMuted);
        auto after = captureMuteMask(proc, count);
        if (before == after) {
            refreshAfterUndo();
            return;
        }
        roomundo::performScalarChange(proc->getUndoManager(), TRANS("Mute Input"),
            [proc, after, safe] {
                applyMuteMask(proc, after);
                if (safe)
                    safe->refreshAfterUndo();
            },
            [proc, before, safe] {
                applyMuteMask(proc, before);
                if (safe)
                    safe->refreshAfterUndo();
            });
    }

    void requestSoloChange(int channel)
    {
        const int count = juce::jmax(1, (int) channels.size());
        auto before = captureMuteMask(&processor, count);
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        proc->toggleInputChannelOnly(channel);
        auto after = captureMuteMask(proc, count);
        if (before == after) {
            refreshAfterUndo();
            return;
        }
        roomundo::performScalarChange(proc->getUndoManager(), TRANS("Solo Input"),
            [proc, after, safe] {
                applyMuteMask(proc, after);
                if (safe)
                    safe->refreshAfterUndo();
            },
            [proc, before, safe] {
                applyMuteMask(proc, before);
                if (safe)
                    safe->refreshAfterUndo();
            });
    }

    void requestUnmuteAll()
    {
        const int count = juce::jmax(1, (int) channels.size());
        auto before = captureMuteMask(&processor, count);
        auto* proc = &processor;
        auto safe = juce::Component::SafePointer<LocalInputsStrip>(this);
        proc->unmuteAllInputChannels();
        auto after = captureMuteMask(proc, count);
        if (before == after) {
            refreshAfterUndo();
            return;
        }
        roomundo::performScalarChange(proc->getUndoManager(), TRANS("Unmute All Inputs"),
            [proc, after, safe] {
                applyMuteMask(proc, after);
                if (safe)
                    safe->refreshAfterUndo();
            },
            [proc, before, safe] {
                applyMuteMask(proc, before);
                if (safe)
                    safe->refreshAfterUndo();
            });
    }

    void syncCollapsedUi()
    {
        headerLabel.setVisible(!collapsed);
        muteSend.setVisible(!collapsed);
        allOn.setVisible(!collapsed);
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
    }

    void updateCombinedLevel(double dtSec = (1.0 / 30.0))
    {
        const int numInputs = processor.getMixerInputChannelCount();
        float peak = 0.0f;
        for (int ch = 0; ch < numInputs; ++ch)
            peak = juce::jmax(peak, processor.getInputMeterSource().getMaxLevel(ch));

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

    void onVBlankMeters(double timestampSec)
    {
        if (!isShowing()) {
            lastVBlankSec = -1.0;
            return;
        }
        const double dtSec = (lastVBlankSec >= 0.0 && timestampSec > lastVBlankSec)
            ? juce::jlimit(0.001, 0.1, timestampSec - lastVBlankSec)
            : (1.0 / 60.0);
        lastVBlankSec = timestampSec;
        for (int ch = 0; ch < (int) channels.size(); ++ch)
            channels[(size_t) ch]->pushLevel(processor.getInputMeterSource().getMaxLevel(ch), dtSec);
        updateCombinedLevel(dtSec);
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
        } else if (++nameRefreshTick >= 5) {
            nameRefreshTick = 0;
            inputNames = getInputChannelNamesFn ? getInputChannelNamesFn() : juce::StringArray {};
            refreshLabels();
        }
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
    bool collapsed = false;
    float combinedLevel = 0.0f;
    float combinedHoldLevel = 0.0f;
    double combinedHoldSec = 0.0;
    double lastVBlankSec = -1.0;
    juce::Label headerLabel;
    StudioButton muteSend { "M", console::redMute };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteSendAttach;
    StudioButton allOn { "All On", console::blue };
    CollapseButton collapseButton;
    juce::Component laneContainer;
    juce::Viewport laneViewport;
    juce::VBlankAttachment meterVBlank;
};

} // namespace roommixer
