#pragma once

// Studio One style console mixer for the SonoRoom room surface.
// Peer, Metronome, Shared Reverb and Master channels share one identical
// vertical strip chrome so every horizontal band lines up across the console.

#include "Metronome.h"
#include "RoomInsertHelpers.h"
#include "RoomPeerReceiveView.h"
#include "RoomStyle.h"
#include "RoomUndoActions.h"
#include "SonobusPluginProcessor.h"
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>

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
const juce::Colour textDim(0xff9da4b0);
const juce::Colour textFaint(0xff8a919e);
const juce::Colour plateText(0xff14161a);
const juce::Colour latencyWarn(0xffe6a832);  // > 0 samples, < 10 ms
const juce::Colour latencyHigh(0xffe86443);  // >= 10 ms
const juce::Colour ghostAccent(0xff6ee7ff);  // live-smooth ghost fader target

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
constexpr int insertHeader = 26;
constexpr int insertWell = 164;
constexpr int insertWellMin = 108;
constexpr int insertDividerGap = 6;
constexpr int insertsTotal = insertHeader + insertWell + insertDividerGap; // 196
constexpr int sendsHeader = 26;
constexpr int sendsWell = 60;
constexpr int sendsTotal = sendsHeader + sendsWell; // 86
constexpr int colorBar = 3;
constexpr int panSection = 62;
constexpr int buttonsSection = 30;
constexpr int footer = 44;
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
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        const bool on = getToggleState();
        if (isEnabled()) {
            if (pressed) {
                g.setColour(juce::Colour(0x28ffffff));
                g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
            } else if (hovered) {
                g.setColour(juce::Colour(0x18ffffff));
                g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
            }
        }
        auto area = getLocalBounds().toFloat();
        const float side = juce::jmin(12.5f, juce::jmin(area.getWidth(), area.getHeight()));
        area = area.withSizeKeepingCentre(side, side);
        auto colour = !isEnabled() ? console::textFaint
                      : on ? console::blue
                           : console::textDim;
        if ((hovered || pressed) && isEnabled() && !on)
            colour = colour.brighter(0.35f);
        const float thickness = 1.5f;
        const float cx = area.getCentreX();
        const float cy = area.getCentreY() + side * 0.06f;
        const float radius = side * 0.38f;
        juce::Path arc;
        // open arc with a gap at the top where the stem passes through
        arc.addCentredArc(cx, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.28f,
                          juce::MathConstants<float>::pi * 1.72f, true);
        g.setColour(colour);
        g.strokePath(arc, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine(cx, area.getY(), cx, cy + radius * 0.15f, thickness);
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }
};

// ---------------------------------------------------------------------------
// PresetIcon: compact 3-line preset menu icon button matching PowerIcon chrome.
// ---------------------------------------------------------------------------
class PresetIcon final : public juce::Button
{
public:
    PresetIcon() : juce::Button("presets")
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        if (pressed) {
            g.setColour(juce::Colour(0x28ffffff));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
        } else if (hovered) {
            g.setColour(juce::Colour(0x18ffffff));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
        }
        auto colour = !isEnabled() ? console::textFaint
                      : (hovered || pressed) ? console::textBright
                                             : console::textDim;
        g.setColour(colour);
        const auto iconBox = getLocalBounds().toFloat().withSizeKeepingCentre(11.0f, 9.0f);
        const float x = iconBox.getX();
        const float w = iconBox.getWidth();
        const float h = 1.4f;
        const float yTop = iconBox.getY();
        const float yBot = iconBox.getBottom() - h;
        const float yMid = (yTop + yBot) * 0.5f;
        g.fillRoundedRectangle(x, yTop, w, h, 0.7f);
        g.fillRoundedRectangle(x, yMid, w, h, 0.7f);
        g.fillRoundedRectangle(x, yBot, w * 0.65f, h, 0.7f);
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }
};

// ---------------------------------------------------------------------------
// AddIcon: compact plus glyph button matching PowerIcon / PresetIcon chrome.
// ---------------------------------------------------------------------------
class AddIcon final : public juce::Button
{
public:
    AddIcon() : juce::Button("add")
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        if (pressed) {
            g.setColour(juce::Colour(0x28ffffff));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
        } else if (hovered) {
            g.setColour(juce::Colour(0x18ffffff));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(3.0f), 2.5f);
        }
        auto colour = !isEnabled() ? console::textFaint
                      : (hovered || pressed) ? console::textBright
                                             : console::textDim;
        g.setColour(colour);
        const auto iconBox = getLocalBounds().toFloat().withSizeKeepingCentre(9.5f, 9.5f);
        const float stroke = 1.6f;
        const float cx = iconBox.getCentreX();
        const float cy = iconBox.getCentreY();
        juce::Path plus;
        plus.startNewSubPath(cx, iconBox.getY());
        plus.lineTo(cx, iconBox.getBottom());
        plus.startNewSubPath(iconBox.getX(), cy);
        plus.lineTo(iconBox.getRight(), cy);
        g.strokePath(plus, juce::PathStrokeType(stroke, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }
};

// ---------------------------------------------------------------------------
// StudioButton: compact rectangular Studio One console button.
// ---------------------------------------------------------------------------
class StudioButton final : public juce::Button
{
public:
    enum class Icon { none, mute, micMute };

