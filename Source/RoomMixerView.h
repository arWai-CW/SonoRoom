#pragma once

// Studio One style console mixer for the SonoRoom room surface.
// Peer, Metronome, Shared Reverb and Master channels share one identical
// vertical strip chrome so every horizontal band lines up across the console.

#include "Metronome.h"
#include "RoomInsertHelpers.h"
#include "RoomPeerReceiveView.h"
#include "SonobusPluginProcessor.h"
#include <cstdint>

namespace roommixer
{
// ---------------------------------------------------------------------------
// Studio One dark console palette
// ---------------------------------------------------------------------------
namespace console
{
const juce::Colour bg(0xff1c1e22);          // console background
const juce::Colour stripSurface(0xff26292f); // channel strip surface
const juce::Colour well(0xff1d1f24);        // recessed inserts / sends wells
const juce::Colour sectionHeader(0xff2b2f36); // rack section headers
const juce::Colour border(0xff141619);      // crisp 1px borders
const juce::Colour blue(0xff3ea6ff);        // Studio One blue (power/pan/send)
const juce::Colour redMute(0xffb43238);
const juce::Colour amberSolo(0xffd9a426);
const juce::Colour textBright(0xffd6dae2);
const juce::Colour textDim(0xff8b919c);
const juce::Colour textFaint(0xff5a606b);
const juce::Colour plateText(0xff14161a);

inline juce::Font stripFont(float height, int style = juce::Font::plain)
{
    return roomstyle::roomFont(height, style);
}
} // namespace console

// ---------------------------------------------------------------------------
// Band heights shared by every strip so all dividers align across the console
// ---------------------------------------------------------------------------
namespace bands
{
constexpr int insertHeader = 22;
constexpr int insertWell = 164;
constexpr int insertWellMin = 76;
constexpr int insertsTotal = insertHeader + insertWell; // 186
constexpr int sendsHeader = 20;
constexpr int sendsWell = 60;
constexpr int sendsTotal = sendsHeader + sendsWell; // 80
constexpr int colorBar = 3;
constexpr int panSection = 58;
constexpr int buttonsSection = 46;
constexpr int footer = 40;
constexpr int faderMin = 170;
constexpr int fixedHeight = insertsTotal + sendsTotal + colorBar + panSection + buttonsSection + footer;
constexpr int stripMinHeight = fixedHeight + faderMin;
constexpr int embeddedMinHeight = fixedHeight - insertWell + insertWellMin + 100;
} // namespace bands

// ---------------------------------------------------------------------------
// PowerIcon: vector drawn power glyph, Studio One blue when engaged.
// A real juce::Button so it can be used with ButtonAttachment.
// ---------------------------------------------------------------------------
class PowerIcon final : public juce::Button
{
public:
    PowerIcon() : juce::Button("power")
    {
        setClickingTogglesState(true);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        const bool on = getToggleState();
        auto area = getLocalBounds().toFloat().reduced(2.0f);
        const float side = juce::jmin(area.getWidth(), area.getHeight());
        area = area.withSizeKeepingCentre(side, side);
        auto colour = !isEnabled() ? console::textFaint
                      : on ? console::blue
                           : console::textDim;
        if ((hovered || pressed) && isEnabled() && !on)
            colour = colour.brighter(0.35f);
        const float thickness = juce::jmax(1.4f, side * 0.11f);
        const float cx = area.getCentreX();
        const float cy = area.getCentreY() + side * 0.06f;
        const float radius = side * 0.36f;
        juce::Path arc;
        // open arc with a gap at the top where the stem passes through
        arc.addCentredArc(cx, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.28f,
                          juce::MathConstants<float>::pi * 1.72f, true);
        g.setColour(colour);
        g.strokePath(arc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine(cx, area.getY(), cx, cy + radius * 0.15f, thickness);
    }
};

// ---------------------------------------------------------------------------
// PresetIcon: compact 3-line preset menu icon button matching PowerIcon chrome.
// ---------------------------------------------------------------------------
class PresetIcon final : public juce::Button
{
public:
    PresetIcon() : juce::Button("presets") {}

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        if (pressed) {
            g.setColour(juce::Colour(0x28ffffff));
            g.fillRoundedRectangle(bounds, 2.5f);
        } else if (hovered) {
            g.setColour(juce::Colour(0x18ffffff));
            g.fillRoundedRectangle(bounds, 2.5f);
        }
        auto colour = !isEnabled() ? console::textFaint
                      : (hovered || pressed) ? console::textBright
                                             : console::textDim;
        g.setColour(colour);
        auto area = getLocalBounds().toFloat().reduced(2.0f, 3.0f);
        const float x = area.getX() + 1.0f;
        const float w = juce::jmax(4.0f, area.getWidth() - 2.0f);
        const float h = 1.4f;
        const float yTop = area.getY() + 1.0f;
        const float yBot = area.getBottom() - h - 1.0f;
        const float yMid = (yTop + yBot) * 0.5f;
        g.fillRoundedRectangle(x, yTop, w, h, 0.7f);
        g.fillRoundedRectangle(x, yMid, w, h, 0.7f);
        g.fillRoundedRectangle(x, yBot, w * 0.65f, h, 0.7f);
    }
};

// ---------------------------------------------------------------------------
// StudioButton: compact rectangular Studio One console button.
// ---------------------------------------------------------------------------
class StudioButton final : public juce::Button
{
public:
    explicit StudioButton(const juce::String& label, juce::Colour activeColour = console::blue)
        : juce::Button(label), active(activeColour)
    {
        setClickingTogglesState(true);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        const bool on = getToggleState();
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        juce::Colour fill = console::sectionHeader;
        if (on)
            fill = active;
        if (!isEnabled())
            fill = fill.withMultipliedAlpha(0.45f);
        else if (pressed)
            fill = fill.darker(0.15f);
        else if (hovered)
            fill = fill.brighter(0.08f);
        g.setColour(fill);
        g.fillRect(bounds);
        g.setColour(on ? fill.darker(0.45f) : console::border);
        g.drawRect(bounds, 1.0f);
        // top highlight for a slight machined look
        g.setColour(juce::Colour(0x16ffffff));
        g.drawLine(bounds.getX() + 1.0f, bounds.getY() + 1.0f, bounds.getRight() - 1.0f, bounds.getY() + 1.0f, 1.0f);
        g.setColour(!isEnabled() ? console::textFaint : on ? console::plateText : console::textBright);
        g.setFont(console::stripFont(juce::jmin(11.0f, bounds.getHeight() * 0.58f), juce::Font::bold));
        g.drawFittedText(getButtonText(), bounds.toNearestInt().reduced(2, 0), juce::Justification::centred, 1);
    }

private:
    juce::Colour active;
};

// ---------------------------------------------------------------------------
// PanBar: horizontal center-origin pan control. Drag to pan, double-click
// resets to centre. Painted flat with the Studio One blue fill.
// ---------------------------------------------------------------------------
class PanBar final : public juce::Slider
{
public:
    PanBar() : juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox)
    {
        setRange(-1.0, 1.0, 0.01);
        setDoubleClickReturnValue(true, 0.0);
        setValue(0.0, juce::dontSendNotification);
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f, 0.5f);
        const float midY = bounds.getCentreY();
        const float trackH = juce::jmin(10.0f, bounds.getHeight() - 2.0f);
        auto track = juce::Rectangle<float>(bounds.getX(), midY - trackH * 0.5f, bounds.getWidth(), trackH);
        g.setColour(console::border);
        g.fillRect(track);
        g.setColour(console::well);
        g.fillRect(track.reduced(1.0f));
        const float cx = track.getCentreX();
        // centre line
        g.setColour(console::textFaint);
        g.drawLine(cx, track.getY() - 2.0f, cx, track.getBottom() + 2.0f, 1.0f);
        if (!isEnabled())
            return;
        const double proportion = valueToProportionOfLength(getValue());
        const float pos = (float)(bounds.getX() + proportion * bounds.getWidth());
        auto fill = juce::Rectangle<float>(juce::jmin(cx, pos), track.getY() + 1.0f,
                                           std::abs(pos - cx), track.getHeight() - 2.0f);
        if (fill.getWidth() > 0.5f) {
            g.setColour(console::blue);
            g.fillRect(fill);
        }
        // handle
        g.setColour(console::textBright);
        g.fillRect(pos - 1.5f, track.getY() - 1.0f, 3.0f, track.getHeight() + 2.0f);
    }
};

// ---------------------------------------------------------------------------
// StudioFader: vertical console fader with custom painted groove, metallic
// silver cap with a dark centre notch, and dB scale ticks on the left.
// Double-click returns to the configured reset value.
// ---------------------------------------------------------------------------
class StudioFader final : public juce::Slider
{
public:
    StudioFader() : juce::Slider(juce::Slider::LinearVertical, juce::Slider::NoTextBox)
    {
        setMouseDragSensitivity(180);
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalBounds().toFloat();
        const float cx = area.getCentreX();
        const float top = area.getY() + capHeight * 0.5f;
        const float bottom = area.getBottom() - capHeight * 0.5f;

        // groove
        g.setColour(console::border);
        g.fillRect(cx - 3.0f, top - 4.0f, 6.0f, bottom - top + 8.0f);
        g.setColour(console::well.darker(0.4f));
        g.fillRect(cx - 2.0f, top - 3.0f, 4.0f, bottom - top + 6.0f);
        g.setColour(juce::Colour(0x10ffffff));
        g.fillRect(cx + 0.5f, top - 3.0f, 1.0f, bottom - top + 6.0f);

        // dB scale ticks on the left of the groove
        g.setFont(console::stripFont(8.0f));
        static const float ticks[] = { 6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -36.0f, -48.0f };
        float lastDrawnLabelY = std::numeric_limits<float>::lowest();
        for (const float db : ticks) {
            const double gain = juce::Decibels::decibelsToGain<double>((double)db);
            if (gain < getMinimum() - 1e-6 || gain > getMaximum() + 1e-6)
                continue;
            const float y = positionForValue(gain, top, bottom);
            g.setColour(console::textFaint);
            g.drawLine(cx - 6.0f, y, cx - 3.5f, y, 1.0f);
            if ((int)db % 12 == 0 || db == 6.0f || db == 0.0f) {
                // never let labels collide vertically on any range or height
                if (y - lastDrawnLabelY < 10.0f)
                    continue;
                lastDrawnLabelY = y;
                g.setColour(console::textDim);
                const juce::String label = db > 0.0f ? "+" + juce::String((int)db) : juce::String((int)db);
                g.drawText(label, juce::Rectangle<float>(2.0f, y - 4.5f, cx - 9.0f, 9.0f),
                           juce::Justification::centredRight, false);
            }
        }

        // metallic silver-gray rectangular cap with dark centre notch
        const double proportion = valueToProportionOfLength(getValue());
        const float pos = bottom - (float)proportion * (bottom - top);
        const float capW = juce::jmin(capWidth, area.getWidth() - 4.0f);
        auto cap = juce::Rectangle<float>(cx - capW * 0.5f, pos - capHeight * 0.5f, capW, capHeight);
        juce::ColourGradient metal(juce::Colour(0xffe8eaee), cap.getX(), cap.getY(),
                                   juce::Colour(0xff9095a0), cap.getX(), cap.getBottom(), false);
        metal.addColour(0.42, juce::Colour(0xfff4f6fa));
        metal.addColour(0.55, juce::Colour(0xffc9ccd4));
        g.setGradientFill(metal);
        g.fillRect(cap);
        g.setColour(console::border);
        g.drawRect(cap, 1.0f);
        if (!isEnabled())
            g.fillAll(juce::Colour(0x661c1e22));
        // dark centre notch line
        g.setColour(juce::Colour(0xff2a2d33));
        g.fillRect(cap.getX() + 2.0f, pos - 1.0f, cap.getWidth() - 4.0f, 2.0f);
        g.setColour(juce::Colour(0x40ffffff));
        g.fillRect(cap.getX() + 2.0f, pos + 1.0f, cap.getWidth() - 4.0f, 1.0f);
    }

    float positionForValue(double value, float top, float bottom) const
    {
        auto* self = const_cast<StudioFader*>(this);
        const double proportion = self->valueToProportionOfLength(value);
        return bottom - (float)proportion * (bottom - top);
    }

    static constexpr float capHeight = 16.0f;
    static constexpr float capWidth = 34.0f;
};

// ---------------------------------------------------------------------------
// PeakMeter: vertical 1- or 2-channel peak meter with smooth decay.
// Reads either a raw peak float fed by the owner or a foleys::LevelMeterSource.
// ---------------------------------------------------------------------------
class PeakMeter final : public juce::Component, private juce::Timer
{
public:
    PeakMeter() { startTimerHz(30); }

