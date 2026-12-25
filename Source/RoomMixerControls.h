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

} // namespace roommixer