    explicit StudioButton(const juce::String& label, juce::Colour activeColour = console::blue)
        : juce::Button(label), active(activeColour)
    {
        setClickingTogglesState(true);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void setIcon(Icon newIcon)
    {
        if (icon != newIcon) {
            icon = newIcon;
            repaint();
        }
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
        g.fillRoundedRectangle(bounds, 2.5f);
        g.setColour(on ? fill.darker(0.45f) : console::border);
        g.drawRoundedRectangle(bounds, 2.5f, 1.0f);
        // top highlight for a slight machined look
        g.setColour(juce::Colour(0x16ffffff));
        g.drawLine(bounds.getX() + 2.0f, bounds.getY() + 1.0f, bounds.getRight() - 2.0f, bounds.getY() + 1.0f, 1.0f);
        // Pick light text on dark active fills (e.g. redMute) for >= 5.6:1 contrast.
        const juce::Colour activeText = active.getPerceivedBrightness() < 0.55f
                                            ? juce::Colour(0xfff1eef8)
                                            : console::plateText;
        const juce::Colour fg = !isEnabled() ? console::textFaint : on ? activeText : console::textBright;
        g.setColour(fg);
        if (icon == Icon::mute) {
            const float s = juce::jmin(13.0f, bounds.getHeight() * 0.60f);
            roomstyle::RoomButton::drawIcon(g, on ? roomstyle::RoomButton::Icon::speakerMuted
                                                  : roomstyle::RoomButton::Icon::speaker,
                                            bounds.withSizeKeepingCentre(s, s), fg);
        } else if (icon == Icon::micMute) {
            const float s = juce::jmin(13.5f, bounds.getHeight() * 0.62f);
            roomstyle::RoomButton::drawIcon(g, on ? roomstyle::RoomButton::Icon::micMuted
                                                  : roomstyle::RoomButton::Icon::mic,
                                            bounds.withSizeKeepingCentre(s, s), fg);
        } else {
            g.setFont(console::stripFont(juce::jmin(11.0f, bounds.getHeight() * 0.58f), juce::Font::bold));
            g.drawFittedText(getButtonText(), bounds.toNearestInt().reduced(2, 0), juce::Justification::centred, 1);
        }
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }

private:
    juce::Colour active;
    Icon icon = Icon::none;
};

// ---------------------------------------------------------------------------
// ToolbarIconButton: crisp vector icon-only button for console toolbar
// actions (Undo, Redo, Insert height +/-).
// ---------------------------------------------------------------------------
class ToolbarIconButton final : public juce::Button
{
public:
    enum class Icon { undo, redo, minus, plus };

    explicit ToolbarIconButton(Icon iconIn) : juce::Button("toolbarIcon"), icon(iconIn)
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override
    {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        juce::Colour fill = console::well.brighter(0.05f);
        if (!isEnabled())
            fill = fill.withMultipliedAlpha(0.45f);
        else if (pressed)
            fill = console::sectionHeader.brighter(0.14f);
        else if (hovered)
            fill = console::sectionHeader.brighter(0.08f);
        g.setColour(fill);
        g.fillRoundedRectangle(b, 4.0f);
        g.setColour(hovered && isEnabled() ? console::blue.withAlpha(0.75f) : console::border);
        g.drawRoundedRectangle(b, 4.0f, 1.0f);

        const juce::Colour fg = !isEnabled() ? console::textFaint.withAlpha(0.45f)
                              : (hovered || pressed) ? juce::Colours::white
                                                     : console::textBright;
        g.setColour(fg);
        const auto box = b.withSizeKeepingCentre(13.0f, 13.0f);
        const float x = box.getX(), y = box.getY(), w = box.getWidth(), h = box.getHeight();
        const float cx = box.getCentreX(), cy = box.getCentreY();

        if (icon == Icon::undo || icon == Icon::redo) {
            const bool isUndo = (icon == Icon::undo);
            const float dir = isUndo ? 1.0f : -1.0f;
            // curved return arrow: Undo points left (↶), Redo points right (↷)
            juce::Path arc;
            const float endX = cx - dir * w * 0.34f;
            arc.startNewSubPath(endX, y + h * 0.36f);
            arc.lineTo(cx + dir * w * 0.08f, y + h * 0.36f);
            arc.cubicTo(cx + dir * w * 0.44f, y + h * 0.36f,
                        cx + dir * w * 0.44f, y + h * 0.80f,
                        cx + dir * w * 0.06f, y + h * 0.80f);
            arc.lineTo(cx - dir * w * 0.14f, y + h * 0.80f);
            g.strokePath(arc, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            // arrowhead at endX
            juce::Path head;
            head.startNewSubPath(endX + dir * w * 0.24f, y + h * 0.16f);
            head.lineTo(endX, y + h * 0.36f);
            head.lineTo(endX + dir * w * 0.24f, y + h * 0.56f);
            g.strokePath(head, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        } else if (icon == Icon::minus) {
            g.drawLine(x + w * 0.18f, cy, x + w * 0.82f, cy, 1.7f);
        } else if (icon == Icon::plus) {
            g.drawLine(x + w * 0.18f, cy, x + w * 0.82f, cy, 1.7f);
            g.drawLine(cx, y + h * 0.18f, cx, y + h * 0.82f, 1.7f);
        }

        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRoundedRectangle(b.reduced(1.0f), 3.0f, 2.0f);
        }
    }

private:
    Icon icon;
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
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setScrollWheelEnabled(false);
    }