    void setMeterSource(foleys::LevelMeterSource* newSource, int numChannels)
    {
        const int newChannels = juce::jlimit(1, 2, numChannels);
        source = newSource;
        if (newChannels != channels) {
            channels = newChannels;
            if (channels == 1) {
                level[1] = 0.0f;
                hold[1] = 0.0f;
                rawPeakR = 0.0f;
            }
            repaint();
        }
    }

    void setRawPeakMode() { setRawPeakMode(1); }
    void setRawPeakMode(int numChannels)
    {
        const int newChannels = juce::jlimit(1, 2, numChannels);
        source = nullptr;
        if (newChannels != channels) {
            channels = newChannels;
            if (channels == 1) {
                level[1] = 0.0f;
                hold[1] = 0.0f;
                rawPeakR = 0.0f;
            }
            repaint();
        }
    }
    void pushRawPeak(float peak) { rawPeak = juce::jmax(rawPeak, peak); }
    void pushRawPeak(float left, float right)
    {
        rawPeak = juce::jmax(rawPeak, left);
        rawPeakR = juce::jmax(rawPeakR, right);
    }

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(console::border);
        g.fillRect(bounds);
        auto inner = bounds.reduced(1.0f);
        g.setColour(juce::Colour(0xff101114));
        g.fillRect(inner);

        constexpr float labelHeight = 11.0f;
        const bool showLabels = inner.getHeight() > labelHeight + 8.0f;
        auto barArea = showLabels ? inner.withTrimmedBottom(labelHeight) : inner;
        auto labelArea = showLabels ? inner.withTop(barArea.getBottom()) : juce::Rectangle<float>();

        if (channels == 2) {
            constexpr float gap = 2.0f;
            const float laneW = juce::jmax(1.0f, (barArea.getWidth() - gap) * 0.5f);
            auto laneL = barArea.withWidth(laneW);
            auto laneR = barArea.withLeft(laneL.getRight() + gap);
            drawChannel(g, laneL, 0);
            drawChannel(g, laneR, 1);
            // crisp center divider between L and R lanes
            g.setColour(console::border);
            g.fillRect(laneL.getRight(), barArea.getY(), laneR.getX() - laneL.getRight(), barArea.getHeight());
            if (showLabels) {
                g.setColour(console::blue.brighter(0.25f));
                g.setFont(console::stripFont(8.5f, juce::Font::bold));
                auto lblL = labelArea.withWidth(laneL.getWidth()).withX(laneL.getX()).toNearestInt();
                auto lblR = labelArea.withWidth(laneR.getWidth()).withX(laneR.getX()).toNearestInt();
                g.drawFittedText("L", lblL, juce::Justification::centred, 1);
                g.drawFittedText("R", lblR, juce::Justification::centred, 1);
            }
        } else {
            drawChannel(g, barArea, 0);
            if (showLabels) {
                g.setColour(console::textDim);
                g.setFont(console::stripFont(8.5f, juce::Font::bold));
                g.drawFittedText("M", labelArea.toNearestInt(), juce::Justification::centred, 1);
            }
        }
    }

private:
    static float fractionForDb(float db)
    {
        return juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 66.0f); // +6 .. -60 dB window
    }

    void drawChannel(juce::Graphics& g, juce::Rectangle<float> lane, int ch)
    {
        const float db = juce::Decibels::gainToDecibels(level[ch], -60.0f);
        const float frac = fractionForDb(db);
        if (frac > 0.001f) {
            const float h = lane.getHeight() * frac;
            auto fill = lane.withTop(lane.getBottom() - h);
            juce::ColourGradient grad(juce::Colour(0xffe04a42), lane.getX(), lane.getY(),
                                      juce::Colour(0xff3fbf6f), lane.getX(), lane.getBottom(), false);
            // -12 dB sits 18/66 of the window below +6, i.e. 18/66 from the top
            grad.addColour(juce::jlimit(0.0, 1.0, 18.0 / 66.0), juce::Colour(0xffe0a53e));
            g.setGradientFill(grad);
            g.fillRect(fill);
        }
        // peak hold line
        const float peakDb = juce::Decibels::gainToDecibels(hold[ch], -60.0f);
        const float peakFrac = fractionForDb(peakDb);
        if (peakFrac > 0.001f) {
            const float y = lane.getBottom() - lane.getHeight() * peakFrac;
            g.setColour(peakDb >= 0.0f ? juce::Colour(0xffff6a60) : console::textBright.withAlpha(0.85f));
            g.fillRect(lane.getX(), y - 0.5f, lane.getWidth(), 1.5f);
        }
    }

    void timerCallback() override
    {
        bool changed = false;
        for (int ch = 0; ch < 2; ++ch) {
            float target = 0.0f;
            if (source && ch < channels)
                target = juce::jmax(source->getMaxLevel(ch), source->getRMSLevel(ch));
            else if (!source) {
                if (ch == 0) {
                    target = rawPeak;
                    rawPeak = 0.0f;
                } else if (ch < channels) {
                    target = rawPeakR;
                    rawPeakR = 0.0f;
                }
            }
            // instant attack, smooth decay ~30 dB/s
            const float decay = 0.030f; // gain units per frame floor, plus proportional falloff
            float next = target >= level[ch] ? target : juce::jmax(target, level[ch] * 0.90f - decay * 0.1f);
            if (std::abs(next - level[ch]) > 0.0004f) {
                level[ch] = next;
                changed = true;
            }
            float nextHold = target >= hold[ch] ? target : juce::jmax(level[ch], hold[ch] * 0.985f);
            if (std::abs(nextHold - hold[ch]) > 0.0004f) {
                hold[ch] = nextHold;
                changed = true;
            }
        }
        if (changed && isShowing())
            repaint();
    }

    foleys::LevelMeterSource* source = nullptr;
    int channels = 1;
    float level[2] = { 0.0f, 0.0f };
    float hold[2] = { 0.0f, 0.0f };
    float rawPeak = 0.0f;
    float rawPeakR = 0.0f;
};

// ---------------------------------------------------------------------------
// ValuePlate: small recessed readout (dB / pan / status text).
// ---------------------------------------------------------------------------
class ValuePlate final : public juce::Component, public juce::SettableTooltipClient
{
public:
    std::function<void()> onDoubleClick;
    void setText(const juce::String& text) { if (text != content) { content = text; repaint(); } }
    void mouseDoubleClick(const juce::MouseEvent&) override { if (onDoubleClick) onDoubleClick(); }
    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(console::border);
        g.fillRect(bounds);
        g.setColour(console::well);
        g.fillRect(bounds.reduced(1.0f));
        g.setColour(console::textBright);
        g.setFont(console::stripFont(10.0f));
        g.drawFittedText(content, bounds.toNearestInt().reduced(3, 0), juce::Justification::centred, 1);
    }

private:
    juce::String content;
};

// ---------------------------------------------------------------------------
// ChannelModeBadge: Studio One-style vector pill badge showing Mono (○ MONO),
// Stereo (○○ ST), or Multichannel (○○ NCH) without clashing with M/S buttons.
// ---------------------------------------------------------------------------
class ChannelModeBadge final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ChannelModeBadge() { setInterceptsMouseClicks(true, false); }

    bool setNumChannels(int ch)
    {
        if (ch == numChannels)
            return false;
        numChannels = ch;
        setVisible(numChannels > 0);
        refreshTooltip();
        repaint();
        return true;
    }

    void refreshTooltip()
    {
        if (numChannels == 1)
            setTooltip(TRANS("Mono (1 ch)"));
        else if (numChannels == 2)
            setTooltip(TRANS("Stereo (2 ch)"));
        else if (numChannels > 2)
            setTooltip(juce::String(numChannels) + " " + TRANS("channels"));
        else
            setTooltip({});
    }

    int getPreferredWidth() const
    {
        if (numChannels == 1)
            return 46;
        if (numChannels == 2)
            return 35;
        if (numChannels > 2)
            return 42;
        return 0;
    }

    void paint(juce::Graphics& g) override
    {
        if (numChannels <= 0)
            return;

        const bool isMono = (numChannels == 1);
        auto pill = getLocalBounds().toFloat().reduced(0.5f);
        const float corner = 3.0f;

        if (isMono) {
            g.setColour(console::well);
            g.fillRoundedRectangle(pill, corner);
            g.setColour(console::textFaint);
            g.drawRoundedRectangle(pill, corner, 1.0f);
        } else {
            g.setColour(console::blue.withAlpha(0.18f));
            g.fillRoundedRectangle(pill, corner);
            g.setColour(console::blue.withAlpha(0.75f));
            g.drawRoundedRectangle(pill, corner, 1.0f);
        }

        const juce::Colour fg = isMono ? console::textDim : console::blue.brighter(0.25f);
        g.setColour(fg);

        const float cy = pill.getCentreY();
        const float r = 2.6f;
        const float d = r * 2.0f;
        float textLeft = pill.getX() + 4.0f;

        if (isMono) {
            const float cx = pill.getX() + 6.5f;
            g.drawEllipse(cx - r, cy - r, d, d, 1.1f);
            textLeft = cx + r + 3.0f;
        } else {
            const float cx1 = pill.getX() + 6.0f;
            const float cx2 = cx1 + 3.4f;
            g.drawEllipse(cx1 - r, cy - r, d, d, 1.1f);
            g.drawEllipse(cx2 - r, cy - r, d, d, 1.1f);
            textLeft = cx2 + r + 3.0f;
        }

        const juce::String text = isMono ? "MONO"
                                : (numChannels == 2 ? "ST" : (juce::String(numChannels) + "CH"));
        g.setFont(console::stripFont(8.5f, juce::Font::bold));
        auto textArea = pill.withLeft(textLeft).withTrimmedRight(2.0f).toNearestInt();
        g.drawFittedText(text, textArea, juce::Justification::centred, 1);
    }

private:
    int numChannels = 0;
};

// ---------------------------------------------------------------------------
// StripBase: the shared vertical chrome. Owns the band layout so every strip
// in the console lines up: inserts rack, sends rack, colour accent bar,
// routing/pan section, control buttons, fader lane, footer.
// ---------------------------------------------------------------------------
class StripBase : public juce::Component
{
public:
    StripBase(juce::Colour accentIn, int widthIn) : accent(accentIn), stripWidth(widthIn)
    {
        panBar.setTitle(TRANS("Pan"));
        panBar.setTooltip(TRANS("Panorama"));
        addAndMakeVisible(panBar);
        addAndMakeVisible(dbPlate);
        addAndMakeVisible(panPlate);
        addAndMakeVisible(fader);
        addAndMakeVisible(meter);
        addAndMakeVisible(routingLabel);
        addChildComponent(channelBadge);
        routingLabel.setFont(console::stripFont(10.0f));
        routingLabel.setColour(juce::Label::textColourId, console::textDim);
        routingLabel.setJustificationType(juce::Justification::centred);
        insertHeaderLabel.setFont(console::stripFont(10.5f, juce::Font::bold));
        insertHeaderLabel.setColour(juce::Label::textColourId, console::textDim);
        insertHeaderLabel.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(insertHeaderLabel);
        sendsHeaderLabel.setFont(console::stripFont(10.5f, juce::Font::bold));
        sendsHeaderLabel.setColour(juce::Label::textColourId, console::textDim);
        sendsHeaderLabel.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(sendsHeaderLabel);

        // inline numeric entry for the dB plate (all strips share this)
        dbPlate.onDoubleClick = [this] { openDbEditor(); };
        dbPlate.setTooltip(TRANS("Double-click to type an exact dB value"));
        dbEditor.setJustification(juce::Justification::centred);
        dbEditor.setFont(console::stripFont(10.0f));
        dbEditor.setColour(juce::TextEditor::backgroundColourId, console::well.brighter(0.05f));
        dbEditor.setColour(juce::TextEditor::textColourId, console::textBright);
        dbEditor.setColour(juce::TextEditor::outlineColourId, console::blue);
        dbEditor.setColour(juce::TextEditor::focusedOutlineColourId, console::blue);
        dbEditor.setColour(juce::TextEditor::highlightColourId, console::blue.withAlpha(0.5f));
        dbEditor.setSelectAllWhenFocused(true);
        dbEditor.onReturnKey = [this] { commitDbEditor(); };
        dbEditor.onEscapeKey = [this] { closeDbEditor(); };
        dbEditor.onFocusLost = [this] { commitDbEditor(); };
        addChildComponent(dbEditor);
    }

    void openDbEditor()
    {
        const float db = juce::Decibels::gainToDecibels((float)fader.getValue(), -60.0f);
        dbEditor.setText(db <= -59.9f ? "-inf" : juce::String(db, 1), false);
        dbEditor.setBounds(dbPlate.getBounds().expanded(1, 1));
        dbEditor.setVisible(true);
        dbEditor.toFront(false);
        dbEditor.grabKeyboardFocus();
        dbEditor.selectAll();
    }

    void closeDbEditor()
    {
        dbEditor.setVisible(false);
    }

