#pragma once

// Studio One style console mixer for the SonoRoom room surface.
// Peer, Metronome, Shared Reverb and Master channels share one identical
// vertical strip chrome so every horizontal band lines up across the console.

#include "Metronome.h"
#include "RoomPeerReceiveView.h"
#include "SonobusPluginProcessor.h"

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
constexpr int embeddedMinHeight = fixedHeight - insertWell + 40 + 100;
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
            insertWellHeight = juce::jmax(40, insertWellHeight - (90 - faderSlack));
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
// InsertSlotRow: one compact row in the inserts well for a peer strip.
// Clickable power glyph toggles bypass; clicking the name opens the
// peer's plugin window.
// ---------------------------------------------------------------------------
class InsertSlotRow final : public juce::Component
{
public:
    InsertSlotRow() { setInterceptsMouseClicks(true, false); }

    std::function<void(int, bool)> onToggleBypass;
    std::function<void(int)> onOpen;
    int slot = -1;
    bool occupied = false;
    bool bypassed = false;
    juce::String pluginName;

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().reduced(3, 0);
        if (!occupied) {
            // Studio One style: empty slots stay a clean recessed well, only a
            // subtle hover hint shows that clicking opens the insert window.
            if (isMouseOver()) {
                g.setColour(juce::Colour(0x0affffff));
                g.fillRect(getLocalBounds());
            }
            return;
        }
        // power glyph
        auto powerArea = juce::Rectangle<float>((float)bounds.getX(), (float)bounds.getY() + 3.0f, 14.0f, 14.0f);
        const juce::Colour glyph = bypassed ? console::textFaint : console::blue;
        const float cx = powerArea.getCentreX();
        const float cy = powerArea.getCentreY() + 0.5f;
        const float radius = 4.6f;
        juce::Path arc;
        arc.addCentredArc(cx, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.28f,
                          juce::MathConstants<float>::pi * 1.72f, true);
        g.setColour(glyph);
        g.strokePath(arc, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine(cx, powerArea.getY() + 0.5f, cx, cy + 1.0f, 1.3f);
        g.setColour(bypassed ? console::textDim : console::textBright);
        g.setFont(console::stripFont(10.5f));
        g.drawFittedText(pluginName, bounds.withTrimmedLeft(18), juce::Justification::centredLeft, 1);
        if (isMouseOver()) {
            g.setColour(juce::Colour(0x0affffff));
            g.fillRect(getLocalBounds());
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (!occupied) {
            if (onOpen)
                onOpen(slot);
            return;
        }
        if (e.x < 20) {
            if (onToggleBypass)
                onToggleBypass(slot, !bypassed);
        } else if (onOpen) {
            onOpen(slot);
        }
    }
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
        : StripBase(juce::Colour(0xffd8be4e), width), processor(p), target(peer.insert), openInsertsFn(std::move(openInsertsFnIn))
    {
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        // power glyph is lit while any insert is active; clicking it when lit
        // bypasses everything, clicking it when dark re-engages the chain.
        // State is derived from the chain in refreshSlots(), not from clicks.
        bypassAll.setClickingTogglesState(false);
        bypassAll.onClick = [this] {
            const bool makeBypassed = bypassAll.getToggleState(); // lit means active: bypass all
            if (auto insert = target.lock())
                for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
                    insert->setBypassed(i, makeBypassed);
            refreshSlots();
        };
        addAndMakeVisible(bypassAll);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add or manage insert plugins"));
        addButton.onClick = [this] { openInsertWindow(); };
        addAndMakeVisible(addButton);
        fx.setClickingTogglesState(false);
        // read-only status indicator: lit while shared reverb is active in the
        // room. Per-peer sends into the shared reverb are not a mixer control.
        sendPower.setClickingTogglesState(false);
        sendPower.setInterceptsMouseClicks(false, false);
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        addAndMakeVisible(sendPower);
        for (int i = 0; i < rowsToShow; ++i) {
            rows[(size_t)i].slot = i;
            rows[(size_t)i].onToggleBypass = [this](int slot, bool state) {
                if (auto insert = target.lock())
                    insert->setBypassed(slot, state);
                refreshSlots();
            };
            rows[(size_t)i].onOpen = [this](int) { openInsertWindow(); };
            addAndMakeVisible(rows[(size_t)i]);
        }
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
        fx.setTooltip(TRANS("Open insert plugins"));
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
        refreshSlots();
    }

    void layoutContent() override
    {
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 16, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 42, bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        auto well = insertWellRect.reduced(4, 3);
        const int rowHeight = juce::jmax(14, well.getHeight() / rowsToShow);
        for (int i = 0; i < rowsToShow; ++i)
            rows[(size_t)i].setBounds(rowOf(well, i, rowHeight));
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

    void refreshSlots()
    {
        const auto insert = target.lock();
        const auto slots = insert ? insert->getSlots() : std::array<roompeerreceive::Insert::SlotStatus, roompeerreceive::Insert::capacity> {};
        bool anyActive = false;
        for (int i = 0; i < rowsToShow; ++i) {
            const auto& slot = slots[(size_t)i];
            rows[(size_t)i].occupied = slot.plugin != nullptr;
            rows[(size_t)i].bypassed = slot.bypassed;
            rows[(size_t)i].pluginName = slot.plugin ? slot.plugin->getName() : juce::String();
            rows[(size_t)i].repaint();
            if (slot.plugin && !slot.bypassed)
                anyActive = true;
        }
        bypassAll.setToggleState(anyActive, juce::dontSendNotification);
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
        addButton.setTooltip(TRANS("Add or manage insert plugins"));
        sendPower.setTooltip(TRANS("Shared reverb active in the room"));
        mute.setTooltip(TRANS("Mute"));
        solo.setTooltip(TRANS("Solo"));
        fx.setTooltip(TRANS("Open insert plugins"));
        fader.setTitle(TRANS("Level"));
        sendStatus.setText(TRANS("Shared Reverb"), juce::dontSendNotification);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        repaint();
    }

private:
    static constexpr int rowsToShow = 7;
    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    juce::TextButton addButton;
    InsertSlotRow rows[rowsToShow];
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
        : StripBase(juce::Colour(0xff34d399), width), processor(p), openInsertsFn(std::move(openInsertsFnIn))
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
                    insert->setBypassed(i, makeBypassed);
            refreshSlots();
        };
        addAndMakeVisible(bypassAll);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Add or manage insert plugins"));
        addButton.onClick = [this] { openInsertWindow(); };
        addAndMakeVisible(addButton);
        for (int i = 0; i < rowsToShow; ++i) {
            rows[(size_t)i].slot = i;
            rows[(size_t)i].onToggleBypass = [this](int slot, bool state) {
                if (auto insert = processor.getSelfStreamInsert().lock())
                    insert->setBypassed(slot, state);
                refreshSlots();
            };
            rows[(size_t)i].onOpen = [this](int) { openInsertWindow(); };
            addAndMakeVisible(rows[(size_t)i]);
        }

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
        fx.setTooltip(TRANS("Open insert plugins"));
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
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 42, bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        auto well = insertWellRect.reduced(4, 3);
        const int rowHeight = juce::jmax(14, well.getHeight() / rowsToShow);
        for (int i = 0; i < rowsToShow; ++i)
            rows[(size_t)i].setBounds(rowOf(well, i, rowHeight));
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
        addButton.setTooltip(TRANS("Add or manage insert plugins"));
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        mute.setTooltip(TRANS("Mute in stream"));
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        fx.setTooltip(TRANS("Open insert plugins"));
        fader.setTitle(TRANS("Level"));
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

    void refreshSlots()
    {
        const auto insert = processor.getSelfStreamInsert().lock();
        const auto slots = insert ? insert->getSlots() : std::array<roompeerreceive::Insert::SlotStatus, roompeerreceive::Insert::capacity> {};
        bool anyActive = false;
        for (int i = 0; i < rowsToShow; ++i) {
            const auto& slot = slots[(size_t)i];
            rows[(size_t)i].occupied = slot.plugin != nullptr;
            rows[(size_t)i].bypassed = slot.bypassed;
            rows[(size_t)i].pluginName = slot.plugin ? slot.plugin->getName() : juce::String();
            rows[(size_t)i].repaint();
            if (slot.plugin && !slot.bypassed)
                anyActive = true;
        }
        bypassAll.setToggleState(anyActive, juce::dontSendNotification);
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
        refreshSlots();
    }

    static constexpr int rowsToShow = 7;
    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    juce::TextButton addButton;
    InsertSlotRow rows[rowsToShow];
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
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerTag = "FX";
        footerName = TRANS("Shared Reverb");

        power.setTooltip(TRANS("Host the shared reverb"));
        // hosting state is owned by the processor and mirrored by the timer,
        // so these buttons must not toggle themselves on click
        power.setClickingTogglesState(false);
        power.onClick = [this] { toggleHosting(); };
        addAndMakeVisible(power);
        addButton.setButtonText("+");
        addButton.setTooltip(TRANS("Open shared reverb setup"));
        addButton.onClick = [this] { if (openSharedReverb) openSharedReverb(); };
        addAndMakeVisible(addButton);

        pluginRow.setInterceptsMouseClicks(true, false);
        pluginRow.onClick = [this] { if (openSharedReverb) openSharedReverb(); };
        addAndMakeVisible(pluginRow);
        status.setFont(console::stripFont(9.5f));
        status.setColour(juce::Label::textColourId, console::textDim);
        status.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(status);
        setup.setButtonText(TRANS("Setup"));
        setup.setClickingTogglesState(false);
        setup.onClick = [this] { if (openSharedReverb) openSharedReverb(); };
        addAndMakeVisible(setup);

        sendRow.setButtonText(TRANS("Send"));
        sendRow.setTooltip(TRANS("Send shared reverb to the room"));
        sendRow.onClick = [this] {
            processor.setSharedReverbSendMuted(!sendRow.getToggleState());
        };
        addAndMakeVisible(sendRow);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            processor.setSharedReverbPreFader(preFaderButton.getToggleState());
        };
        addAndMakeVisible(preFaderButton);
        sendsPower.setTooltip(TRANS("Send shared reverb to the room"));
        sendsPower.setClickingTogglesState(false);
        sendsPower.onClick = [this] {
            processor.setSharedReverbSendMuted(!processor.isSharedReverbSendMuted());
        };
        addAndMakeVisible(sendsPower);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        mute.onClick = [this] {
            processor.setSharedReverbHearEnabled(!mute.getToggleState());
        };
        onButton.setButtonText("ON");
        onButton.setTooltip(TRANS("Host the shared reverb"));
        onButton.setClickingTogglesState(false);
        onButton.onClick = [this] { toggleHosting(); };
        for (auto* b : { &mute, &onButton })
            addAndMakeVisible(b);