    std::function<void(double startValue, double endValue)> onUserChangeCommitted;

    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f, 0.5f);
        const float midY = bounds.getCentreY();
        const float trackH = juce::jmin(10.0f, bounds.getHeight() - 2.0f);
        auto track = juce::Rectangle<float>(bounds.getX(), midY - trackH * 0.5f, bounds.getWidth(), trackH);
        g.setColour(console::border);
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(console::well);
        g.fillRoundedRectangle(track.reduced(1.0f), 1.5f);
        const float cx = track.getCentreX();
        // centre line
        g.setColour(console::textFaint);
        g.drawLine(cx, track.getY() - 2.0f, cx, track.getBottom() + 2.0f, 1.0f);
        if (isEnabled()) {
            const double proportion = valueToProportionOfLength(getValue());
            const float pos = (float)(bounds.getX() + proportion * bounds.getWidth());
            auto fill = juce::Rectangle<float>(juce::jmin(cx, pos), track.getY() + 1.0f,
                                               std::abs(pos - cx), track.getHeight() - 2.0f);
            if (fill.getWidth() > 0.5f) {
                g.setColour(console::blue);
                g.fillRoundedRectangle(fill, 1.0f);
            }
            // handle
            g.setColour(console::textBright);
            g.fillRoundedRectangle(pos - 1.5f, track.getY() - 1.0f, 3.0f, track.getHeight() + 2.0f, 1.0f);
        }
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStartValue = getValue();
        dragGestureActive = true;
        juce::Slider::mouseDown(e);
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        juce::Slider::mouseUp(e);
        if (dragGestureActive) {
            dragGestureActive = false;
            commitChange(dragStartValue, getValue());
        }
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        const double before = getValue();
        juce::Slider::mouseDoubleClick(e);
        dragGestureActive = false;
        commitChange(before, getValue());
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown()
            || key.getModifiers().isAltDown())
            return false;
        if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey
            || key == juce::KeyPress::homeKey || key == juce::KeyPress::endKey) {
            const double before = getValue();
            double next = before;
            if (key == juce::KeyPress::leftKey)
                next = before - 0.05;
            else if (key == juce::KeyPress::rightKey)
                next = before + 0.05;
            else if (key == juce::KeyPress::homeKey)
                next = -1.0;
            else if (key == juce::KeyPress::endKey)
                next = 1.0;
            next = juce::jlimit(getMinimum(), getMaximum(), next);
            if (std::abs(next - before) > 1.0e-9) {
                setValue(next, juce::sendNotificationSync);
                commitChange(before, next);
            }
            return true;
        }
        return false;
    }

private:
    void commitChange(double startValue, double endValue)
    {
        if (onUserChangeCommitted && std::abs(endValue - startValue) > 1.0e-9)
            onUserChangeCommitted(startValue, endValue);
    }

    double dragStartValue = 0.0;
    bool dragGestureActive = false;
};

// ---------------------------------------------------------------------------
// StudioFader: vertical console fader with custom painted groove, metallic
// silver cap with a dark centre notch, and dB scale ticks on the left.
// Double-click returns to the configured reset value.
// ---------------------------------------------------------------------------
class StudioFader final : public juce::Slider, private juce::Timer
{
public:
    StudioFader() : juce::Slider(juce::Slider::LinearVertical, juce::Slider::NoTextBox)
    {
        setMouseDragSensitivity(180);
        setScrollWheelEnabled(false);
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setSliderSnapsToMousePosition(snapToMouse);
        ghostModel.enabled = liveSmoothEnabled;
        ghostModel.durationMs = liveSmoothDurationMs;
    }

    ~StudioFader() override
    {
        // Always keep startedDragging()/stoppedDragging() strictly paired even
        // when the fader is destroyed while a drag or ghost glide is active.
        if (gestureActive) {
            gestureActive = false;
            stoppedDragging();
        }
    }

    std::function<void(double startValue, double endValue)> onUserChangeCommitted;

    void setSnapToMousePreference(bool /*snap*/)
    {
        // Console faders always use relative drag: pressing stays in place
        // and dragging vertically adjusts the fader without accidental jumps.
        snapToMouse = false;
        setSliderSnapsToMousePosition(false);
    }
    bool getSnapToMousePreference() const { return snapToMouse; }

    static double computeRelativeNorm(double startNorm, double dragStartY, double currentY, double trackLength) noexcept
    {
        const double denom = trackLength > 1.0 ? trackLength : 180.0;
        const double deltaNorm = (dragStartY - currentY) / denom;
        const double next = startNorm + deltaNorm;
        return next < 0.0 ? 0.0 : (next > 1.0 ? 1.0 : next);
    }

    void setLiveSmoothEnabled(bool enabled)
    {
        if (liveSmoothEnabled == enabled)
            return;
        liveSmoothEnabled = enabled;
        ghostModel.enabled = enabled;
        if (!enabled && ghostModel.gliding)
            cancelGhostGlide();
    }
    bool isLiveSmoothEnabled() const { return liveSmoothEnabled; }

    void setLiveSmoothDurationMs(int ms)
    {
        liveSmoothDurationMs = juce::jmax(0, ms);
        ghostModel.durationMs = liveSmoothDurationMs;
    }
    int getLiveSmoothDurationMs() const { return liveSmoothDurationMs; }

    bool isGhostGliding() const { return ghostModel.gliding; }