    void commitDbEditor()
    {
        if (!dbEditor.isVisible())
            return;
        auto text = dbEditor.getText().trim().toLowerCase();
        closeDbEditor();
        if (text.isEmpty())
            return;
        if (text.endsWith("db"))
            text = text.dropLastCharacters(2).trim();
        float db;
        if (text == "-inf" || text == "-infinity" || text == "inf" || text == "infinity")
            db = -std::numeric_limits<float>::infinity();
        else {
            if (!text.containsAnyOf("0123456789"))
                return; // unparsable input: cancel cleanly
            db = text.getFloatValue();
        }
        applyDbValue(db);
    }

    // Hook for subclasses: applies a typed dB value to the strip. The default
    // converts to gain, clamps to the fader range and drives the fader (which
    // updates the processor through its attachment / onValueChange handler).
    virtual void applyDbValue(float db)
    {
        const double gain = !std::isfinite(db) || db <= -60.0f ? 0.0
                          : (double)juce::Decibels::decibelsToGain(db, -60.0f);
        fader.setValue(juce::jlimit(fader.getMinimum(), fader.getMaximum(), gain), juce::sendNotificationSync);
    }

    int getStripWidth() const { return stripWidth; }

    void setChannelMode(int numChannels)
    {
        if (channelMode == numChannels)
            return;
        channelMode = numChannels;
        channelBadge.setNumChannels(numChannels);
        if (!panRect.isEmpty())
            layoutPanHeader();
        repaint();
    }

    juce::Rectangle<int> insertHeaderRect, insertWellRect;
    juce::Rectangle<int> sendsHeaderRect, sendsWellRect;
    juce::Rectangle<int> colorBarRect, panRect, buttonsRect, faderRect, footerRect;

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::stripSurface);
        // rack headers and recessed wells
        g.setColour(console::sectionHeader);
        g.fillRect(insertHeaderRect);
        g.fillRect(sendsHeaderRect);
        g.setColour(console::well);
        g.fillRect(insertWellRect);
        g.fillRect(sendsWellRect);
        // recessed inner shadow at the top of the wells
        g.setColour(juce::Colour(0x30000000));
        g.fillRect(insertWellRect.getX(), insertWellRect.getY(), insertWellRect.getWidth(), 2);
        g.fillRect(sendsWellRect.getX(), sendsWellRect.getY(), sendsWellRect.getWidth(), 2);
        // 3px channel colour accent bar
        g.setColour(accent);
        g.fillRect(colorBarRect);
        // footer: tag strip + full width coloured name plate
        const auto footer = footerRect;
        const auto tagRect = footer.withTrimmedBottom(18);
        const auto plateRect = footer.withTrimmedTop(bands::footer - 18);
        g.setColour(console::sectionHeader);
        g.fillRect(tagRect);
        g.setColour(accent);
        g.fillRect(plateRect);
        g.setColour(console::plateText);
        g.setFont(console::stripFont(11.5f, juce::Font::bold));
        g.drawFittedText(footerName, plateRect.reduced(3, 0), juce::Justification::centred, 1);
        g.setColour(console::textDim);
        g.setFont(console::stripFont(10.0f, juce::Font::bold));
        g.drawFittedText(footerTag, tagRect.reduced(3, 0), juce::Justification::centred, 1);
        // crisp 1px borders and right edge divider
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
        g.drawLine((float)insertHeaderRect.getX(), (float)insertHeaderRect.getBottom() + 0.5f,
                   (float)insertHeaderRect.getRight(), (float)insertHeaderRect.getBottom() + 0.5f, 1.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(1, 0);
        // At compact embedded heights the fixed chrome cannot all fit, so the
        // inserts well shrinks first (down to a small minimum) and the fader
        // lane takes whatever remains; at full size nothing changes.
        int insertWellHeight = bands::insertWell;
        const int faderSlack = area.getHeight() - bands::fixedHeight;
        if (faderSlack < 90)
            insertWellHeight = juce::jmax(bands::insertWellMin, insertWellHeight - (90 - faderSlack));
        insertHeaderRect = area.removeFromTop(bands::insertHeader).reduced(0, 0);
        insertWellRect = area.removeFromTop(insertWellHeight);
        sendsHeaderRect = area.removeFromTop(bands::sendsHeader);
        sendsWellRect = area.removeFromTop(bands::sendsWell);
        colorBarRect = area.removeFromTop(bands::colorBar);
        panRect = area.removeFromTop(bands::panSection);
        buttonsRect = area.removeFromTop(bands::buttonsSection);
        footerRect = area.removeFromBottom(bands::footer);
        faderRect = area;

        // shared chrome children
        auto panArea = panRect.reduced(8, 0);
        layoutPanHeader();
        panArea.removeFromTop(15);
        panArea.removeFromTop(2);
        panBar.setBounds(panArea.removeFromTop(17).reduced(0, 3));
        panArea.removeFromTop(2);
        auto plates = panArea.removeFromTop(20);
        dbPlate.setBounds(plates.removeFromLeft(plates.getWidth() / 2).reduced(1, 0));
        panPlate.setBounds(plates.reduced(1, 0));

        auto faderArea = faderRect.reduced(8, 4);
        auto meterArea = faderArea.removeFromRight(20);
        meter.setBounds(meterArea.reduced(1, 2));
        faderArea.removeFromRight(4);
        fader.setBounds(faderArea);

        layoutContent();
    }

    void layoutPanHeader()
    {
        auto topRow = panRect.reduced(8, 0).removeFromTop(15);
        if (channelBadge.isVisible()) {
            const int badgeW = juce::jmin(channelBadge.getPreferredWidth(), topRow.getWidth() / 2);
            channelBadge.setBounds(topRow.removeFromRight(badgeW).reduced(0, 1));
            topRow.removeFromRight(3);
            routingLabel.setJustificationType(juce::Justification::centredLeft);
            routingLabel.setBounds(topRow);
        } else {
            routingLabel.setJustificationType(juce::Justification::centred);
            routingLabel.setBounds(topRow);
        }
    }

    virtual void layoutContent() {}

    // Re-applies every localizable static string after a language change.
    virtual void refreshLocalizedText()
    {
        panBar.setTitle(TRANS("Pan"));
        panBar.setTooltip(TRANS("Panorama"));
        channelBadge.refreshTooltip();
    }

    juce::Rectangle<int> rowOf(juce::Rectangle<int> area, int index, int rowHeight, int gap = 0)
    {
        return area.withY(area.getY() + index * (rowHeight + gap)).withHeight(rowHeight);
    }

    juce::Colour accent;
    int stripWidth;
    int channelMode = 0;
    juce::String footerTag, footerName;
    PanBar panBar;
    StudioFader fader;
    PeakMeter meter;
    ValuePlate dbPlate, panPlate;
    juce::TextEditor dbEditor;
    juce::Label routingLabel, insertHeaderLabel, sendsHeaderLabel;
    ChannelModeBadge channelBadge;
};

// ---------------------------------------------------------------------------
// InsertSlotRow: one compact studio insert slot used across PeerStrip,
// SelfStreamStrip, and SharedReverbStrip. Left power pill toggles bypass,
// body opens the plugin editor or starts a drag reorder, right chevron opens
// the context menu.
// ---------------------------------------------------------------------------
class InsertSlotRow final : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class HoverZone { none, power, body, menu };

    InsertSlotRow()
    {
        setInterceptsMouseClicks(true, false);
        updateTooltip();
    }

    std::function<void(int, bool)> onToggleBypass;
    std::function<void(int)> onOpenEditor;
    std::function<void(int, juce::Component&)> onAdd;
    std::function<void(int, juce::Point<int>)> onContextMenu;
    std::function<void(juce::Point<int>, juce::Component&)> onEmptyContextMenu;

    int slot = -1;
    bool occupied = false;
    bool bypassed = false;
    bool editorOpen = false;
    bool dragEnabled = true;
    bool isNextEmptySlot = false;
    juce::String pluginName;
    juce::String emptyHint;
    juce::String dragSourceKey;

    void updateTooltip()
    {
        juce::String next;
        if (!occupied) {
            next = emptyHint.isNotEmpty() ? emptyHint : TRANS("Click to insert plugin");
        } else if (hoverZone == HoverZone::power) {
            next = bypassed ? TRANS("Enable plugin (Alt+Click)") : TRANS("Bypass plugin (Alt+Click)");
        } else if (hoverZone == HoverZone::menu) {
            next = TRANS("Plugin options (Right-click)");
        } else {
            next = pluginName + juce::String::fromUTF8(" \xE2\x80\x94 ")
                 + (dragEnabled
                        ? TRANS(juce::String::fromUTF8("Click to open UI \xC2\xB7 Drag to reorder \xC2\xB7 Alt+Click to bypass"))
                        : TRANS(juce::String::fromUTF8("Click to open UI \xC2\xB7 Alt+Click to bypass")));
        }
        if (next != getTooltip())
            setTooltip(next);
    }

    void paint(juce::Graphics& g) override
    {
        const auto card = getLocalBounds().toFloat().reduced(1.0f, 1.0f);
        if (card.getWidth() < 4.0f || card.getHeight() < 4.0f)
            return;

        constexpr float corner = 3.0f;
        const bool hovered = hoverZone != HoverZone::none;

        if (!occupied) {
            if (emptyHint.isNotEmpty()) {
                g.setColour(hovered ? juce::Colour(0x14ffffff) : console::well.darker(0.08f));
                g.fillRoundedRectangle(card, corner);
                g.setColour(hovered ? console::blue.withAlpha(0.55f) : console::border.brighter(0.14f));
                g.drawRoundedRectangle(card, corner, 1.0f);
                g.setColour(hovered ? console::textBright : console::textDim);
                g.setFont(console::stripFont(10.0f));
                g.drawText(emptyHint, card.toNearestInt().reduced(6, 0),
                           juce::Justification::centredLeft, true);
            } else if (hovered) {
                g.setColour(juce::Colour(0x14ffffff));
                g.fillRoundedRectangle(card, corner);
                if (isNextEmptySlot) {
                    g.setColour(console::textDim);
                    g.setFont(console::stripFont(9.5f));
                    g.drawText(TRANS("+ Add..."), card.toNearestInt().reduced(6, 0),
                               juce::Justification::centredLeft, true);
                }
            }
            return;
        }

        // Occupied card fill & border
        if (bypassed) {
            g.setColour(console::well.darker(0.18f));
            g.fillRoundedRectangle(card, corner);
            g.setColour(console::border);
            g.drawRoundedRectangle(card, corner, 1.0f);
        } else {
            g.setColour(console::well.brighter(hoverZone == HoverZone::body ? 0.14f : 0.10f));
            g.fillRoundedRectangle(card, corner);
            g.setColour(editorOpen ? console::blue.withAlpha(0.75f) : console::border.brighter(0.18f));
            g.drawRoundedRectangle(card, corner, editorOpen ? 1.2f : 1.0f);
        }

        // Left power pill hitbox (x: 2..20)
        const auto powerPill = juce::Rectangle<float>(2.0f, card.getY() + 1.5f,
                                                      18.0f, juce::jmax(4.0f, card.getHeight() - 3.0f));
        const float pillCorner = 2.5f;
        if (bypassed) {
            g.setColour(console::well.darker(0.30f));
            g.fillRoundedRectangle(powerPill, pillCorner);
        } else {
            g.setColour(console::blue.withAlpha(0.24f));
            g.fillRoundedRectangle(powerPill, pillCorner);
        }
        if (hoverZone == HoverZone::power) {
            g.setColour(juce::Colour(0x28ffffff));
            g.fillRoundedRectangle(powerPill, pillCorner);
        }
        g.setColour(bypassed ? console::border.brighter(0.06f) : console::blue.withAlpha(0.45f));
        g.drawRoundedRectangle(powerPill, pillCorner, 0.8f);

        // Power glyph inside the pill
        const float cx = powerPill.getCentreX();
        const float cy = powerPill.getCentreY() + 0.4f;
        const float radius = juce::jlimit(2.0f, 3.8f, powerPill.getHeight() * 0.28f);
        const float stroke = 1.25f;
        juce::Colour glyph = bypassed ? console::textFaint : console::blue;
        if (hoverZone == HoverZone::power)
            glyph = glyph.brighter(0.28f);
        juce::Path arc;
        arc.addCentredArc(cx, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.28f,
                          juce::MathConstants<float>::pi * 1.72f, true);
        g.setColour(glyph);
        g.strokePath(arc, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine(cx, cy - radius - 1.2f, cx, cy + 0.5f, stroke);

        // Right menu chevron (shown on hover)
        const int rightTrim = hovered ? 16 : 4;
        if (hovered) {
            const auto menuArea = juce::Rectangle<float>((float)(getWidth() - 16), card.getY() + 1.5f,
                                                         14.0f, juce::jmax(4.0f, card.getHeight() - 3.0f));
            if (hoverZone == HoverZone::menu) {
                g.setColour(juce::Colour(0x22ffffff));
                g.fillRoundedRectangle(menuArea, 2.0f);
            }
            const float mx = menuArea.getCentreX();
            const float my = menuArea.getCentreY() + 0.5f;
            juce::Path chev;
            chev.addTriangle(mx - 3.0f, my - 1.5f, mx + 3.0f, my - 1.5f, mx, my + 2.2f);
            g.setColour(hoverZone == HoverZone::menu ? console::textBright : console::textDim);
            g.fillPath(chev);
        }

        // Plugin name
        const auto nameRect = getLocalBounds().withLeft(23).withTrimmedRight(rightTrim);
        if (nameRect.getWidth() > 2) {
            const auto font = console::stripFont(10.0f);
            g.setFont(font);
            g.setColour(bypassed ? console::textFaint : console::textBright);
            g.drawText(pluginName, nameRect, juce::Justification::centredLeft, true);

            if (bypassed) {
                const float textW = juce::jmin((float)nameRect.getWidth(), font.getStringWidthFloat(pluginName));
                if (textW > 1.0f) {
                    const float strikeY = (float)nameRect.getCentreY() + 0.5f;
                    g.setColour(console::textFaint.brighter(0.18f));
                    g.drawLine((float)nameRect.getX(), strikeY,
                               (float)nameRect.getX() + textW, strikeY, 1.0f);
                }
            }
        }
    }

    void mouseEnter(const juce::MouseEvent& e) override
    {
        setHoverZone(hitZone(e.x));
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        setHoverZone(hitZone(e.x));
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        setHoverZone(HoverZone::none);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStarted = false;
        handledOnDown = false;

        if (e.mods.isPopupMenu()) {
            if (occupied && onContextMenu)
                onContextMenu(slot, e.getScreenPosition());
            else if (!occupied && onEmptyContextMenu)
                onEmptyContextMenu(e.getScreenPosition(), *this);
            else if (!occupied && onAdd)
                onAdd(slot, *this);
            handledOnDown = true;
            return;
        }

        if (occupied) {
            const auto zone = hitZone(e.x);
            if (zone == HoverZone::power || e.mods.isAltDown() || e.mods.isMiddleButtonDown()) {
                if (onToggleBypass)
                    onToggleBypass(slot, !bypassed);
                handledOnDown = true;
                return;
            }
            if (zone == HoverZone::menu) {
                if (onContextMenu)
                    onContextMenu(slot, e.getScreenPosition());
                handledOnDown = true;
                return;
            }
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (occupied && dragEnabled && !handledOnDown && !dragStarted
            && e.getDistanceFromDragStart() >= 5) {
            dragStarted = true;
            if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this)) {
                auto snapshot = createComponentSnapshot(getLocalBounds(), true, 1.0f);
                juce::Image translucent(juce::Image::ARGB,
                                        juce::jmax(1, snapshot.getWidth()),
                                        juce::jmax(1, snapshot.getHeight()),
                                        true);
                {
                    juce::Graphics sg(translucent);
                    sg.setOpacity(0.82f);
                    sg.drawImageAt(snapshot, 0, 0);
                }
                container->startDragging(dragSourceKey + ":" + juce::String(slot),
                                         this, juce::ScaledImage(translucent), true);
            }
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (handledOnDown || dragStarted || !getLocalBounds().contains(e.getPosition()))
            return;
        if (!occupied) {
            if (onAdd)
                onAdd(slot, *this);
        } else {
            if (onOpenEditor)
                onOpenEditor(slot);
        }
    }

private:
    HoverZone hitZone(int x) const
    {
        if (!occupied)
            return HoverZone::body;
        if (x <= 20)
            return HoverZone::power;
        if (x >= getWidth() - 16)
            return HoverZone::menu;
        return HoverZone::body;
    }

    void setHoverZone(HoverZone z)
    {
        if (hoverZone == z)
            return;
        hoverZone = z;
        setMouseCursor((!occupied || z == HoverZone::power || z == HoverZone::menu)
                           ? juce::MouseCursor::PointingHandCursor
                           : juce::MouseCursor::NormalCursor);
        updateTooltip();
        repaint();
    }

    HoverZone hoverZone = HoverZone::none;
    bool dragStarted = false;
    bool handledOnDown = false;
};