        panBar.setEnabled(false);
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 0.5);
        fader.setTitle(TRANS("Shared reverb wet level"));
        fader.onValueChange = [this] {
            processor.sharedReverbLevel = (float)fader.getValue();
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        meter.setMeterSource(&processor.getSharedReverbSendMeterSource(), 1);
        setChannelMode(1);
        startTimerHz(10);
        timerCallback();
    }

    void layoutContent() override
    {
        power.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 3, 16, bands::insertHeader - 6);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 21, insertHeaderRect.getY(), insertHeaderRect.getWidth() - 42, bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 19, insertHeaderRect.getY() + 2, 16, bands::insertHeader - 4);
        auto well = insertWellRect.reduced(8, 6);
        pluginRow.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())));
        well.removeFromTop(2);
        status.setBounds(well.removeFromTop(juce::jmin(30, well.getHeight())));
        well.removeFromTop(2);
        setup.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())));
        sendsPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getY() + 2, 16, bands::sendsHeader - 4);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 21, sendsHeaderRect.getY(), sendsHeaderRect.getWidth() - 24, bands::sendsHeader);
        sendRow.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(6).withHeight(20));
        preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(30).withHeight(20));
        auto buttonsArea = buttonsRect.reduced(7, 4);
        auto row1 = buttonsArea.removeFromTop(19);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        onButton.setBounds(row1.reduced(1, 0));
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerName = TRANS("Shared Reverb");
        power.setTooltip(TRANS("Host the shared reverb"));
        addButton.setTooltip(TRANS("Open shared reverb setup"));
        setup.setButtonText(TRANS("Setup"));
        sendRow.setButtonText(TRANS("Send"));
        sendRow.setTooltip(TRANS("Send shared reverb to the room"));
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        sendsPower.setTooltip(TRANS("Send shared reverb to the room"));
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        onButton.setTooltip(TRANS("Host the shared reverb"));
        fader.setTitle(TRANS("Shared reverb wet level"));
        repaint();
    }