    void cancelGhostGlide()
    {
        stopTimer();
        ghostModel.cancel();
        ghostModel.currentNorm = valueToProportionOfLength(getValue());
        ghostModel.targetNorm = ghostModel.currentNorm;
        ghostModel.startNorm = ghostModel.currentNorm;
        repaint();
        // Commit any partial movement and end the host gesture cleanly so the
        // operator can undo back to the pre-glide level.
        commitGesture(true);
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

        // subtle tick marks on both sides of the groove (0 dB emphasised)
        static const float ticks[] = { 6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -36.0f, -48.0f };
        for (const float db : ticks) {
            const double gain = juce::Decibels::decibelsToGain<double>((double)db);
            if (gain < getMinimum() - 1e-6 || gain > getMaximum() + 1e-6)
                continue;
            const float y = positionForValue(gain, top, bottom);
            const bool unity = (db == 0.0f);
            const float len = unity ? 12.0f : 6.0f;
            g.setColour(unity ? console::textDim : console::textFaint);
            g.drawLine(cx - len, y, cx - 4.0f, y, 1.0f);
            g.drawLine(cx + 4.0f, y, cx + len, y, 1.0f);
        }

        // metallic silver-gray rectangular cap with dark centre notch
        const double proportion = valueToProportionOfLength(getValue());
        const float pos = bottom - (float)proportion * (bottom - top);
        const float ghostPos = bottom - (float)ghostModel.targetNorm * (bottom - top);
        const bool showGhost = ghostModel.gliding;
        const float capW = juce::jmin(capWidth, area.getWidth() - 4.0f);

        // translucent highlight bar between the real cap and the ghost target
        if (showGhost) {
            const float barTop = juce::jmin(pos, ghostPos);
            const float barHeight = std::abs(ghostPos - pos);
            if (barHeight > 0.5f) {
                g.setColour(console::ghostAccent.withAlpha(0.22f));
                g.fillRect(cx - 2.0f, barTop, 4.0f, barHeight);
            }
        }
        auto cap = juce::Rectangle<float>(cx - capW * 0.5f, pos - capHeight * 0.5f, capW, capHeight);
        juce::ColourGradient metal(juce::Colour(0xffe8eaee), cap.getX(), cap.getY(),
                                   juce::Colour(0xff9095a0), cap.getX(), cap.getBottom(), false);
        metal.addColour(0.42, juce::Colour(0xfff4f6fa));
        metal.addColour(0.55, juce::Colour(0xffc9ccd4));
        g.setGradientFill(metal);
        g.fillRoundedRectangle(cap, 2.0f);
        g.setColour(console::border);
        g.drawRoundedRectangle(cap, 2.0f, 1.0f);
        if (!isEnabled())
            g.fillAll(juce::Colour(0x661c1e22));
        // dark centre notch line
        g.setColour(juce::Colour(0xff2a2d33));
        g.fillRect(cap.getX() + 2.0f, pos - 1.0f, cap.getWidth() - 4.0f, 2.0f);
        g.setColour(juce::Colour(0x40ffffff));
        g.fillRect(cap.getX() + 2.0f, pos + 1.0f, cap.getWidth() - 4.0f, 1.0f);

        // translucent dashed ghost cap + chevron pointing from real to ghost
        if (showGhost) {
            auto ghostCap = juce::Rectangle<float>(cx - capW * 0.5f, ghostPos - capHeight * 0.5f, capW, capHeight);
            g.setColour(juce::Colour(0x336ee7ff));
            g.fillRoundedRectangle(ghostCap, 2.0f);
            juce::Path outline;
            outline.addRoundedRectangle(ghostCap, 2.0f);
            juce::Path dashed;
            const float dashes[] = { 3.0f, 2.0f };
            juce::PathStrokeType(1.5f).createDashedStroke(dashed, outline, dashes, 2);
            g.setColour(console::ghostAccent.withAlpha(0.75f));
            g.fillPath(dashed);
            const float dir = ghostPos < pos ? -1.0f : 1.0f;
            const float ay = pos + dir * (capHeight * 0.5f + 3.0f);
            juce::Path chev;
            chev.addTriangle(cx - 4.0f, ay, cx + 4.0f, ay, cx, ay + dir * 5.0f);
            g.setColour(console::ghostAccent.withAlpha(0.9f));
            g.fillPath(chev);
        }

        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
    }