// ---------------------------------------------------------------------------
// InsertRack: 8-slot channel insert rack with fixed 20px rows inside a
// scrollable Viewport, inline plugin picker, shared EditorManager, bypass
// toggle, context menu, channel preset menu, and drag-to-reorder.
// ---------------------------------------------------------------------------
class InsertRack final : public juce::Component
{
public:
    static constexpr int capacity = roompeerreceive::Insert::capacity;
    static constexpr int rowHeight = 20;

    std::function<void(int occupiedCount, bool anyActive)> onStateChanged;
    std::function<void()> onOpenPanel;

    InsertRack(std::weak_ptr<roompeerreceive::Insert> targetIn, juce::String channelNameIn)
        : target(std::move(targetIn)),
          channelName(std::move(channelNameIn)),
          dragKey(juce::String::toHexString(reinterpret_cast<std::uintptr_t>(this))),
          slotList(*this)
    {
        for (int i = 0; i < capacity; ++i) {
            auto& row = slotList.rows[(size_t)i];
            row.slot = i;
            row.dragEnabled = true;
            row.dragSourceKey = dragKey;
            row.onToggleBypass = [this](int slot, bool state) {
                if (auto insert = target.lock())
                    insert->setBypassed(slot, state);
                refresh();
            };
            row.onOpenEditor = [this](int slot) { openEditor(slot); };
            row.onAdd = [this](int slot, juce::Component& anchor) {
                openPickerForSlot(anchor, slot, false);
            };
            row.onContextMenu = [this](int slot, juce::Point<int> screenPos) {
                showContextMenu(slot, screenPos);
            };
            row.onEmptyContextMenu = [this](juce::Point<int> screenPos, juce::Component& anchor) {
                showEmptyContextMenu(screenPos, anchor);
            };
            slotList.addChildComponent(row);
        }

        viewport.setViewedComponent(&slotList, false);
        viewport.setScrollBarsShown(true, false, true, false);
        viewport.setScrollBarThickness(5);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        addAndMakeVisible(viewport);
        updateSlotListLayout();
    }

    void setChannelName(const juce::String& name)
    {
        channelName = name;
    }

    void openAddPicker(juce::Component& anchor)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        if (occupied >= capacity)
            return;
        openPickerForSlot(anchor, occupied, false);
    }

    void refresh()
    {
        const auto insert = target.lock();
        const auto slots = insert ? insert->getSlots()
                                  : std::array<roompeerreceive::Insert::SlotStatus, capacity> {};
        int occupied = 0;
        bool anyActive = false;
        for (int i = 0; i < capacity; ++i) {
            if (slots[(size_t)i].plugin) {
                ++occupied;
                if (!slots[(size_t)i].bypassed)
                    anyActive = true;
            }
        }

        for (int i = 0; i < capacity; ++i) {
            const auto& slot = slots[(size_t)i];
            auto& row = slotList.rows[(size_t)i];
            const bool nextOccupied = slot.plugin != nullptr;
            const bool nextBypassed = slot.bypassed;
            const bool nextEditorOpen = slot.plugin && editorManager->isOpen(slot.plugin.get());
            const bool nextIsEmptyCue = !nextOccupied && (i == occupied);
            const juce::String nextName = slot.plugin ? slot.plugin->getName() : juce::String();

            const bool changed = (row.occupied != nextOccupied)
                              || (row.bypassed != nextBypassed)
                              || (row.editorOpen != nextEditorOpen)
                              || (row.isNextEmptySlot != nextIsEmptyCue)
                              || (row.pluginName != nextName);
            if (changed) {
                row.occupied = nextOccupied;
                row.bypassed = nextBypassed;
                row.editorOpen = nextEditorOpen;
                row.isNextEmptySlot = nextIsEmptyCue;
                row.pluginName = nextName;
                row.updateTooltip();
                row.repaint();
            }
        }

        const bool stateChanged = !stateInitialized
                               || (occupied != lastOccupied)
                               || (anyActive != lastAnyActive);
        const bool countChanged = !stateInitialized || (occupied != lastOccupied);
        stateInitialized = true;
        lastOccupied = occupied;
        lastAnyActive = anyActive;

        if (countChanged)
            updateSlotListLayout();

        if (onStateChanged && stateChanged)
            onStateChanged(occupied, anyActive);
    }

    void refreshLocalizedText()
    {
        for (auto& row : slotList.rows) {
            row.updateTooltip();
            row.repaint();
        }
    }

    void resized() override
    {
        viewport.setBounds(getLocalBounds());
        updateSlotListLayout();
    }