private:
    void toggleHosting()
    {
        if (processor.getSharedReverbPlugin() && processor.isSharedReverbAvailable())
            processor.requestSharedReverb(!processor.isSharedReverbHosting());
        else if (openSharedReverb)
            openSharedReverb();
    }

    void timerCallback() override
    {
        const bool hosting = processor.isSharedReverbHosting();
        power.setToggleState(hosting, juce::dontSendNotification);
        onButton.setToggleState(hosting, juce::dontSendNotification);
        const auto* plugin = processor.getSharedReverbPlugin();
        pluginRow.pluginName = plugin ? plugin->getName() : TRANS("Select plugin...");
        pluginRow.hasPlugin = plugin != nullptr;
        pluginRow.repaint();
        juce::String statusText;
        if (hosting)
            statusText = TRANS("Hosting");
        else if (processor.getSharedReverbHost().isNotEmpty())
            statusText = TRANS("Host:") + " " + processor.getSharedReverbHost();
        else if (processor.isSharedReverbAvailable())
            statusText = TRANS("Ready");
        else
            statusText = TRANS("Unavailable");
        status.setText(statusText, juce::dontSendNotification);
        sendRow.setToggleState(!processor.isSharedReverbSendMuted(), juce::dontSendNotification);
        sendsPower.setToggleState(!processor.isSharedReverbSendMuted(), juce::dontSendNotification);
        sendsPower.setEnabled(processor.isSharedReverbAvailable());
        preFaderButton.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
        preFaderButton.setEnabled(hosting);
        mute.setToggleState(!processor.isSharedReverbHearEnabled(), juce::dontSendNotification);
        if (!fader.isMouseButtonDown(true)) {
            const float level = processor.sharedReverbLevel.get();
            if (std::abs((float)fader.getValue() - level) > 0.001f)
                fader.setValue(level, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(level), 1));
        }
        panPlate.setText("ST");
        auto& wanted = hosting ? processor.getSharedReverbHostMeterSource() : processor.getSharedReverbSendMeterSource();
        const int revChans = hosting ? 2 : 1;
        meter.setMeterSource(&wanted, revChans);
        setChannelMode(revChans);
    }

    struct PluginRow final : juce::Component
    {
        std::function<void()> onClick;
        juce::String pluginName;
        bool hasPlugin = false;
        void paint(juce::Graphics& g) override
        {
            auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            g.setColour(console::border);
            g.fillRect(bounds);
            g.setColour(console::well.brighter(0.06f));
            g.fillRect(bounds.reduced(1.0f));
            g.setColour(hasPlugin ? console::textBright : console::textDim);
            g.setFont(console::stripFont(10.0f));
            g.drawFittedText(pluginName, bounds.toNearestInt().reduced(4, 0), juce::Justification::centred, 1);
        }
        void mouseDown(const juce::MouseEvent&) override { if (onClick) onClick(); }
    };

    SonobusAudioProcessor& processor;
    std::function<void()> openSharedReverb;
    PowerIcon power, sendsPower;
    juce::TextButton addButton;
    PluginRow pluginRow;
    juce::Label status;
    StudioButton setup { {}, console::blue };
    StudioButton sendRow { {}, console::blue };
    StudioButton preFaderButton { {}, console::amberSolo };
    StudioButton mute { "M", console::redMute };
    StudioButton onButton { "ON", console::blue };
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
class View final : public juce::Component, private juce::Timer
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