    float positionForValue(double value, float top, float bottom) const
    {
        auto* self = const_cast<StudioFader*>(this);
        const double proportion = self->valueToProportionOfLength(value);
        return bottom - (float)proportion * (bottom - top);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (!isEnabled())
            return;
        grabKeyboardFocus();
        if (e.getNumberOfClicks() >= 2)
            return;
        // Stay in place on press; only vertical dragging adjusts the fader.
        dragStartY = e.position.y;
        dragMoved = false;
        if (liveSmoothEnabled) {
            dragStartNorm = ghostModel.gliding
                ? ghostModel.targetNorm
                : valueToProportionOfLength(getValue());
            return;
        }
        beginGesture(getValue());
        dragStartNorm = valueToProportionOfLength(getValue());
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!isEnabled())
            return;
        const double dy = dragStartY - (double)e.position.y;
        if (!dragMoved && std::abs(dy) < 1.5)
            return;
        dragMoved = true;
        const double trackLen = juce::jmax(120.0, (double)(trackBottom() - trackTop()));
        const double newNorm = computeRelativeNorm(dragStartNorm, dragStartY, (double)e.position.y, trackLen);
        if (liveSmoothEnabled) {
            if (!gestureActive && !ghostModel.gliding)
                beginGesture(getValue());
            ghostModel.currentNorm = valueToProportionOfLength(getValue());
            ghostModel.setTarget(ghostModel.currentNorm, newNorm);
            if (ghostModel.gliding) {
                lastTimerMs = juce::Time::getMillisecondCounterHiRes();
                startTimerHz(60);
            } else {
                stopTimer();
                commitGesture(true);
            }
            repaint();
            return;
        }
        if (!gestureActive) {
            beginGesture(getValue());
            dragStartY = e.position.y;
            dragStartNorm = valueToProportionOfLength(getValue());
        }
        setValue(proportionOfLengthToValue(newNorm), juce::sendNotificationSync);
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (liveSmoothEnabled)
            return; // glide keeps running; commit fires when the glide arrives
        commitGesture(true);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (!isEnabled())
            return;
        if (liveSmoothEnabled) {
            if (!isDoubleClickReturnEnabled()) {
                juce::Slider::mouseDoubleClick(e);
                return;
            }
            if (!gestureActive && !ghostModel.gliding)
                beginGesture(getValue());
            ghostModel.currentNorm = valueToProportionOfLength(getValue());
            ghostModel.setTarget(ghostModel.currentNorm,
                                 valueToProportionOfLength(getDoubleClickReturnValue()));
            if (ghostModel.gliding) {
                lastTimerMs = juce::Time::getMillisecondCounterHiRes();
                startTimerHz(60);
            } else {
                stopTimer();
                commitGesture(true);
            }
            repaint();
            return;
        }
        const double before = getValue();
        juce::Slider::mouseDoubleClick(e);
        gestureActive = false;
        if (onUserChangeCommitted)
            onUserChangeCommitted(before, getValue());
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto mods = key.getModifiers();
        if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
            return false;
        if (key == juce::KeyPress::escapeKey) {
            if (!liveSmoothEnabled || !ghostModel.gliding)
                return false;
            cancelGhostGlide();
            return true;
        }
        if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey
            || key == juce::KeyPress::pageUpKey || key == juce::KeyPress::pageDownKey
            || key == juce::KeyPress::homeKey || key == juce::KeyPress::endKey) {
            if (ghostModel.gliding)
                cancelGhostGlide();
            const double before = getValue();
            const double norm = valueToProportionOfLength(before);
            double next = before;
            if (key == juce::KeyPress::upKey)
                next = proportionOfLengthToValue(juce::jlimit(0.0, 1.0, norm + 0.02));
            else if (key == juce::KeyPress::downKey)
                next = proportionOfLengthToValue(juce::jlimit(0.0, 1.0, norm - 0.02));
            else if (key == juce::KeyPress::pageUpKey)
                next = proportionOfLengthToValue(juce::jlimit(0.0, 1.0, norm + 0.10));
            else if (key == juce::KeyPress::pageDownKey)
                next = proportionOfLengthToValue(juce::jlimit(0.0, 1.0, norm - 0.10));
            else if (key == juce::KeyPress::homeKey)
                next = getMinimum();
            else if (key == juce::KeyPress::endKey)
                next = getMaximum();
            next = juce::jlimit(getMinimum(), getMaximum(), next);
            if (std::abs(next - before) > 1.0e-12) {
                beginGesture(before);
                setValue(next, juce::sendNotificationSync);
                commitGesture(false);
            }
            return true;
        }
        return false;
    }

    static constexpr float capHeight = 14.0f;
    static constexpr float capWidth = 26.0f;

private:
    float trackTop() const { return capHeight * 0.5f; }
    float trackBottom() const { return (float)getHeight() - capHeight * 0.5f; }

    double proportionForY(float y) const
    {
        const float top = trackTop();
        const float bottom = trackBottom();
        if (bottom <= top)
            return 0.0;
        return juce::jlimit(0.0, 1.0, (double)(bottom - y) / (double)(bottom - top));
    }

    double valueForY(float y) const
    {
        auto* self = const_cast<StudioFader*>(this);
        return self->proportionOfLengthToValue(proportionForY(y));
    }

    void timerCallback() override
    {
        if (!liveSmoothEnabled) {
            stopTimer();
            return;
        }
        const double now = juce::Time::getMillisecondCounterHiRes();
        const double dt = lastTimerMs > 0.0 ? (now - lastTimerMs) : (1000.0 / 60.0);
        lastTimerMs = now;
        const double norm = ghostModel.advance(juce::jlimit(0.0, 100.0, dt));
        const double newVal = juce::jlimit(getMinimum(), getMaximum(), proportionOfLengthToValue(norm));
        if (std::abs(newVal - getValue()) > 1.0e-12)
            setValue(newVal, juce::sendNotificationSync);
        repaint();
        if (!ghostModel.gliding) {
            stopTimer();
            commitGesture(true);
        }
    }

    void beginGesture(double startValue)
    {
        dragStartValue = startValue;
        if (gestureActive)
            return;
        gestureActive = true;
        startedDragging();
        if (onDragStart)
            onDragStart();
    }

    void commitGesture(bool onlyIfChanged)
    {
        if (!gestureActive)
            return;
        gestureActive = false;
        stoppedDragging();
        if (onDragEnd)
            onDragEnd();
        const double endValue = getValue();
        if (onlyIfChanged && std::abs(endValue - dragStartValue) < 1.0e-12)
            return;
        if (onUserChangeCommitted)
            onUserChangeCommitted(dragStartValue, endValue);
    }

    roomundo::GhostFaderModel ghostModel;
    bool liveSmoothEnabled = false;
    int liveSmoothDurationMs = 1500;
    bool snapToMouse = false;
    bool gestureActive = false;
    bool dragMoved = false;
    double dragStartValue = 0.0;
    double dragStartY = 0.0;
    double dragStartNorm = 0.0;
    double lastTimerMs = 0.0;
};