private:
    class SlotList final : public juce::Component, public juce::DragAndDropTarget
    {
    public:
        explicit SlotList(InsertRack& ownerIn) : owner(ownerIn) {}

        InsertSlotRow rows[capacity];
        int dragFromSlot = -1;
        int dropInsertBefore = -1;

        void mouseDown(const juce::MouseEvent& e) override
        {
            handledPopupOnDown = false;
            if (e.mods.isPopupMenu()) {
                owner.showEmptyContextMenu(e.getScreenPosition(), *this);
                handledPopupOnDown = true;
            }
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            if (handledPopupOnDown || !getLocalBounds().contains(e.getPosition()))
                return;
            auto insert = owner.target.lock();
            if (insert && insert->occupiedCount() < capacity)
                owner.openAddPicker(*this);
        }

        void paintOverChildren(juce::Graphics& g) override
        {
            if (dropInsertBefore < 0 || dropInsertBefore > capacity)
                return;

            float lineY = 1.0f;
            if (dropInsertBefore == 0)
                lineY = (float)rows[0].getY() + 1.0f;
            else if (dropInsertBefore < capacity && rows[(size_t)dropInsertBefore].isVisible())
                lineY = (float)rows[(size_t)dropInsertBefore].getY();
            else
                lineY = (float)rows[(size_t)juce::jmax(0, dropInsertBefore - 1)].getBottom() - 1.0f;

            const float left = 2.0f;
            const float right = juce::jmax(left + 4.0f, (float)getWidth() - 2.0f);
            g.setColour(console::blue);
            g.fillRect(left, lineY - 1.0f, right - left, 2.0f);
            g.fillRect(left, lineY - 2.0f, 4.0f, 4.0f);
            g.fillRect(right - 4.0f, lineY - 2.0f, 4.0f, 4.0f);
        }

        // -- juce::DragAndDropTarget -------------------------------------
        bool isInterestedInDragSource(const SourceDetails& details) override
        {
            return owner.parseDragSlot(details) >= 0;
        }

        void itemDragEnter(const SourceDetails& details) override
        {
            updateDropTarget(details);
        }

        void itemDragMove(const SourceDetails& details) override
        {
            updateDropTarget(details);
        }

        void itemDragExit(const SourceDetails&) override
        {
            if (dropInsertBefore != -1 || dragFromSlot != -1) {
                dropInsertBefore = -1;
                dragFromSlot = -1;
                repaint();
            }
        }

        void itemDropped(const SourceDetails& details) override
        {
            const int from = owner.parseDragSlot(details);
            const int insertBefore = dropInsertBefore;
            dropInsertBefore = -1;
            dragFromSlot = -1;
            repaint();

            if (from < 0 || insertBefore < 0)
                return;
            const int dest = (insertBefore > from) ? (insertBefore - 1) : insertBefore;
            if (auto insert = owner.target.lock())
                insert->move(from, dest);
            owner.refresh();
        }

    private:
        int computeInsertBefore(int localY, int occupied) const
        {
            if (occupied <= 0)
                return 0;
            const int clampedOccupied = juce::jmin(occupied, capacity);
            for (int r = 0; r < clampedOccupied; ++r) {
                if (localY < rows[(size_t)r].getBounds().getCentreY())
                    return r;
            }
            return clampedOccupied;
        }

        void updateDropTarget(const SourceDetails& details)
        {
            const int from = owner.parseDragSlot(details);
            if (from < 0)
                return;
            auto insert = owner.target.lock();
            const int occupied = insert ? insert->occupiedCount() : 0;
            int candidate = computeInsertBefore(details.localPosition.y, occupied);
            if (candidate == from || candidate == from + 1)
                candidate = -1;
            if (candidate != dropInsertBefore || from != dragFromSlot) {
                dragFromSlot = from;
                dropInsertBefore = candidate;
                repaint();
            }
        }

        InsertRack& owner;
        bool handledPopupOnDown = false;
    };

    void updateSlotListLayout()
    {
        const int vw = viewport.getWidth();
        const int vh = viewport.getHeight();
        const int visibleRows = juce::jmin(capacity, juce::jmax(0, lastOccupied) + 1);
        const int neededHeight = visibleRows * rowHeight;
        const bool needsVBar = (vh > 0) && (neededHeight > vh);
        const int contentW = juce::jmax(0, vw - (needsVBar ? viewport.getScrollBarThickness() : 0));
        const int contentH = juce::jmax(vh, neededHeight);
        slotList.setSize(contentW, contentH);
        for (int i = 0; i < capacity; ++i) {
            const bool show = (i < visibleRows);
            slotList.rows[(size_t)i].setVisible(show);
            if (show)
                slotList.rows[(size_t)i].setBounds(0, i * rowHeight, contentW, rowHeight);
        }
    }

    int parseDragSlot(const juce::DragAndDropTarget::SourceDetails& details) const
    {
        const auto desc = details.description.toString();
        const auto prefix = dragKey + ":";
        if (!desc.startsWith(prefix))
            return -1;
        const int slot = desc.substring(prefix.length()).getIntValue();
        return (slot >= 0 && slot < capacity) ? slot : -1;
    }

    void openEditor(int slot)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        auto plugin = insert->getPlugin(slot);
        if (!plugin)
            return;
        editorManager->openOrFocus(std::move(plugin), target, channelName, getTopLevelComponent());
        refresh();
    }

    void openPickerForSlot(juce::Component& anchor, int slotIndex, bool isReplace)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        juce::Component::SafePointer<InsertRack> safe(this);
        if (!isReplace) {
            const int targetSlot = std::min(slotIndex, occupied);
            if (targetSlot >= capacity)
                return;
            roomplugins::showChannelInsertPicker(
                anchor, target, targetSlot,
                channelName + " - " + TRANS("Add Insert"), {},
                [safe] {
                    if (safe)
                        safe->refresh();
                });
            return;
        }

        const auto current = insert->getPlugin(slotIndex);
        const auto currentId = current ? current->getPluginDescription().createIdentifierString() : juce::String();
        roomplugins::InlinePickerPopover::show(
            anchor,
            channelName + " - " + TRANS("Replace Plugin"),
            false,
            currentId,
            [targetWeak = target, slotIndex, safe](const juce::PluginDescription& desc,
                                                   std::shared_ptr<juce::AudioPluginFormatManager> formats,
                                                   roomplugins::InlinePickerPopover::DoneCallback done) {
                roomplugins::loadIntoInsert(
                    desc, std::move(formats), targetWeak, slotIndex,
                    [safe] {
                        if (safe)
                            safe->refresh();
                    },
                    std::move(done));
            },
            TRANS("Replace"));
    }

    void showEmptyContextMenu(juce::Point<int> screenPos, juce::Component& anchor)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const int occupied = insert->occupiedCount();
        juce::PopupMenu menu;
        juce::Component::SafePointer<InsertRack> safe(this);
        juce::Component::SafePointer<juce::Component> safeAnchor(&anchor);
        menu.addItem(TRANS("Add Insert..."), occupied < capacity, false, [safe, safeAnchor] {
            if (safe && safeAnchor)
                safe->openAddPicker(*safeAnchor);
        });
        menu.addSeparator();
        roomplugins::populatePresetMenu(
            menu, target, channelName, this,
            [safe] {
                if (safe)
                    safe->refresh();
            },
            onOpenPanel);
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }));
    }

    void showContextMenu(int slot, juce::Point<int> screenPos)
    {
        auto insert = target.lock();
        if (!insert)
            return;
        const auto slots = insert->getSlots();
        const auto& info = slots[(size_t)slot];
        if (!info.plugin)
            return;

        const int occupied = insert->occupiedCount();
        const bool wasBypassed = info.bypassed;
        const auto expected = info.plugin;

        juce::Component::SafePointer<InsertRack> safe(this);
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Open Plugin UI"));
        menu.addItem(2, TRANS("Bypass"), true, wasBypassed);
        menu.addSeparator();
        menu.addItem(3, TRANS("Replace Plugin..."));
        menu.addItem(4, TRANS("Move Up"), slot > 0);
        menu.addItem(5, TRANS("Move Down"), slot + 1 < occupied);
        menu.addSeparator();
        menu.addItem(6, TRANS("Remove"));
        menu.addSeparator();

        juce::PopupMenu presetMenu;
        roomplugins::populatePresetMenu(
            presetMenu, target, channelName, this,
            [safe] {
                if (safe)
                    safe->refresh();
            },
            onOpenPanel);
        menu.addSubMenu(TRANS("Channel Presets"), presetMenu);

        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, slot, wasBypassed, expected](int result) {
                if (!safe || result == 0)
                    return;
                auto locked = safe->target.lock();
                if (!locked || locked->getPlugin(slot) != expected)
                    return;

                switch (result) {
                    case 1:
                        safe->openEditor(slot);
                        break;
                    case 2:
                        locked->setBypassed(slot, !wasBypassed);
                        safe->refresh();
                        break;
                    case 3:
                        safe->openPickerForSlot(safe->slotList.rows[(size_t)slot], slot, true);
                        break;
                    case 4:
                        locked->move(slot, slot - 1);
                        safe->refresh();
                        break;
                    case 5:
                        locked->move(slot, slot + 1);
                        safe->refresh();
                        break;
                    case 6:
                        safe->editorManager->closeFor(expected.get());
                        locked->remove(slot);
                        safe->refresh();
                        break;
                    default:
                        break;
                }
            });
    }

    std::weak_ptr<roompeerreceive::Insert> target;
    juce::String channelName;
    juce::String dragKey;
    juce::SharedResourcePointer<roomplugins::EditorManager> editorManager;
    SlotList slotList;
    juce::Viewport viewport;
    int lastOccupied = -1;
    bool lastAnyActive = false;
    bool stateInitialized = false;
};

inline juce::String panText(double pan)
{
    if (std::abs(pan) < 0.005)
        return "C";
    const int amount = juce::roundToInt(std::abs(pan) * 100.0);
    return (pan < 0.0 ? "L" : "R") + juce::String(amount);
}

// ---------------------------------------------------------------------------
// PeerStrip
// ---------------------------------------------------------------------------
class PeerStrip final : public StripBase
{
public:
    using Peer = SonobusAudioProcessor::MixerPeer;
    using Control = SonobusAudioProcessor::MixerControl;
    static constexpr int width = 124;

    PeerStrip(SonobusAudioProcessor& p, const Peer& peer,
              std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xffd8be4e), width),
          processor(p),
          target(peer.insert),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(peer.insert, peer.name)
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        // power glyph is lit while any insert is active; clicking it when lit
        // bypasses everything, clicking it when dark re-engages the chain.
        // State is derived from the chain in InsertRack::refresh().
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState(); // lit means active: bypass all
            if (auto insert = target.lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    if (insert->getPlugin(i))
                        insert->setBypassed(i, makeBypassed);
            insertRack.refresh();
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<PeerStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, target, footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        addAndMakeVisible(insertRack);
        fx.setClickingTogglesState(false);
        // read-only status indicator: lit while shared reverb is active in the
        // room. Per-peer sends into the shared reverb are not a mixer control.
        sendPower.setClickingTogglesState(false);
        sendPower.setInterceptsMouseClicks(false, false);
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        addAndMakeVisible(sendPower);
        sendStatus.setFont(console::stripFont(10.0f));
        sendStatus.setColour(juce::Label::textColourId, console::textDim);
        sendStatus.setJustificationType(juce::Justification::centredLeft);
        addChildComponent(sendStatus);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            change(Control::reverbPreFader, preFaderButton.getToggleState() ? 1.0 : 0.0);
        };
        addChildComponent(preFaderButton);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute"));
        mute.onClick = [this] { change(Control::mute, mute.getToggleState() ? 1.0 : 0.0); };
        solo.setButtonText("S");
        solo.setTooltip(TRANS("Solo"));
        solo.onClick = [this] { change(Control::solo, solo.getToggleState() ? 1.0 : 0.0); };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        for (auto* b : { &mute, &solo, &fx })
            addAndMakeVisible(b);

        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Level"));
        fader.onValueChange = [this] { change(Control::gain, fader.getValue()); };
        panBar.onValueChange = [this] { change(Control::pan, panBar.getValue()); };
        meter.setRawPeakMode();
        refresh(peer, 0);
    }

    ~PeerStrip() override
    {
        insertWindow.reset();
    }

    bool matches(const Peer& peer) const
    {
        return !target.owner_before(peer.insert) && !peer.insert.owner_before(target);
    }

    void refresh(const Peer& peer, int index)
    {
        footerTag = "CH " + juce::String(index + 1);
        footerName = peer.name;
        panBar.setEnabled(peer.canPan);
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(peer.pan, juce::dontSendNotification);
        if (!fader.isMouseButtonDown(true))
            fader.setValue(peer.gain, juce::dontSendNotification);
        mute.setToggleState(peer.muted, juce::dontSendNotification);
        solo.setToggleState(peer.soloed, juce::dontSendNotification);
        setChannelMode(peer.numChannels);
        if (peer.numChannels >= 2) {
            meter.setRawPeakMode(2);
            meter.pushRawPeak(peer.peak, peer.peakR);
        } else {
            meter.setRawPeakMode(1);
            meter.pushRawPeak(peer.peak);
        }
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(peer.gain), 1));
        panPlate.setText(panText(panBar.getValue()));
        // shared reverb send status row + per-peer pre-fader override (host only)
        const bool sharedActive = processor.isSharedReverbAvailable();
        const bool showPreFader = processor.isSharedReverbHosting();
        bool sendsLayoutChanged = false;
        if (sharedActive != sendStatus.isVisible()) {
            sendStatus.setVisible(sharedActive);
            sendsLayoutChanged = true;
        }
        if (showPreFader != preFaderButton.isVisible()) {
            preFaderButton.setVisible(showPreFader);
            sendsLayoutChanged = true;
        }
        if (sendsLayoutChanged)
            layoutContent();
        sendPower.setToggleState(sharedActive, juce::dontSendNotification);
        preFaderButton.setToggleState(peer.reverbPreFader, juce::dontSendNotification);
        preFaderButton.setTooltip(peer.reverbPreFaderOverridden
            ? TRANS("Pre-fader send to shared reverb (channel override)")
            : TRANS("Pre-fader send to shared reverb"));
        insertRack.setChannelName(peer.name);
        insertRack.refresh();
    }

    void layoutContent() override
    {
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 16, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 20, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 58, bands::insertHeader);
        presetButton.setBounds(insertHeaderRect.getRight() - 37, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        insertRack.setBounds(insertWellRect.reduced(4, 2));
        // sends header: power icon + label, matching the bus strips
        sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getY() + 2, 16, bands::sendsHeader - 4);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 21, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 24, bands::sendsHeader);
        // sends well content
        if (sendStatus.isVisible())
            sendStatus.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(6).withHeight(18));
        if (preFaderButton.isVisible())
            preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(28).withHeight(20));
        // buttons: 2 rows
        auto buttonsArea = buttonsRect.reduced(7, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        solo.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // blue send indicator bar in the sends well when shared reverb is active
        if (sendStatus.isVisible()) {
            auto row = sendStatus.getBounds();
            g.setColour(console::blue);
            g.fillRect(row.getX() - 5, row.getY() + 2, 3, row.getHeight() - 4);
        }
    }

private:
    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(target, footerName);
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(footerName + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(target), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

    void change(Control control, double value) { processor.setMixerPeerControl(target, control, value); }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        mute.setTooltip(TRANS("Mute"));
        solo.setTooltip(TRANS("Solo"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Level"));
        sendStatus.setText(TRANS("Shared Reverb"), juce::dontSendNotification);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        insertRack.refreshLocalizedText();
        repaint();
    }

private:
    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    juce::TextButton addButton;
    InsertRack insertRack;
    juce::Label sendStatus { {}, TRANS("Shared Reverb") };
    StudioButton preFaderButton { "Pre", console::amberSolo };
    StudioButton mute { "M", console::redMute };
    StudioButton solo { "S", console::amberSolo };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// SelfStreamStrip: the 'You (Stream)' console strip pinned at the far left.
// Drives the processor's dedicated stream-output insert chain so the OBS
// virtual device carries your effected voice, with local audition on 'S'.
// ---------------------------------------------------------------------------
class SelfStreamStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 124;

    explicit SelfStreamStrip(SonobusAudioProcessor& p,
                             std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xff34d399), width),
          processor(p),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(p.getSelfStreamInsert(), TRANS("You (Stream)"))
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        footerTag = "YOU";
        footerName = TRANS("You (Stream)");

        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState();
            if (auto insert = processor.getSelfStreamInsert().lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    if (insert->getPlugin(i))
                        insert->setBypassed(i, makeBypassed);
            insertRack.refresh();
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<SelfStreamStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, processor.getSelfStreamInsert(), footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        addAndMakeVisible(insertRack);

        // emerald-tinted purpose badge in the sends well
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        streamBadge.setFont(console::stripFont(10.0f, juce::Font::bold));
        streamBadge.setColour(juce::Label::textColourId, accent);
        streamBadge.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(streamBadge);
        sendPower.setClickingTogglesState(false);
        sendPower.setInterceptsMouseClicks(false, false);
        sendPower.setToggleState(true, juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        addAndMakeVisible(sendPower);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute in stream"));
        mute.onClick = [this] { processor.setSelfStreamMuted(mute.getToggleState()); };
        audition.setButtonText("S");
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        audition.onClick = [this] { processor.setSelfStreamAudition(audition.getToggleState()); };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        for (auto* b : { &mute, &audition, &fx })
            addAndMakeVisible(b);

        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Level"));
        fader.setValue(processor.getSelfStreamGain(), juce::dontSendNotification);
        fader.onValueChange = [this] {
            processor.setSelfStreamGain((float)fader.getValue());
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
        panBar.onValueChange = [this] {
            processor.setSelfStreamPan((float)panBar.getValue());
            panPlate.setText(panText(panBar.getValue()));
        };
        meter.setRawPeakMode(2);
        setChannelMode(2);
        startTimerHz(20);
        timerCallback();
    }

    ~SelfStreamStrip() override
    {
        stopTimer();
        insertWindow.reset();
    }

    void layoutContent() override
    {
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 16, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 20, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 58, bands::insertHeader);
        presetButton.setBounds(insertHeaderRect.getRight() - 37, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        insertRack.setBounds(insertWellRect.reduced(4, 2));
        sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getY() + 2, 16, bands::sendsHeader - 4);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 21, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 24, bands::sendsHeader);
        streamBadge.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(8).withHeight(20));
        auto buttonsArea = buttonsRect.reduced(7, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        audition.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // emerald indicator bar beside the purpose badge
        auto row = streamBadge.getBounds();
        g.setColour(accent);
        g.fillRect(row.getX() - 2, row.getY() + 2, 3, row.getHeight() - 4);
    }

    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        footerName = TRANS("You (Stream)");
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        mute.setTooltip(TRANS("Mute in stream"));
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Level"));
        insertRack.setChannelName(TRANS("You (Stream)"));
        insertRack.refreshLocalizedText();
        repaint();
    }

private:
    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(processor.getSelfStreamInsert(), TRANS("You (Stream)"));
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(TRANS("You (Stream)") + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(processor.getSelfStreamInsert()), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

    void timerCallback() override
    {
        float left = 0.0f, right = 0.0f;
        processor.getSelfStreamPeaks(left, right);
        meter.pushRawPeak(left, right);
        if (!fader.isMouseButtonDown(true)) {
            const float gain = processor.getSelfStreamGain();
            if (std::abs((float)fader.getValue() - gain) > 0.001f)
                fader.setValue(gain, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(gain), 1));
        }
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
        panPlate.setText(panText(panBar.getValue()));
        mute.setToggleState(processor.getSelfStreamMuted(), juce::dontSendNotification);
        audition.setToggleState(processor.getSelfStreamAudition(), juce::dontSendNotification);
        insertRack.refresh();
    }

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    juce::TextButton addButton;
    InsertRack insertRack;
    juce::Label streamBadge;
    StudioButton mute { "M", console::redMute };
    StudioButton audition { "S", console::amberSolo };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// MetronomeStrip
// ---------------------------------------------------------------------------
class MetronomeStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 124;

    explicit MetronomeStrip(SonobusAudioProcessor& p)
        : StripBase(juce::Colour(0xffe08b3e), width), processor(p)
    {
        insertHeaderLabel.setText(TRANS("Metronome"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Click"), juce::dontSendNotification);
        footerTag = "MET";
        footerName = TRANS("Metronome");

        power.setTooltip(TRANS("Metronome Enabled"));
        powerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetEnabled, power);
        addAndMakeVisible(power);

        // Hidden proxy slider: the SliderAttachment needs a real Slider, but
        // the UI shows the prominent direct-numeric BpmEntry instead of a
        // rotary dial. BpmEntry reads/writes through this slider.
        bpm.setSliderStyle(juce::Slider::LinearHorizontal);
        bpm.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        bpm.setTitle(TRANS("Tempo"));
        bpmAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetTempo, bpm);
        addChildComponent(bpm); // never visible
        bpmEntry.onChange = [this](double v) { bpm.setValue(v, juce::sendNotificationSync); };
        bpmEntry.getValue = [this] { return bpm.getValue(); };
        bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
        addAndMakeVisible(bpmEntry);

        {
            const auto& presets = SonoAudio::Metronome::getTimeSignaturePresets();
            for (int i = 0; i < (int) presets.size(); ++i)
                timeSigBox.addItem(i == 0 ? TRANS("No Accent") : juce::String(presets[(size_t) i].label), i + 1);
        }
        timeSigBox.setJustificationType(juce::Justification::centred);
        timeSigBox.setColour(juce::ComboBox::backgroundColourId, console::well.brighter(0.03f));
        timeSigBox.setColour(juce::ComboBox::outlineColourId, console::border);
        timeSigBox.setColour(juce::ComboBox::textColourId, console::textBright);
        timeSigBox.setColour(juce::ComboBox::arrowColourId, console::textDim);
        timeSigBox.setTitle(TRANS("Time Signature"));
        timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
        timeSigAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetTimeSig, timeSigBox);
        addAndMakeVisible(timeSigBox);

        syncHost.setButtonText(TRANS("Sync Host"));
        syncAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSyncMetToHost, syncHost);
        syncHost.setVisible(p.wrapperType != juce::AudioProcessor::wrapperType_Standalone);
        addChildComponent(syncHost);

        record.setButtonText(TRANS("Record"));
        record.setTooltip(TRANS("Record Metronome to File"));
        recordAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetIsRecorded, record);
        addAndMakeVisible(record);

        sendsPowerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sendsPower);
        addAndMakeVisible(sendsPower);

        sendRow.setButtonText(TRANS("Send to All"));
        sendRow.setTooltip(TRANS("Send Metronome Audio"));
        sendAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sendRow);
        addAndMakeVisible(sendRow);

        streamRow.setButtonText(TRANS("Stream Output"));
        streamRow.setTooltip(TRANS("Send Metronome to Stream"));
        streamRowAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetSendToStream, streamRow);
        addAndMakeVisible(streamRow);

        muteButton.setButtonText("M");
        muteButton.setTooltip(TRANS("Mute Metronome"));
        muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetMuted, muteButton);
        streamButton.setButtonText("STR");
        streamButton.setTooltip(TRANS("Send Metronome to Stream"));
        streamBtnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetSendToStream, streamButton);
        onButton.setButtonText("ON");
        onButton.setTooltip(TRANS("Metronome Enabled"));
        onAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetEnabled, onButton);
        sndButton.setButtonText("SND");
        sndButton.setTooltip(TRANS("Send Metronome Audio"));
        sndAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramSendMetAudio, sndButton);
        for (auto* b : { &muteButton, &streamButton, &onButton, &sndButton })
            addAndMakeVisible(b);

        // paramMetGain is 0..1 (max = 0 dB). The range must match exactly:
        // with 0..2 the +6 dB tick would sit at the top and drags past 1.0
        // normalise out of the parameter's 0..1 domain.
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Metronome Gain"));
        gainAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMetGain, fader);

        panBar.onValueChange = [this] {
            processor.setMetronomePan((float)panBar.getValue());
            panPlate.setText(panText(panBar.getValue()));
        };
        meter.setMeterSource(&processor.getMetronomeMeterSource(), 1);
        setChannelMode(1);
        startTimerHz(10);
    }

    void layoutContent() override
    {
        power.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 16, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 24, bands::insertHeader);
        auto well = insertWellRect.reduced(8, 6);
        bpm.setBounds(0, 0, 0, 0);
        const int bpmH = juce::jmin(52, juce::jmax(34, well.getHeight() - 50));
        bpmEntry.setBounds(well.removeFromTop(bpmH));
        well.removeFromTop(4);
        if (well.getHeight() >= 20) {
            timeSigBox.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())));
            well.removeFromTop(4);
        } else {
            timeSigBox.setBounds(0, 0, 0, 0);
        }
        if (syncHost.isVisible() && well.getHeight() > 42) {
            syncHost.setBounds(well.removeFromTop(20).reduced(0, 1));
            well.removeFromTop(2);
        } else {
            syncHost.setBounds(0, 0, 0, 0);
        }
        record.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())).reduced(0, 1));
        sendsPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getY() + 2, 16, bands::sendsHeader - 4);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 21, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 24, bands::sendsHeader);
        auto sendsWell = sendsWellRect.reduced(8, 0).withTrimmedTop(6);
        sendRow.setBounds(sendsWell.removeFromTop(20));
        sendsWell.removeFromTop(4);
        streamRow.setBounds(sendsWell.removeFromTop(juce::jmin(20, sendsWell.getHeight())));
        auto buttonsArea = buttonsRect.reduced(7, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        muteButton.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        streamButton.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        auto row2 = buttonsArea.removeFromTop(17);
        onButton.setBounds(row2.removeFromLeft(row2.getWidth() / 2).reduced(1, 0));
        sndButton.setBounds(row2.reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Metronome"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Click"), juce::dontSendNotification);
        footerName = TRANS("Metronome");
        power.setTooltip(TRANS("Metronome Enabled"));
        bpm.setTitle(TRANS("Tempo"));
        bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
        timeSigBox.changeItemText(1, TRANS("No Accent"));
        timeSigBox.setTitle(TRANS("Time Signature"));
        timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
        syncHost.setButtonText(TRANS("Sync Host"));
        record.setButtonText(TRANS("Record"));
        record.setTooltip(TRANS("Record Metronome to File"));
        sendRow.setButtonText(TRANS("Send to All"));
        sendRow.setTooltip(TRANS("Send Metronome Audio"));
        streamRow.setButtonText(TRANS("Stream Output"));
        streamRow.setTooltip(TRANS("Send Metronome to Stream"));
        muteButton.setTooltip(TRANS("Mute Metronome"));
        streamButton.setTooltip(TRANS("Send Metronome to Stream"));
        onButton.setTooltip(TRANS("Metronome Enabled"));
        sndButton.setTooltip(TRANS("Send Metronome Audio"));
        fader.setTitle(TRANS("Metronome Gain"));
        repaint();
    }