// ---------------------------------------------------------------------------
// PeakMeter: vertical 1- or 2-channel peak meter with smooth decay and a
// high-contrast dB scale aligned to the bar range (+6 .. -60 dB).
// Reads either a raw peak float fed by the owner or a foleys::LevelMeterSource.
// ---------------------------------------------------------------------------
class PeakMeter final : public juce::Component,
                        public juce::SettableTooltipClient,
                        private juce::Timer
{
public:
    PeakMeter()
    {
        startTimerHz(30);
    }

    void refreshLocalizedText() {}

    std::function<void()> onResetClip;

    void setMeterSource(foleys::LevelMeterSource* newSource, int numChannels, int startChannel = 0)
    {
        const int newChannels = juce::jlimit(1, 2, numChannels);
        source = newSource;
        sourceStartChannel = juce::jmax(0, startChannel);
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

    void setShowGainReduction(bool show)
    {
        if (showGainReduction == show)
            return;
        showGainReduction = show;
        repaint();
    }
    bool isShowingGainReduction() const { return showGainReduction; }

    void setGainReductionDb(float grDb)
    {
        const float clamped = juce::jlimit(0.0f, 18.0f, std::abs(grDb));
        if (std::abs(clamped - gainReductionDb) > 0.01f) {
            gainReductionDb = clamped;
            if (isShowing())
                repaint();
        }
    }
    float getGainReductionDb() const { return gainReductionDb; }

    void setClipLatched(bool latched)
    {
        if (clipLatched == latched)
            return;
        clipLatched = latched;
        repaint();
    }
    bool isClipLatched() const { return clipLatched; }

    void paint(juce::Graphics& g) override
    {
        const auto layout = computeLayout();
        if (layout.barColumn.getWidth() <= 0.0f)
            return;

        // Right bar column: crisp border + dark well.
        g.setColour(console::border);
        g.fillRoundedRectangle(layout.barColumn, 2.0f);
        g.setColour(juce::Colour(0xff101114));
        g.fillRoundedRectangle(layout.barColumn.reduced(1.0f), 1.2f);

        if (layout.scaleArea.getWidth() > 0.0f)
            drawScale(g, layout);

        if (showGainReduction)
            drawGainReduction(g, layout.grLane);

        const auto barArea = layout.barArea;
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
            drawReferenceLines(g, layout);
            if (layout.showBarLabels) {
                g.setColour(juce::Colour(0xff6ec1ff));
                g.setFont(console::stripFont(9.5f, juce::Font::bold));
                auto lblL = layout.labelArea.withWidth(laneL.getWidth()).withX(laneL.getX()).toNearestInt();
                auto lblR = layout.labelArea.withWidth(laneR.getWidth()).withX(laneR.getX()).toNearestInt();
                g.drawFittedText("L", lblL, juce::Justification::centred, 1);
                g.drawFittedText("R", lblR, juce::Justification::centred, 1);
            }
        } else {
            drawChannel(g, barArea, 0);
            drawReferenceLines(g, layout);
            if (layout.showBarLabels) {
                g.setColour(juce::Colour(0xffc0c7d4));
                g.setFont(console::stripFont(9.5f, juce::Font::bold));
                g.drawFittedText("M", layout.labelArea.toNearestInt(), juce::Justification::centred, 1);
            }
        }

        if (!layout.clipBadge.isEmpty()) {
            g.setColour(juce::Colour(0xffc92a2a));
            g.fillRoundedRectangle(layout.clipBadge, 2.0f);
            g.setColour(juce::Colour(0xffffffff));
            g.setFont(console::stripFont(juce::jmin(9.0f, juce::jmax(6.0f, layout.clipBadge.getHeight() * 0.85f)),
                                         juce::Font::bold));
            const bool wide = layout.clipBadge.getWidth() >= 26.0f;
            g.drawFittedText(wide ? "CLIP" : "!", layout.clipBadge.toNearestInt(),
                             juce::Justification::centred, 1);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (isClipVisible() && clipBadgeHitBounds().contains(e.position)) {
            setClipLatched(false);
            if (onResetClip)
                onResetClip();
            repaint();
        }
    }

private:
    struct Layout
    {
        juce::Rectangle<float> bounds;
        juce::Rectangle<float> scaleArea;
        juce::Rectangle<float> barColumn;
        juce::Rectangle<float> barArea;
        juce::Rectangle<float> grLane;
        juce::Rectangle<float> labelArea;
        juce::Rectangle<float> clipBadge;
        bool showBarLabels = false;
    };

    bool isClipVisible() const
    {
        if (clipLatched)
            return true;
        for (int ch = 0; ch < channels; ++ch) {
            if (juce::Decibels::gainToDecibels(level[ch], -60.0f) >= 0.0f)
                return true;
        }
        return false;
    }

    juce::Rectangle<float> clipBadgeHitBounds() const
    {
        auto inner = getLocalBounds().toFloat().reduced(1.5f);
        const float badgeH = juce::jmin(12.0f, inner.getHeight() * 0.35f);
        return inner.withHeight(juce::jmax(24.0f, badgeH));
    }

    Layout computeLayout() const
    {
        Layout layout;
        layout.bounds = getLocalBounds().toFloat().reduced(0.5f);
        auto section = layout.bounds;
        const float width = layout.bounds.getWidth();
        const float scaleWidth = width >= 42.0f ? 34.0f
                               : (width >= 24.0f ? std::floor(width * (34.0f / 56.0f)) : 0.0f);
        if (scaleWidth > 0.0f)
            layout.scaleArea = section.removeFromLeft(scaleWidth);
        layout.barColumn = section;
        auto inner = layout.barColumn.reduced(1.0f);
        if (isClipVisible()) {
            const float badgeH = juce::jmin(12.0f, inner.getHeight() * 0.35f);
            layout.clipBadge = inner.removeFromTop(badgeH).reduced(1.0f, 1.0f);
        }
        constexpr float barLabelHeight = 13.0f;
        layout.showBarLabels = inner.getHeight() > barLabelHeight + 8.0f;
        layout.barArea = layout.showBarLabels ? inner.withTrimmedBottom(barLabelHeight) : inner;
        layout.labelArea = layout.showBarLabels ? inner.withTop(layout.barArea.getBottom())
                                                : juce::Rectangle<float>();
        if (showGainReduction && layout.barArea.getWidth() > 0.0f) {
            const float grWidth = juce::jmin(5.0f, juce::jmax(3.0f, layout.barArea.getWidth() * 0.28f));
            layout.grLane = layout.barArea.removeFromLeft(grWidth);
            if (layout.barArea.getWidth() > 0.0f)
                layout.barArea.removeFromLeft(1.0f);
        }
        return layout;
    }

    void drawGainReduction(juce::Graphics& g, juce::Rectangle<float> lane)
    {
        if (lane.isEmpty())
            return;
        g.setColour(juce::Colour(0xff0c0d10));
        g.fillRect(lane);
        const float frac = juce::jlimit(0.0f, 1.0f, gainReductionDb / 18.0f);
        if (frac > 0.001f) {
            auto fill = lane.withHeight(lane.getHeight() * frac);
            juce::ColourGradient grad(console::latencyWarn, lane.getX(), lane.getY(),
                                      console::latencyHigh, lane.getX(), lane.getBottom(), false);
            g.setGradientFill(grad);
            g.fillRect(fill);
        }
        g.setColour(console::border.brighter(0.10f));
        g.drawRect(lane, 1.0f);
    }

    static float fractionForDb(float db)
    {
        return juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 66.0f); // +6 .. -60 dB window
    }

    void drawScale(juce::Graphics& g, const Layout& layout) const
    {
        const float barHeight = layout.barArea.getHeight();
        if (barHeight <= 0.0f)
            return;
        const float top = layout.barArea.getY();
        const float bottom = layout.barArea.getBottom();
        const auto yForDb = [&](float db) {
            return bottom - fractionForDb(db) * barHeight;
        };

        // Always draw ticks for every marking; 0 dB is the bright anchor.
        static const float tickDbs[] = { 6.0f, 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -36.0f, -48.0f, -60.0f };
        const float tickRight = layout.barColumn.getX();
        for (const float db : tickDbs) {
            const float y = yForDb(db);
            if (db == 0.0f) {
                g.setColour(juce::Colour(0xffffffff));
                g.fillRect(tickRight - 5.0f, y - 0.75f, 5.0f, 1.5f);
            } else {
                g.setColour(juce::Colour(0xff8a92a0));
                g.fillRect(tickRight - 4.0f, y - 0.5f, 4.0f, 1.0f);
            }
        }

        constexpr float labelHeight = 12.0f;
        const float minSpacing = labelHeight + 1.0f;
        const float step6 = barHeight * (6.0f / 66.0f);
        const float step12 = barHeight * (12.0f / 66.0f);
        const float labelWidth = juce::jmax(1.0f, layout.scaleArea.getWidth() - 5.0f);
        g.setFont(console::stripFont(10.0f, juce::Font::bold));

        const auto drawLabel = [&](float db) {
            const float y = yForDb(db);
            float rectY = y - labelHeight * 0.5f;
            // Clamp inside the component so 0 dB stays centred on its tick
            // even when the bar starts near the top edge; keep the bottom
            // inside barArea so it never collides with the L/R/M labels.
            rectY = juce::jlimit(layout.bounds.getY(),
                                 juce::jmax(layout.bounds.getY(), bottom - labelHeight),
                                 rectY);
            const juce::String text = db > 0.0f ? "+" + juce::String((int)db)
                                                : juce::String((int)db);
            g.setColour(db == 0.0f ? juce::Colour(0xffffffff) : juce::Colour(0xffd0d5df));
            g.drawFittedText(text,
                             juce::Rectangle<float>(layout.scaleArea.getX(), rectY, labelWidth, labelHeight).toNearestInt(),
                             juce::Justification::centredRight, 1, 0.92f);
        };

        if (step6 >= minSpacing) {
            for (const float db : tickDbs)
                drawLabel(db);
        } else if (step12 >= minSpacing) {
            drawLabel(0.0f);
            if (step6 >= minSpacing)
                drawLabel(-6.0f);
            drawLabel(-12.0f);
            drawLabel(-24.0f);
            drawLabel(-36.0f);
            drawLabel(-48.0f);
            drawLabel(-60.0f);
        } else {
            drawLabel(0.0f);
            if (2.0f * step12 >= minSpacing)
                drawLabel(-24.0f);
            if (step12 >= minSpacing)
                drawLabel(-48.0f);
            if (5.0f * step12 >= minSpacing)
                drawLabel(-60.0f);
        }
    }

    void drawReferenceLines(juce::Graphics& g, const Layout& layout) const
    {
        const auto& area = layout.barArea;
        if (area.getHeight() <= 0.0f)
            return;
        const auto yForDb = [&](float db) {
            return area.getBottom() - fractionForDb(db) * area.getHeight();
        };
        const auto line = [&](float db, juce::Colour colour) {
            g.setColour(colour);
            g.fillRect(area.getX(), yForDb(db) - 0.5f, area.getWidth(), 1.0f);
        };
        line(-24.0f, juce::Colour(0x22ffffff));
        line(-12.0f, juce::Colour(0x22ffffff));
        line(0.0f, juce::Colour(0x66ffffff));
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
            if (source && ch < channels) {
                const int srcCh = sourceStartChannel + ch;
                if (srcCh < source->getNumChannels())
                    target = juce::jmax(source->getMaxLevel(srcCh), source->getRMSLevel(srcCh));
            }
            else if (!source) {
                if (ch == 0) {
                    target = rawPeak;
                    rawPeak = 0.0f;
                } else if (ch < channels) {
                    target = rawPeakR;
                    rawPeakR = 0.0f;
                }
            }
            if (target >= 1.0f && !clipLatched) {
                clipLatched = true;
                changed = true;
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
    int sourceStartChannel = 0;
    int channels = 1;
    float level[2] = { 0.0f, 0.0f };
    float hold[2] = { 0.0f, 0.0f };
    float rawPeak = 0.0f;
    float rawPeakR = 0.0f;
    bool showGainReduction = false;
    float gainReductionDb = 0.0f;
    bool clipLatched = false;
};

// ---------------------------------------------------------------------------
// LufsReadoutPlate: full-width integrated loudness readout with click-to-reset.
// Two-row layout when tall enough, compact single-row layout otherwise.
// ---------------------------------------------------------------------------
class LufsReadoutPlate final : public juce::Component, public juce::SettableTooltipClient
{
public:
    LufsReadoutPlate()
    {
        setTooltip(TRANS("Integrated Loudness (INT LUFS) - click to reset"));
    }

    void refreshLocalizedText()
    {
        setTooltip(TRANS("Integrated Loudness (INT LUFS) - click to reset"));
    }

    void setIntegratedLufs(float lufs)
    {
        if (lufs == integratedLufs || (std::isnan(lufs) && std::isnan(integratedLufs)))
            return;
        integratedLufs = lufs;
        repaint();
    }

    std::function<void()> onResetLufs;

    void mouseMove(const juce::MouseEvent&) override
    {
        if (!hover) {
            hover = true;
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hover) {
            hover = false;
            setMouseCursor(juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent&) override
    {
        if (onResetLufs)
            onResetLufs();
    }

    void paint(juce::Graphics& g) override
    {
        const auto box = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(hover ? juce::Colour(0xff222630) : juce::Colour(0xff14161b));
        g.fillRoundedRectangle(box, 3.0f);
        g.setColour(hover ? console::blue.withAlpha(0.75f) : console::border);
        g.drawRoundedRectangle(box, 3.0f, 1.0f);

        const bool valid = std::isfinite(integratedLufs) && integratedLufs > -70.0f;
        juce::String valueText = "--.-";
        juce::Colour valueColour = juce::Colour(0xff8b93a2);
        if (valid) {
            if (integratedLufs >= 0.05f)
                valueText = "+" + juce::String::formatted("%.1f", integratedLufs);
            else
                valueText = juce::String::formatted("%.1f", integratedLufs);
            if (integratedLufs < -14.0f)
                valueColour = juce::Colour(0xfff5f7fb);
            else if (integratedLufs <= -9.0f)
                valueColour = juce::Colour(0xffffbe4d);
            else
                valueColour = juce::Colour(0xffff6259);
        }

        const juce::Colour headerColour(0xffaeb6c4);
        if (getHeight() >= 30) {
            auto rows = getLocalBounds().reduced(4, 1);
            auto topRow = rows.removeFromTop(13);
            g.setFont(console::stripFont(9.5f, juce::Font::bold));
            g.setColour(headerColour);
            g.drawFittedText("INT LUFS", topRow, juce::Justification::centred, 1, 1.0f);
            g.setFont(console::stripFont(14.0f, juce::Font::bold));
            g.setColour(valueColour);
            g.drawFittedText(valueText, rows, juce::Justification::centred, 1, 0.9f);
        } else {
            auto row = getLocalBounds().reduced(4, 0);
            auto left = row.removeFromLeft(32);
            g.setFont(console::stripFont(9.5f, juce::Font::bold));
            g.setColour(headerColour);
            g.drawFittedText("LUFS", left, juce::Justification::centredLeft, 1, 1.0f);
            g.setFont(console::stripFont(12.5f, juce::Font::bold));
            g.setColour(valueColour);
            g.drawFittedText(valueText, row, juce::Justification::centredRight, 1, 0.9f);
        }
    }

private:
    float integratedLufs = -std::numeric_limits<float>::infinity();
    bool hover = false;
};

// ---------------------------------------------------------------------------
// ValuePlate: small recessed readout (dB / pan / status text).
// ---------------------------------------------------------------------------
class ValuePlate final : public juce::Component, public juce::SettableTooltipClient
{
public:
    ValuePlate()
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    std::function<void()> onDoubleClick;
    void setText(const juce::String& text) { if (text != content) { content = text; repaint(); } }
    void mouseDoubleClick(const juce::MouseEvent&) override { if (onDoubleClick) onDoubleClick(); }
    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
            if (onDoubleClick)
                onDoubleClick();
            return true;
        }
        return false;
    }
    void paint(juce::Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(console::border);
        g.fillRoundedRectangle(bounds, 2.5f);
        g.setColour(console::well);
        g.fillRoundedRectangle(bounds.reduced(1.0f), 1.8f);
        g.setColour(console::textBright);
        g.setFont(console::stripFont(9.0f));
        g.drawFittedText(content, bounds.toNearestInt().reduced(2, 0), juce::Justification::centred, 1);
        if (roomstyle::shouldDrawFocusRing(*this)) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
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
            return 36;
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
        const float r = 2.2f;
        const float d = r * 2.0f;
        float textLeft = pill.getX() + 3.0f;

        if (isMono) {
            const float cx = pill.getX() + 5.5f;
            g.drawEllipse(cx - r, cy - r, d, d, 1.0f);
            textLeft = cx + r + 2.0f;
        } else {
            const float cx1 = pill.getX() + 5.0f;
            const float cx2 = cx1 + 3.0f;
            g.drawEllipse(cx1 - r, cy - r, d, d, 1.0f);
            g.drawEllipse(cx2 - r, cy - r, d, d, 1.0f);
            textLeft = cx2 + r + 2.0f;
        }

        const juce::String text = isMono ? "MONO"
                                : (numChannels == 2 ? "ST" : (juce::String(numChannels) + "CH"));
        g.setFont(console::stripFont(9.5f, juce::Font::bold));
        auto textArea = pill.withLeft(textLeft).withTrimmedRight(2.0f).toNearestInt();
        g.drawFittedText(text, textArea, juce::Justification::centred, 1);
    }

private:
    int numChannels = 0;
};

} // namespace roommixer