private:
    void timerCallback() override
    {
        if (!panBar.isMouseButtonDown(true))
            panBar.setValue(processor.getMetronomePan(), juce::dontSendNotification);
        panPlate.setText(panText(panBar.getValue()));
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        bpmEntry.refreshDisplay();
    }

    // ---------------------------------------------------------------------
    // BpmEntry: prominent direct-numeric tempo input. Large bold BPM number
    // with a subtle 'BPM' caption below; single/double click enters keyboard
    // editing, compact '-' / '+' buttons nudge by 1 BPM.
    // ---------------------------------------------------------------------
    class BpmEntry final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        static constexpr double minBpm = 20.0;
        static constexpr double maxBpm = 300.0;

        std::function<void(double)> onChange;
        std::function<double()> getValue;

        BpmEntry()
        {
            value.setJustificationType(juce::Justification::centred);
            value.setFont(console::stripFont(19.0f, juce::Font::bold));
            value.setColour(juce::Label::textColourId, console::textBright);
            value.setColour(juce::Label::textWhenEditingColourId, console::textBright);
            value.setColour(juce::Label::backgroundWhenEditingColourId, console::well.brighter(0.06f));
            value.setColour(juce::Label::outlineWhenEditingColourId, console::blue);
            value.setEditable(true, true, false);
            value.onTextChange = [this] { commitText(); };
            addAndMakeVisible(value);
            minus.onClick = [this] { nudge(-1.0); };
            plus.onClick = [this] { nudge(1.0); };
            minus.setTooltip(TRANS("Decrease tempo by 1 BPM"));
            plus.setTooltip(TRANS("Increase tempo by 1 BPM"));
            addAndMakeVisible(minus);
            addAndMakeVisible(plus);
        }

        void refreshDisplay()
        {
            if (value.isBeingEdited() || !getValue)
                return;
            const int shown = juce::roundToInt(getValue());
            if (value.getText().getIntValue() != shown)
                value.setText(juce::String(shown), juce::dontSendNotification);
        }

        void paint(juce::Graphics& g) override
        {
            const bool editing = value.isBeingEdited();
            const bool hovered = isMouseOver(true);
            auto box = value.getBounds().toFloat().reduced(0.5f);
            g.setColour(console::border);
            g.fillRoundedRectangle(box, 6.0f);
            g.setColour(console::well.brighter(hovered || editing ? 0.07f : 0.02f));
            g.fillRoundedRectangle(box.reduced(1.0f), 5.0f);
            g.setColour(editing ? console::blue : hovered ? console::blue.withAlpha(0.5f) : console::border);
            g.drawRoundedRectangle(box.reduced(1.0f), 5.0f, 1.0f);
            // subtle caption below the value
            g.setColour(console::textFaint);
            g.setFont(console::stripFont(8.5f, juce::Font::bold));
            g.drawText("BPM", captionRect, juce::Justification::centred, false);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            const int nudgeW = juce::jmin(22, area.getWidth() / 5);
            // 'BPM' caption sits in a fixed strip at the bottom; the '-' / value
            // / '+' row above it shares identical top Y, height and bottom Y.
            captionRect = area.removeFromBottom(11);
            area.removeFromBottom(1);
            auto row = area;
            minus.setBounds(row.removeFromLeft(nudgeW).reduced(1, 0));
            plus.setBounds(row.removeFromRight(nudgeW).reduced(1, 0));
            value.setBounds(row);
        }

    private:
        double clampBpm(double v) const { return juce::jlimit(minBpm, maxBpm, v); }

        void commitText()
        {
            const auto text = value.getText().trim();
            if (text.isEmpty())
                return;
            if (!text.containsAnyOf("0123456789")) {
                refreshDisplay(); // unparsable: restore the current value
                return;
            }
            const double bpm = clampBpm((double)text.getFloatValue());
            if (onChange)
                onChange(bpm);
            value.setText(juce::String(juce::roundToInt(bpm)), juce::dontSendNotification);
        }

        void nudge(double delta)
        {
            if (getValue && onChange) {
                const double bpm = clampBpm(juce::roundToInt(getValue()) + delta);
                onChange(bpm);
            }
            refreshDisplay();
        }

        struct NudgeButton final : juce::Button
        {
            explicit NudgeButton(const juce::String& n) : juce::Button(n) {}
            void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
            {
                auto b = getLocalBounds().toFloat().reduced(0.5f);
                g.setColour(console::sectionHeader.brighter(pressed ? -0.1f : hovered ? 0.14f : 0.05f));
                g.fillRoundedRectangle(b, 4.0f);
                g.setColour(hovered ? console::blue : console::border);
                g.drawRoundedRectangle(b, 4.0f, 1.0f);
                g.setColour(hovered || pressed ? console::textBright : console::textDim);
                g.setFont(console::stripFont(13.0f, juce::Font::bold));
                g.drawText(getName(), b.toNearestInt(), juce::Justification::centred, false);
            }
        };

        juce::Label value;
        NudgeButton minus { "-" }, plus { "+" };
        juce::Rectangle<int> captionRect;
    };

    SonobusAudioProcessor& processor;
    PowerIcon power, sendsPower;
    juce::Slider bpm;
    BpmEntry bpmEntry;
    juce::ComboBox timeSigBox;
    StudioButton syncHost { {}, console::blue }, record { {}, console::blue };
    StudioButton sendRow { {}, console::blue };
    StudioButton preFaderButton { {}, console::amberSolo };
    StudioButton streamRow { {}, juce::Colour(0xff2ea67a) };
    StudioButton muteButton { "M", console::redMute };
    StudioButton streamButton { "STR", juce::Colour(0xff2ea67a) };
    StudioButton onButton { "ON", console::blue }, sndButton { "SND", console::amberSolo };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> powerAttach, syncAttach, recordAttach, sendsPowerAttach, sendAttach, streamRowAttach, muteAttach, streamBtnAttach, onAttach, sndAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> bpmAttach, gainAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> timeSigAttach;
};

// ---------------------------------------------------------------------------
// SharedReverbStrip
// ---------------------------------------------------------------------------
class SharedReverbStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 124;

    SharedReverbStrip(SonobusAudioProcessor& p, std::function<void()> openSharedReverbIn)
        : StripBase(juce::Colour(0xff39b5b0), width), processor(p), openSharedReverb(std::move(openSharedReverbIn))
    {
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Status"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerTag = "FX";
        footerName = TRANS("Shared Reverb");

        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
        addButton.onClick = [this] { openReverbPicker(addButton); };
        addAndMakeVisible(addButton);

        reverbSlot.slot = 0;
        reverbSlot.dragEnabled = false;
        reverbSlot.emptyHint = TRANS("+ Select reverb...");
        reverbSlot.updateTooltip();
        reverbSlot.onAdd = [this](int, juce::Component& anchor) { openReverbPicker(anchor); };
        reverbSlot.onOpenEditor = [this](int) { openSharedReverbPluginEditor(); };
        reverbSlot.onToggleBypass = [this](int, bool state) {
            processor.setSharedReverbBypassed(state);
            timerCallback();
        };
        reverbSlot.onContextMenu = [this](int, juce::Point<int> screenPos) {
            showReverbContextMenu(screenPos);
        };
        addAndMakeVisible(reverbSlot);

        status.setFont(console::stripFont(9.5f));
        status.setColour(juce::Label::textColourId, console::textDim);
        status.setJustificationType(juce::Justification::centredLeft);
        status.setMinimumHorizontalScale(0.85f);
        addAndMakeVisible(status);

        hostButton.setButtonText(TRANS("Host Reverb"));
        hostButton.setTooltip(TRANS("Start or stop hosting the shared reverb"));
        hostButton.setClickingTogglesState(false);
        hostButton.onClick = [this] { handleHostButton(); };
        addAndMakeVisible(hostButton);

        // Role-aware Sends section: host controls vs listener status
        sendMuteButton.setButtonText(TRANS("Mute Send"));
        sendMuteButton.setTooltip(TRANS("Mute shared reverb send to the room"));
        sendMuteButton.onClick = [this] {
            processor.setSharedReverbSendMuted(sendMuteButton.getToggleState());
        };
        addChildComponent(sendMuteButton);

        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            processor.setSharedReverbPreFader(preFaderButton.getToggleState());
        };
        addChildComponent(preFaderButton);

        listenerStatus.setFont(console::stripFont(10.0f));
        listenerStatus.setColour(juce::Label::textColourId, console::textDim);
        listenerStatus.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(listenerStatus);

        // Buttons section aligned with PeerStrip / SelfStreamStrip
        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        mute.onClick = [this] {
            processor.setSharedReverbHearEnabled(!mute.getToggleState());
        };
        fx.setButtonText("FX");
        fx.setClickingTogglesState(false);
        fx.setTooltip(TRANS("Open shared reverb setup"));
        fx.onClick = [this] {
            if (openSharedReverb)
                openSharedReverb();
        };
        addAndMakeVisible(mute);
        addAndMakeVisible(fx);

        panBar.setEnabled(false);
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 0.5);
        fader.setTitle(TRANS("Shared reverb wet level"));
        fader.onValueChange = [this] {
            processor.sharedReverbLevel = (float)fader.getValue();
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        startTimerHz(10);
        timerCallback();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 6, insertHeaderRect.getY(),
                                    insertHeaderRect.getWidth() - 27, bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2,
                            16, bands::insertHeader - 4);

        auto well = insertWellRect;
        if (well.getHeight() < 90) {
            well = well.reduced(4, 3);
            reverbSlot.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())));
            well.removeFromTop(2);
            status.setBounds(well.removeFromTop(juce::jmin(16, well.getHeight())));
            well.removeFromTop(2);
            hostButton.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())).reduced(2, 0));
        } else {
            well = well.reduced(4, 6);
            reverbSlot.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())));
            well.removeFromTop(5);
            status.setBounds(well.removeFromTop(juce::jmin(24, well.getHeight())));
            well.removeFromTop(5);
            hostButton.setBounds(well.removeFromTop(juce::jmin(22, well.getHeight())).reduced(2, 0));
        }

        sendsHeaderLabel.setBounds(sendsHeaderRect);
        sendMuteButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(6).withHeight(20));
        preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(30).withHeight(20));
        listenerStatus.setBounds(sendsWellRect.reduced(6, 4));

        auto buttonsArea = buttonsRect.reduced(7, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(17).reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerName = TRANS("Shared Reverb");
        addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
        reverbSlot.emptyHint = TRANS("+ Select reverb...");
        reverbSlot.updateTooltip();
        hostButton.setTooltip(TRANS("Start or stop hosting the shared reverb"));
        sendMuteButton.setButtonText(TRANS("Mute Send"));
        sendMuteButton.setTooltip(TRANS("Mute shared reverb send to the room"));
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        fx.setTooltip(TRANS("Open shared reverb setup"));
        fader.setTitle(TRANS("Shared reverb wet level"));
        timerCallback();
        repaint();
    }

private:
    class ReverbEditorWindow final : public juce::DocumentWindow
    {
    public:
        explicit ReverbEditorWindow(const juce::String& title)
            : juce::DocumentWindow(title, roomstyle::inkBg, closeButton)
        {
            setUsingNativeTitleBar(true);
            setAlwaysOnTop(true);
        }

        ~ReverbEditorWindow() override
        {
            clearContentComponent();
        }

        void closeButtonPressed() override { setVisible(false); }
    };

    void openSharedReverbPluginEditor()
    {
        processor.showSharedReverbPluginEditor([](auto& plugin) {
            auto* content = plugin.hasEditor() ? plugin.createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(plugin);
            auto editor = std::make_unique<ReverbEditorWindow>(plugin.getName());
            editor->setResizable(content->isResizable(), false);
            editor->setContentOwned(content, true);
            editor->centreWithSize(editor->getWidth(), editor->getHeight());
            return editor;
        });
    }

    void openReverbPicker(juce::Component& anchor)
    {
        const auto currentId = processor.getSharedReverbPluginIdentifier();
        const auto actionText = processor.hasSharedReverbPlugin() ? TRANS("Replace") : TRANS("Load");
        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        roomplugins::InlinePickerPopover::show(
            anchor,
            TRANS("Shared Reverb Plugin"),
            true,
            currentId,
            [safe](const juce::PluginDescription& desc,
                   std::shared_ptr<juce::AudioPluginFormatManager> formats,
                   roomplugins::InlinePickerPopover::DoneCallback done) {
                if (!safe) {
                    if (done)
                        done({});
                    return;
                }
                const double sampleRate = safe->processor.getSampleRate();
                const int blockSize = safe->processor.getCurrSamplesPerBlock();
                if (sampleRate <= 0.0 || blockSize <= 0) {
                    if (done)
                        done(TRANS("Audio device stopped."));
                    return;
                }
                if (!formats) {
                    formats = std::make_shared<juce::AudioPluginFormatManager>();
                    formats->addDefaultFormats();
                }
                formats->createPluginInstanceAsync(
                    desc, sampleRate, blockSize,
                    [safe, formats, desc, done = std::move(done)](
                        std::unique_ptr<juce::AudioPluginInstance> plugin,
                        const juce::String& error) mutable {
                        juce::ignoreUnused(formats);
                        if (!safe)
                            return;
                        if (!plugin) {
                            if (done)
                                done(error.isNotEmpty() ? error : TRANS("Could not load plugin."));
                            return;
                        }
                        const auto oldId = safe->processor.getSharedReverbPluginIdentifier();
                        const auto newId = desc.createIdentifierString();
                        if (!safe->processor.setSharedReverbPlugin(std::move(plugin))) {
                            if (done)
                                done(TRANS("The reverb plugin must support stereo input and output."));
                            return;
                        }
                        if (oldId != newId) {
                            safe->processor.setSharedReverbWetOnlyConfirmed(false);
                            safe->processor.setSharedReverbBypassed(false);
                        }
                        safe->timerCallback();
                        if (done)
                            done({});
                    });
            },
            actionText);
    }

    void handleHostButton()
    {
        if (!processor.hasSharedReverbPlugin()) {
            openReverbPicker(reverbSlot);
            return;
        }
        if (processor.isSharedReverbHosting()) {
            processor.requestSharedReverb(false);
            return;
        }
        if (processor.isSharedReverbWetOnlyConfirmed()) {
            processor.requestSharedReverb(true);
            return;
        }
        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        roomplugins::WetOnlyConfirmPopover::show(
            hostButton,
            processor.getSharedReverbPluginName(),
            [safe] {
                if (safe)
                    safe->openSharedReverbPluginEditor();
            },
            [safe] {
                if (!safe)
                    return;
                safe->processor.setSharedReverbWetOnlyConfirmed(true);
                safe->processor.requestSharedReverb(true);
            });
    }

    void showReverbContextMenu(juce::Point<int> screenPos)
    {
        if (!processor.hasSharedReverbPlugin())
            return;

        const bool wasBypassed = processor.isSharedReverbBypassed();
        juce::PopupMenu menu;
        menu.addItem(1, TRANS("Open Plugin UI"));
        menu.addItem(2, TRANS("Bypass"), true, wasBypassed);
        menu.addSeparator();
        menu.addItem(3, TRANS("Replace Plugin..."));
        menu.addItem(4, TRANS("Remove Plugin"));
        menu.addSeparator();
        menu.addItem(5, TRANS("Shared Reverb Setup..."));

        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, wasBypassed](int result) {
                if (!safe || result == 0)
                    return;
                switch (result) {
                    case 1:
                        safe->openSharedReverbPluginEditor();
                        break;
                    case 2:
                        safe->processor.setSharedReverbBypassed(!wasBypassed);
                        safe->timerCallback();
                        break;
                    case 3:
                        safe->openReverbPicker(safe->reverbSlot);
                        break;
                    case 4:
                        safe->processor.clearSharedReverbPlugin();
                        safe->timerCallback();
                        break;
                    case 5:
                        if (safe->openSharedReverb)
                            safe->openSharedReverb();
                        break;
                    default:
                        break;
                }
            });
    }

    void timerCallback() override
    {
        const bool hosting = processor.isSharedReverbHosting();
        const bool available = processor.isSharedReverbAvailable();
        const auto hostName = processor.getSharedReverbHost();
        const bool bypassed = processor.isSharedReverbBypassed();

        const auto* plugin = processor.getSharedReverbPlugin();
        const bool hasPlugin = plugin != nullptr;
        const juce::String pluginName = hasPlugin ? plugin->getName() : juce::String();
        bool editorOpen = false;
        if (plugin != nullptr) {
            if (auto* ed = plugin->getActiveEditor())
                if (auto* top = ed->getTopLevelComponent())
                    editorOpen = top->isVisible();
        }

        if (reverbSlot.occupied != hasPlugin
            || reverbSlot.bypassed != bypassed
            || reverbSlot.pluginName != pluginName
            || reverbSlot.editorOpen != editorOpen) {
            reverbSlot.occupied = hasPlugin;
            reverbSlot.bypassed = bypassed;
            reverbSlot.pluginName = pluginName;
            reverbSlot.editorOpen = editorOpen;
            reverbSlot.updateTooltip();
            reverbSlot.repaint();
        }

        juce::String statusText;
        if (hosting) {
            statusText = bypassed
                ? TRANS("Hosting") + juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed")
                : TRANS("Hosting");
        } else if (hostName.isNotEmpty()) {
            statusText = TRANS("Host:") + " " + hostName;
        } else if (available) {
            statusText = TRANS("Ready");
        } else {
            statusText = TRANS("Unavailable");
        }
        status.setText(statusText, juce::dontSendNotification);

        hostButton.setButtonText(hosting ? TRANS("Hosting") : TRANS("Host Reverb"));
        hostButton.setToggleState(hosting, juce::dontSendNotification);
        hostButton.setEnabled(available && (hosting || hostName.isEmpty()));

        // Role-aware sends band
        sendsHeaderLabel.setText(hosting ? TRANS("Host Send") : TRANS("Status"),
                                 juce::dontSendNotification);
        sendMuteButton.setVisible(hosting);
        preFaderButton.setVisible(hosting);
        listenerStatus.setVisible(!hosting);
        if (hosting) {
            sendMuteButton.setToggleState(processor.isSharedReverbSendMuted(), juce::dontSendNotification);
            preFaderButton.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
        } else {
            listenerStatus.setText(hostName.isNotEmpty()
                                       ? TRANS("Receiving")
                                       : (available ? TRANS("Room Idle") : TRANS("Offline")),
                                   juce::dontSendNotification);
        }

        mute.setToggleState(!processor.isSharedReverbHearEnabled(), juce::dontSendNotification);
        if (!fader.isMouseButtonDown(true)) {
            const float level = processor.sharedReverbLevel.get();
            if (std::abs((float)fader.getValue() - level) > 0.001f)
                fader.setValue(level, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(level), 1));
        }
        panPlate.setText("ST");

        const int meterKey = hosting ? 1 : 0;
        if (meterKey != lastMeterHosting) {
            lastMeterHosting = meterKey;
            auto& wanted = hosting ? processor.getSharedReverbHostMeterSource()
                                   : processor.getSharedReverbSendMeterSource();
            const int revChans = hosting ? 2 : 1;
            meter.setMeterSource(&wanted, revChans);
            setChannelMode(revChans);
        }
    }

    SonobusAudioProcessor& processor;
    std::function<void()> openSharedReverb;
    int lastMeterHosting = -1;
    juce::TextButton addButton;
    InsertSlotRow reverbSlot;
    juce::Label status;
    StudioButton hostButton { {}, console::blue };
    StudioButton sendMuteButton { {}, console::amberSolo };
    StudioButton preFaderButton { {}, console::amberSolo };
    juce::Label listenerStatus;
    StudioButton mute { "M", console::redMute };
    StudioButton fx { "FX", console::blue };
};

// ---------------------------------------------------------------------------
// MasterStrip
// ---------------------------------------------------------------------------
class MasterStrip final : public StripBase
{
public:
    static constexpr int width = 132;

    explicit MasterStrip(SonobusAudioProcessor& p)
        : StripBase(juce::Colour(0xffc9535b), width), processor(p)
    {
        insertHeaderLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Bus"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        footerTag = "M";
        footerName = TRANS("Master");

        busLabel.setText(TRANS("Stereo Bus"), juce::dontSendNotification);
        busLabel.setFont(console::stripFont(10.5f));
        busLabel.setColour(juce::Label::textColourId, console::textDim);
        busLabel.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(busLabel);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Main Receive Mute"));
        muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMainRecvMute, mute);
        addAndMakeVisible(mute);

        panBar.setEnabled(false);
        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Output Level"));
        fader.onValueChange = [this] {
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        wetAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramWet, fader);
        panPlate.setText("ST");
        meter.setMeterSource(&processor.getOutputMeterSource(), 2);
        setChannelMode(2);
    }

    void layoutContent() override
    {
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 6, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 12, bands::insertHeader);
        busLabel.setBounds(insertWellRect.reduced(6, 0).withTrimmedTop(8).withHeight(18));
        sendsHeaderLabel.setBounds(sendsHeaderRect);
        auto buttonsArea = buttonsRect.reduced(7, 4);
        mute.setBounds(buttonsArea.removeFromTop(19).reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Bus"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        footerName = TRANS("Master");
        busLabel.setText(TRANS("Stereo Bus"), juce::dontSendNotification);
        mute.setTooltip(TRANS("Main Receive Mute"));
        fader.setTitle(TRANS("Output Level"));
        repaint();
    }

private:
    SonobusAudioProcessor& processor;
    juce::Label busLabel;
    StudioButton mute { "M", console::redMute };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> wetAttach;
};

// ---------------------------------------------------------------------------
// View: peer bay (scrollable) + divider + pinned right bus bay
// ---------------------------------------------------------------------------
class View final : public juce::Component,
                   public juce::DragAndDropContainer,
                   private juce::Timer
{
public:
    static constexpr int busWidth = 20 + MetronomeStrip::width + 8 + SharedReverbStrip::width + 8 + MasterStrip::width;
    static constexpr int embeddedMinWidth = busWidth + 4 + 8 + SelfStreamStrip::width + 8;

    explicit View(SonobusAudioProcessor& p, std::function<void()> openSharedReverbFn = {},
                  std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : processor(p), openInsertsFn(std::move(openInsertsFnIn))
    {
        setLookAndFeel(&lookAndFeel);
        empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
        empty.setFont(console::stripFont(13.0f));
        empty.setColour(juce::Label::textColourId, console::textFaint);
        empty.setJustificationType(juce::Justification::centred);
        // the empty-state label belongs to the View (not the scrollable desk)
        // so it stays centred over the peer bay at any desk size
        addAndMakeVisible(empty);
        empty.setVisible(false);
        viewport.setViewedComponent(&desk, false);
        viewport.setScrollBarsShown(false, true, false, false);
        viewport.setScrollBarThickness(10);
        addAndMakeVisible(viewport);
        selfStrip = std::make_unique<SelfStreamStrip>(processor, openInsertsFn);
        desk.addAndMakeVisible(*selfStrip);
        metStrip = std::make_unique<MetronomeStrip>(processor);
        reverbStrip = std::make_unique<SharedReverbStrip>(processor, std::move(openSharedReverbFn));
        masterStrip = std::make_unique<MasterStrip>(processor);
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            busBay.addAndMakeVisible(*strip);
        addAndMakeVisible(busBay);
        refresh();
        // No fixed size is forced here: when embedded in a parent Component the
        // parent assigns the bounds and resized() lays everything out inside them.
        if (getWidth() == 0 || getHeight() == 0)
            setSize(940, 630);
        startTimerHz(20);
    }

    ~View() override
    {
        stopTimer();
        // peer strip insert windows close with their owning strips
        strips.clear();
        setLookAndFeel(nullptr);
    }

    // Re-applies every localizable static string after a language change.
    void refreshLocalizedText()
    {
        empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
        selfStrip->refreshLocalizedText();
        for (const auto& strip : strips)
            strip->refreshLocalizedText();
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            strip->refreshLocalizedText();
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::bg);
        // 4px dark vertical divider between the peer bay and the bus bay
        g.setColour(console::border);
        g.fillRect(dividerX, 0, 4, getHeight());
        g.setColour(juce::Colour(0x0dffffff));
        g.fillRect(dividerX + 3, 0, 1, getHeight());
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto busArea = area.removeFromRight(busWidth);
        dividerX = area.getRight() - 4;
        area.removeFromRight(4);
        viewport.setBounds(area);
        busBay.setBounds(busArea);
        // empty-state label centred over the peer bay
        empty.setBounds(area);
        layoutDesk();
        layoutBusBay();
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
                strips[i]->refresh(peers[i], (int)i);
            return;
        }
        std::vector<std::unique_ptr<PeerStrip>> ordered;
        for (size_t i = 0; i < peers.size(); ++i) {
            const auto& peer = peers[i];
            auto existing = std::find_if(strips.begin(), strips.end(), [&](const auto& strip) {
                return strip && strip->matches(peer);
            });
            if (existing != strips.end())
                ordered.push_back(std::move(*existing));
            else {
                ordered.push_back(std::make_unique<PeerStrip>(processor, peer, openInsertsFn));
                desk.addAndMakeVisible(*ordered.back());
            }
            ordered.back()->refresh(peer, (int)i);
        }
        strips = std::move(ordered);
        layoutDesk();
    }

    // Exact shared geometry for peer strips and bus strips: same top Y and
    // same height on both sides of the divider, so every horizontal band
    // (inserts/sends headers, colour bar, pan, buttons, fader, footer) aligns
    // to the exact pixel across the entire console. The horizontal scrollbar
    // inset is applied identically on both bays.
    int stripHeightForWidth(int deskContentWidth) const
    {
        const bool needsHBar = viewport.isHorizontalScrollBarShown()
            && deskContentWidth > viewport.getWidth();
        const int sbHeight = needsHBar ? viewport.getScrollBarThickness() : 0;
        // When embedded at compact heights the strips shrink (the fader band
        // absorbs the slack because it is the only flexible band); only at
        // window-scale heights do we enforce the comfortable minimum.
        const int available = viewport.getHeight() - sbHeight;
        if (available < bands::stripMinHeight)
            return juce::jmax(180, available);
        return available;
    }

    void layoutDesk()
    {
        constexpr int gap = 8;
        // the 'You (Stream)' strip is always pinned at the far left of the
        // console, ahead of every peer strip, even with zero remote peers
        const int contentWidth = gap + (1 + (int)strips.size()) * (PeerStrip::width + gap);
        const int stripHeight = stripHeightForWidth(contentWidth);
        int x = gap;
        selfStrip->setBounds(x, 0, SelfStreamStrip::width, stripHeight);
        x += SelfStreamStrip::width + gap;
        for (const auto& strip : strips) {
            strip->setBounds(x, 0, PeerStrip::width, stripHeight);
            x += PeerStrip::width + gap;
        }
        empty.setVisible(false); // self strip keeps the console meaningful even when empty
        desk.setSize(juce::jmax(x, viewport.getWidth()), stripHeight);
    }

    void layoutBusBay()
    {
        // busBay-local coordinates: strips start at x = padding, y = 0 so the
        // top of each bus strip aligns exactly with the peer strips (desk
        // children also start at y = 0 and both containers share the same
        // View-space top edge).
        constexpr int padding = 10;
        constexpr int gap = 8;
        const int deskContentWidth = gap + (1 + (int)strips.size()) * (PeerStrip::width + gap);
        const int stripHeight = stripHeightForWidth(deskContentWidth);
        int x = padding;
        metStrip->setBounds(x, 0, MetronomeStrip::width, stripHeight);
        x += MetronomeStrip::width + gap;
        reverbStrip->setBounds(x, 0, SharedReverbStrip::width, stripHeight);
        x += SharedReverbStrip::width + gap;
        masterStrip->setBounds(x, 0, MasterStrip::width, stripHeight);
    }

    roomstyle::RoomLookAndFeel lookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Component desk, busBay;
    juce::Viewport viewport;
    juce::Label empty;
    std::unique_ptr<SelfStreamStrip> selfStrip;
    std::unique_ptr<MetronomeStrip> metStrip;
    std::unique_ptr<SharedReverbStrip> reverbStrip;
    std::unique_ptr<MasterStrip> masterStrip;
    std::vector<std::unique_ptr<PeerStrip>> strips;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    int dividerX = 0;
};
} // namespace roommixer
