// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <JuceHeader.h>

#include "SonoLookAndFeel.h"

// "Dark room" palette shared by the simple room surface and the dialogs that
// hang off it (soundboard, sample editor, audio settings). Deep violet-tinged
// blacks, one violet accent, green for the active speaker, red for destructive
// or muted states.
namespace roomstyle
{
// ---------------------------------------------------------------------------
// "Dark room" palette: deep violet-tinged blacks, one violet accent,
// green for the active speaker, red for destructive/muted states.
// ---------------------------------------------------------------------------
const Colour inkBg(0xff12101a);        // window background
const Colour inkGlow(0xff241c38);      // radial ambience glow
const Colour surface(0xff1e1a2b);      // tile / control bar surface
const Colour surfaceHigh(0xff272135);  // hovered / raised surface
const Colour edge(0x1fffffff);         // subtle hairline divider on dark
const Colour edgeControl(0xff7a7190);  // interactive control outline (>= 3:1 on inkBg/surface)
const Colour textPrimary(0xfff1eef8);
const Colour textSecondary(0xff9b93ad);
const Colour textMuted(0xff8f87a6);    // >= 4.5:1 on surface/inkBg
const Colour violetAccent(0xff9d86e0); // primary action, meter
const Colour violetDeep(0xff6147ad);   // primary button fill (normal, 6.1:1 vs textPrimary)
const Colour violetDeepHover(0xff6c51ba); // primary button fill (hover, 5.2:1 vs textPrimary)
const Colour focusRing(0xffb59ff2);    // keyboard focus ring (>= 2px)
const Colour latencyWarn(0xffe6a832);  // plugin latency < 10 ms accent
const Colour latencyHigh(0xffe86443);  // plugin latency >= 10 ms accent
const Colour latencyBadgeText(0xff14161a); // high-contrast text on latency badges
const Colour greenSpeak(0xff40c98a);   // active speaker
const Colour redDestruct(0xffe0585f);  // leave, muted accents
const Colour redMutedText(0xffff8089);
const Colour fieldBg(0xff1a1626);

inline Font roomFont(float height, int style = Font::plain)
{
    return Font(FontOptions(height, style));
}

// ---------------------------------------------------------------------------
// Desktop/web :focus-visible behaviour. Mouse clicks never show a keyboard
// focus ring; keyboard focus changes (Tab / Shift+Tab) do. The tracker lives
// for the lifetime of the message loop (DeletedAtShutdown) and is absent in
// headless tests where no MessageManager exists.
// ---------------------------------------------------------------------------
class FocusVisibleTracker final : private juce::MouseListener,
                                  private juce::FocusChangeListener,
                                  private juce::DeletedAtShutdown
{
public:
    static FocusVisibleTracker* getOrCreate()
    {
        if (juce::MessageManager::getInstanceWithoutCreating() == nullptr)
            return nullptr;
        if (instance == nullptr)
            instance = new FocusVisibleTracker();
        return instance;
    }

    ~FocusVisibleTracker() override
    {
        juce::Desktop::getInstance().removeGlobalMouseListener(this);
        juce::Desktop::getInstance().removeFocusChangeListener(this);
        if (instance == this)
            instance = nullptr;
    }

    bool isKeyboardFocusVisible() const { return keyboardFocusVisible; }

private:
    FocusVisibleTracker()
    {
        juce::Desktop::getInstance().addGlobalMouseListener(this);
        juce::Desktop::getInstance().addFocusChangeListener(this);
    }

    void mouseDown(const juce::MouseEvent&) override { noteMouseEvent(); }
    void mouseUp(const juce::MouseEvent&) override { noteMouseEvent(); }

    void noteMouseEvent()
    {
        lastMouseEventMs = juce::Time::getMillisecondCounter();
        if (keyboardFocusVisible) {
            keyboardFocusVisible = false;
            if (auto* focused = Component::getCurrentlyFocusedComponent())
                focused->repaint();
        }
    }

    void globalFocusChanged(Component* focusedComponent) override
    {
        if (focusedComponent == nullptr) {
            keyboardFocusVisible = false;
            return;
        }
        const bool recentMouse = juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()
                                 || (juce::Time::getMillisecondCounter() - lastMouseEventMs) <= 150;
        keyboardFocusVisible = !recentMouse;
        if (keyboardFocusVisible)
            focusedComponent->repaint();
    }

    static inline FocusVisibleTracker* instance = nullptr;
    bool keyboardFocusVisible = false;
    juce::uint32 lastMouseEventMs = 0;
};

inline bool shouldDrawFocusRing(const Component& c)
{
    if (!c.hasKeyboardFocus(true))
        return false;
    auto* tracker = FocusVisibleTracker::getOrCreate();
    return tracker != nullptr && tracker->isKeyboardFocusVisible();
}

// ---------------------------------------------------------------------------
// Look and feel for the simple room surface.
// ---------------------------------------------------------------------------
class RoomLookAndFeel : public SonoLookAndFeel
{
public:
    RoomLookAndFeel()
    {
        setColour(TextButton::textColourOffId, textPrimary);
        setColour(TextButton::textColourOnId, textPrimary);
        setColour(TextButton::buttonOnColourId, surface);
        setColour(PopupMenu::backgroundColourId, Colour(0xff221d31));
        // dark tooltips so they read on the room surface
        setColour(TooltipWindow::backgroundColourId, Colour(0xf22c2740));
        setColour(TooltipWindow::textColourId, textPrimary);
        setColour(TooltipWindow::outlineColourId, Colour(0x2effffff));
        setColour(PopupMenu::textColourId, textPrimary);
        setColour(PopupMenu::highlightedBackgroundColourId, Colour(0xff352c4e));
        setColour(PopupMenu::highlightedTextColourId, textPrimary);

        // Generic controls on room surfaces share these so dialogs using the
        // look and feel (audio settings, soundboard dialogs) match the room
        // without per-component colour juggling.
        setColour(ResizableWindow::backgroundColourId, inkBg);
        setColour(Label::textColourId, textSecondary);
        setColour(Label::textWhenEditingColourId, textPrimary);
        setColour(TextButton::buttonColourId, surfaceHigh);
        setColour(ToggleButton::textColourId, textSecondary);
        setColour(ToggleButton::tickColourId, violetAccent);
        setColour(ToggleButton::tickDisabledColourId, textMuted);
        setColour(ComboBox::backgroundColourId, surface);
        setColour(ComboBox::textColourId, textPrimary);
        setColour(ComboBox::outlineColourId, edgeControl);
        setColour(ComboBox::arrowColourId, textSecondary);
        setColour(TextEditor::backgroundColourId, fieldBg);
        setColour(TextEditor::textColourId, textPrimary);
        setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
        setColour(TextEditor::highlightedTextColourId, textPrimary);
        setColour(TextEditor::outlineColourId, edgeControl);
        setColour(TextEditor::focusedOutlineColourId, focusRing);
        setColour(CaretComponent::caretColourId, violetAccent);
        setColour(Slider::backgroundColourId, surface);
        setColour(Slider::trackColourId, violetAccent);
        setColour(Slider::thumbColourId, Colour(0xfff4f0ff));
        setColour(Slider::textBoxTextColourId, textPrimary);
        setColour(Slider::textBoxBackgroundColourId, fieldBg);
        setColour(Slider::textBoxOutlineColourId, edge);
        setColour(ListBox::backgroundColourId, surface);
        setColour(ListBox::outlineColourId, edgeControl);
        setColour(ListBox::textColourId, textSecondary);
        setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));
        setColour(DrawableButton::textColourId, textSecondary);
        setColour(DrawableButton::textColourOnId, textPrimary);

        // CallOutBox chrome follows the room surfaces when it hosts one of
        // the restyled dialogs.
        getCurrentColourScheme().setUIColour(ColourScheme::UIColour::widgetBackground, surface);
        getCurrentColourScheme().setUIColour(ColourScheme::UIColour::windowBackground, inkBg);
        getCurrentColourScheme().setUIColour(ColourScheme::UIColour::outline, edge);
        using Meter = foleys::LevelMeter;
        setColour(Meter::lmBackgroundColour, Colours::transparentBlack);
        setColour(Meter::lmMeterBackgroundColour, surface);
        setColour(Meter::lmMeterOutlineColour, Colours::transparentBlack);
        setColour(Meter::lmTicksColour, textMuted);
        setColour(Meter::lmMeterGradientLowColour, greenSpeak);
        setColour(Meter::lmMeterGradientMidColour, violetAccent);
        setColour(Meter::lmMeterGradientMaxColour, redDestruct);
        updateMeterGradients();
    }

    Typeface::Ptr getTypefaceForFont(const Font& font) override
    {
        // Always system-native typefaces in the simple room; CJK resolves to
        // the platform default (PingFang / Microsoft JhengHei), which is a
        // large part of the intended native feel. Deliberately bypasses the
        // bundled GoNotoKurrent fallback in SonoLookAndFeel.
        if (font.getTypefaceName() == Font::getDefaultSansSerifFontName() && languageCode.startsWith("zh")) {
            Font f(font);
#if JUCE_MAC
            f.setTypefaceName("PingFang TC");
#elif JUCE_WINDOWS
            f.setTypefaceName("Microsoft JhengHei");
#else
            f.setTypefaceName("Noto Sans CJK TC");
#endif
            if (auto typeface = Typeface::createSystemTypefaceFor(f))
                return typeface;
        }
        return LookAndFeel_V4::getTypefaceForFont(font);
    }

    void drawMenuBarBackground(Graphics& g, int, int, bool, MenuBarComponent&) override
    {
        g.fillAll(inkBg);
    }

    // Fallback flat-pill renderer; most buttons on the surface are RoomButtons
    // which paint themselves.
    void drawButtonBackground(Graphics& g, Button& button, const Colour& colour,
                              bool hovered, bool pressed) override
    {
        auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(!button.isEnabled() ? colour.withMultipliedAlpha(0.4f)
                   : pressed ? colour.brighter(0.12f) : hovered ? colour.brighter(0.06f) : colour);
        g.fillRoundedRectangle(bounds, bounds.getHeight() * 0.5f);
        if (shouldDrawFocusRing(button)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(bounds.reduced(1.0f), bounds.getHeight() * 0.5f, 2.0f);
        }
    }

    void fillTextEditorBackground(Graphics& g, int width, int height, TextEditor& editor) override
    {
        g.setColour(editor.findColour(TextEditor::backgroundColourId));
        g.fillRoundedRectangle(juce::Rectangle<float>(0.5f, 0.5f, width - 1.0f, height - 1.0f), 10.0f);
    }

    void drawTextEditorOutline(Graphics& g, int width, int height, TextEditor& editor) override
    {
        const bool focused = editor.hasKeyboardFocus(true);
        g.setColour(editor.findColour(focused ? TextEditor::focusedOutlineColourId : TextEditor::outlineColourId));
        g.drawRoundedRectangle(juce::Rectangle<float>(0.5f, 0.5f, width - 1.0f, height - 1.0f), 10.0f,
                               focused ? 2.0f : 1.0f);
    }

    void drawLinearSlider(Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          const Slider::SliderStyle style, Slider& slider) override
    {
        if (style == Slider::Rotary || style == Slider::RotaryHorizontalDrag
            || style == Slider::RotaryVerticalDrag || style == Slider::RotaryHorizontalVerticalDrag) {
            SonoLookAndFeel::drawLinearSlider(g, x, y, width, height,
                                              sliderPos, minSliderPos, maxSliderPos, style, slider);
            return;
        }
        const bool vertical = slider.isVertical();
        const float cx = vertical ? x + width * 0.5f : jlimit((float)x, (float)(x + width), sliderPos);
        const float cy = vertical ? jlimit((float)y, (float)(y + height), sliderPos) : y + height * 0.5f;
        const auto track = vertical ? juce::Rectangle<float>(cx - 1.5f, (float)y, 3.0f, (float)height)
                                    : juce::Rectangle<float>((float)x, cy - 1.5f, (float)width, 3.0f);
        const auto fill = vertical ? track.withTop(cy) : track.withWidth(cx - x);
        g.setColour(Colour(0x2affffff));
        g.fillRoundedRectangle(track, 1.5f);
        if ((vertical ? fill.getHeight() : fill.getWidth()) > 0.5f) {
            g.setColour(violetAccent.withAlpha(slider.isEnabled() ? 1.0f : 0.4f));
            g.fillRoundedRectangle(fill, 1.5f);
        }
        g.setColour(Colour(0x55000000));
        g.fillEllipse(cx - 6.0f, cy - 5.0f, 12.0f, 12.0f);
        g.setColour(Colour(0xfff4f0ff).withAlpha(slider.isEnabled() ? 1.0f : 0.5f));
        g.fillEllipse(cx - 5.0f, cy - 6.0f, 10.0f, 10.0f);
        if (shouldDrawFocusRing(slider)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(juce::Rectangle<float>((float)x, (float)y, (float)width, (float)height).reduced(1.5f),
                                   jmin(6.0f, jmin((float)width, (float)height) * 0.5f), 2.0f);
        }
    }

    int getSliderThumbRadius(Slider&) override { return 5; }

    // Pill-shaped combo boxes: fully rounded caps, 1px hairline outline,
    // subtle hover/down states, centred chevron on the right.
    void drawComboBox(Graphics& g, int width, int height, bool isButtonDown,
                      int /*buttonX*/, int /*buttonY*/, int /*buttonW*/, int /*buttonH*/, ComboBox& box) override
    {
        auto bounds = juce::Rectangle<float>(0.5f, 0.5f, width - 1.0f, height - 1.0f);
        const float radius = height * 0.5f;
        const bool enabled = box.isEnabled();
        const bool hovered = box.isMouseOver();
        const bool open = box.isPopupActive();
        float alpha = enabled ? 1.0f : 0.45f;

        auto fill = surface.interpolatedWith(surfaceHigh, isButtonDown || open ? 1.0f : hovered ? 0.55f : 0.0f);
        g.setColour(fill.withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(bounds, radius);

        Colour outline = edgeControl;
        if (open)
            outline = violetAccent.withAlpha(0.85f);
        else if (hovered)
            outline = edgeControl.brighter(0.12f);
        g.setColour(outline.withMultipliedAlpha(alpha));
        g.drawRoundedRectangle(bounds, radius, 1.0f);
        if (shouldDrawFocusRing(box)) {
            g.setColour(focusRing.withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds.reduced(1.0f), radius - 1.0f, 2.0f);
        }

        // chevron centred in the right inset zone
        const float arrowCx = width - 16.0f;
        const float arrowCy = height * 0.5f;
        Path chevron;
        const float hw = 4.5f, hh = 2.8f;
        chevron.startNewSubPath(arrowCx - hw, arrowCy - hh * 0.5f);
        chevron.lineTo(arrowCx, arrowCy + hh * 0.5f);
        chevron.lineTo(arrowCx + hw, arrowCy - hh * 0.5f);
        g.setColour(box.findColour(ComboBox::arrowColourId).withMultipliedAlpha(enabled ? 1.0f : 0.4f));
        g.strokePath(chevron, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
    }

    void positionComboBoxText(ComboBox& box, Label& label) override
    {
        // inset the text off the pill caps: 13px left, 27px right for the arrow
        label.setBounds(13, 1, box.getWidth() - 13 - 27, box.getHeight() - 2);
        label.setFont(roomFont(jmin(15.0f, box.getHeight() * 0.6f)));
    }
};

// Lightweight 3-layer rounded-rect soft shadow (zero image allocation, zero CPU blur).
inline void drawSoftShadow(Graphics& g, juce::Rectangle<float> bounds, float radius, float spread, Point<float> offset,
                           Colour colour)
{
    const float baseAlpha = colour.getFloatAlpha();
    const auto base = bounds.translated(offset.x, offset.y);
    const float spreads[3] = {spread, spread * 0.55f, spread * 0.25f};
    const float weights[3] = {0.16f, 0.26f, 0.40f};
    for (int i = 0; i < 3; ++i) {
        const float s = spreads[i];
        g.setColour(colour.withAlpha(baseAlpha * weights[i]));
        g.fillRoundedRectangle(base.expanded(s), radius + s);
    }
}

// ---------------------------------------------------------------------------
// Smooth-animated push button. Handles its own hover/press fade so state
// changes never snap. Runs its 60 Hz timer only while transitioning.
// ---------------------------------------------------------------------------
class RoomButton : public TextButton, private Timer
{
public:
    using Timer::isTimerRunning;
    enum class Style { primary, ghost, pill, danger };

    explicit RoomButton(Style styleIn = Style::pill) : style(styleIn)
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void setAccentColour(Colour c) { accent = c; repaint(); }

    void mouseEnter(const MouseEvent& e) override
    {
        TextButton::mouseEnter(e);
        setTargetState(isEnabled(), targetPress > 0.5f && isEnabled());
    }

    void mouseExit(const MouseEvent& e) override
    {
        TextButton::mouseExit(e);
        setTargetState(false, targetPress > 0.5f && isEnabled() && e.mods.isAnyMouseButtonDown());
    }

    void mouseDown(const MouseEvent& e) override
    {
        TextButton::mouseDown(e);
        if (isEnabled())
            setTargetState(true, true);
    }

    void mouseUp(const MouseEvent& e) override
    {
        TextButton::mouseUp(e);
        setTargetState(isEnabled() && getLocalBounds().toFloat().contains(e.position), false);
    }

    void enablementChanged() override
    {
        TextButton::enablementChanged();
        if (!isEnabled())
            setTargetState(false, false);
    }

    void visibilityChanged() override
    {
        TextButton::visibilityChanged();
        if (!isVisible()) {
            stopTimer();
            targetHover = 0.0f;
            targetPress = 0.0f;
            hover = 0.0f;
            hoverSpin = 0.0f;
            press = 0.0f;
        }
    }

    void paintButton(Graphics& g, bool /*hovered*/, bool /*pressed*/) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const float radius = style == Style::ghost ? 8.0f : bounds.getHeight() * 0.5f;
        const float depth = press * 0.5f; // pressed: shift down half a pixel
        bounds = bounds.translated(0.0f, depth);

        const float alpha = isEnabled() ? 1.0f : 0.45f;

        if (style == Style::primary) {
            auto fill = violetDeep.interpolatedWith(violetDeepHover, hover).darker(press * 0.08f);
            drawSoftShadow(g, bounds, radius, 5.0f, {0.0f, 3.0f}, Colour(0x66000000));
            g.setColour(fill.withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(bounds, radius);
        } else if (style == Style::danger) {
            g.setColour(Colour(0x2ae0585f).withMultipliedAlpha(alpha * (1.0f + hover * 0.8f)));
            g.fillRoundedRectangle(bounds, radius);
            g.setColour(Colour(0x66e0585f).withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds, radius, 1.0f);
        } else if (style == Style::pill) {
            if (activeDanger) {
                g.setColour(Colour(0x30e0585f).withMultipliedAlpha(alpha * (1.0f + hover * 0.5f)));
                g.fillRoundedRectangle(bounds, radius);
                g.setColour(Colour(0x88e0585f).withMultipliedAlpha(alpha));
                g.drawRoundedRectangle(bounds, radius, 1.0f);
            } else if (activeWarning) {
                g.setColour(latencyWarn.withAlpha(0.20f + hover * 0.10f).withMultipliedAlpha(alpha));
                g.fillRoundedRectangle(bounds, radius);
                g.setColour(latencyWarn.withAlpha(0.78f * alpha));
                g.drawRoundedRectangle(bounds, radius, 1.0f);
            } else {
                g.setColour(surface.interpolatedWith(surfaceHigh, hover).withMultipliedAlpha(alpha));
                g.fillRoundedRectangle(bounds, radius);
                g.setColour(edgeControl.withMultipliedAlpha(alpha));
                g.drawRoundedRectangle(bounds, radius, 1.0f);
            }
        } else { // ghost
            if (hover > 0.02f) {
                g.setColour(Colour(0x14ffffff).withMultipliedAlpha(hover * alpha));
                g.fillRoundedRectangle(bounds, radius);
            }
        }

        if (shouldDrawFocusRing(*this)) {
            g.setColour(focusRing.withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds.reduced(1.0f), jmax(2.0f, radius - 1.0f), 2.0f);
        }

        const Colour textColour = style == Style::ghost ? textSecondary.interpolatedWith(textPrimary, hover)
                                  : (style == Style::danger || activeDanger) ? redMutedText
                                  : activeWarning                            ? latencyWarn.brighter(0.25f)
                                                                             : textPrimary;
        g.setColour(textColour.withMultipliedAlpha(alpha));
        g.setFont(roomFont(getHeight() >= 40 ? 15.5f : 14.0f, Font::bold));

        if (iconOnly) {
            const float iconSize = jmin(19.0f, jmax(13.0f, jmin(bounds.getWidth(), bounds.getHeight()) * 0.56f));
            Graphics::ScopedSaveState rotateState(g);
            if (icon == Icon::gear || icon == Icon::refresh)
                g.addTransform(AffineTransform::rotation(hoverSpin * 0.5f, bounds.getCentreX(), bounds.getCentreY()));
            const auto iconColour =
                (style == Style::danger || activeDanger) ? redMutedText.interpolatedWith(Colours::white, hover * 0.15f)
                : activeWarning
                    ? latencyWarn.brighter(0.25f).interpolatedWith(Colours::white, hover * 0.15f)
                    : (style == Style::ghost ? textSecondary.interpolatedWith(textPrimary, hover) : textPrimary);
            drawIcon(g, icon, juce::Rectangle<float>(bounds.getCentreX() - iconSize * 0.5f,
                                               bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize),
                     iconColour.withMultipliedAlpha(alpha));
            if (badgeCount > 0)
                drawBadge(g, bounds);
            return;
        }
        auto textArea = bounds.reduced(6.0f, 0.0f);
        float textWidth = textArea.getWidth();
        if (icon != Icon::none) {
            const float iconSize = 16.0f;
            const float gap = 7.0f;
            const float total = iconSize + gap + GlyphArrangement::getStringWidth(g.getCurrentFont(), getButtonText());
            float ix = bounds.getCentreX() - total * 0.5f;
            drawIcon(g, icon, juce::Rectangle<float>(ix, bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize), textColour.withMultipliedAlpha(alpha));
            // text hugs the icon with a fixed gap so the icon+text pair stays
            // centred as one group instead of the text drifting right
            const float stringWidth = GlyphArrangement::getStringWidth(g.getCurrentFont(), getButtonText());
            textArea = juce::Rectangle<float>(ix + iconSize + gap, bounds.getY(), stringWidth + 2.0f, bounds.getHeight());
            textWidth = textArea.getWidth();
        }
        g.drawFittedText(getButtonText(), textArea.toNearestInt(), Justification::centred, 1);
        if (badgeCount > 0)
            drawBadge(g, bounds);
    }

    enum class Icon {
        none,
        mic,
        micMuted,
        gear,
        refresh,
        link,
        copy,
        leave,
        pip,
        pipExit,
        chat,
        send,
        chevronDown,
        speaker,
        speakerMuted,
        pencil,
        close,
        lock,
        unlock,
        eye,
        eyeSlash
    };
    void setIcon(Icon i) { icon = i; repaint(); }
    void setIconOnly(bool only) { iconOnly = only; repaint(); }
    void setActiveDanger(bool danger) { if (activeDanger != danger) { activeDanger = danger; repaint(); } }
    void setActiveWarning(bool warning)
    {
        if (activeWarning != warning) {
            activeWarning = warning;
            repaint();
        }
    }
    void setBadgeCount(int count)
    {
        const int clamped = jmax(0, count);
        if (badgeCount != clamped) {
            badgeCount = clamped;
            repaint();
        }
    }

    float hoverSpin = 0.0f;

    static void drawIcon(Graphics& g, Icon icon, juce::Rectangle<float> area, Colour colour)
    {
        g.setColour(colour);
        const float x = area.getX(), y = area.getY(), w = area.getWidth(), h = area.getHeight();
        const float cx = area.getCentreX(), cy = area.getCentreY();
        if (icon == Icon::mic || icon == Icon::micMuted) {
            const float top = y + h * 0.06f;
            const float capW = w * 0.34f;
            const float capH = h * 0.50f;
            Path capsule;
            capsule.addRoundedRectangle(cx - capW * 0.5f, top, capW, capH, capW * 0.5f);
            g.fillPath(capsule);
            Path cradle;
            cradle.startNewSubPath(cx - w * 0.30f, top + h * 0.35f);
            cradle.cubicTo(cx - w * 0.30f, top + h * 0.72f, cx + w * 0.30f, top + h * 0.72f, cx + w * 0.30f, top + h * 0.35f);
            g.strokePath(cradle, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            g.fillRect(cx - 0.75f, top + h * 0.68f, 1.5f, h * 0.17f);
            g.fillRect(cx - w * 0.19f, top + h * 0.84f, w * 0.38f, 1.5f);
            if (icon == Icon::micMuted) {
                g.setColour(redMutedText);
                g.drawLine(x + w * 0.10f, y + h * 0.90f, x + w * 0.90f, y + h * 0.10f, 1.9f);
            }
        } else if (icon == Icon::gear) {
            // classic settings gear: thick squared teeth, chunky ring, large centre hole
            const float R = w * 0.47f;   // tooth tip radius
            const float rHub = R * 0.64f;              // ring outer edge (teeth base)
            const float rHole = R * 0.38f;             // generous centre hole
            Path gear;
            const int teeth = 10;
            const float step = MathConstants<float>::twoPi / teeth;
            for (int i = 0; i < teeth; ++i) {
                const float a = i * step + step * 0.5f; // offset so a tooth sits at top
                const float toothHalf = step * 0.22f;   // wide, flat-topped tooth
                gear.startNewSubPath(cx + rHub * std::cos(a - toothHalf), cy + rHub * std::sin(a - toothHalf));
                gear.lineTo(cx + R * std::cos(a - toothHalf), cy + R * std::sin(a - toothHalf));
                gear.lineTo(cx + R * std::cos(a + toothHalf), cy + R * std::sin(a + toothHalf));
                gear.lineTo(cx + rHub * std::cos(a + toothHalf), cy + rHub * std::sin(a + toothHalf));
                gear.closeSubPath();
            }
            gear.addEllipse(cx - rHub, cy - rHub, rHub * 2.0f, rHub * 2.0f);
            gear.addEllipse(cx - rHole, cy - rHole, rHole * 2.0f, rHole * 2.0f);
            gear.setUsingNonZeroWinding(false);
            g.fillPath(gear);
        } else if (icon == Icon::refresh) {
            const float R = w * 0.36f;
            const float fromRadians = 0.55f;
            const float toRadians = fromRadians + MathConstants<float>::twoPi * (280.0f / 360.0f);
            Path arc;
            arc.addCentredArc(cx, cy, R, R, 0.0f, fromRadians, toRadians, true);
            g.strokePath(arc, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
            const float ex = cx + R * std::sin(toRadians);
            const float ey = cy - R * std::cos(toRadians);
            const float txDir = std::cos(toRadians);
            const float tyDir = std::sin(toRadians);
            const float nxDir = std::sin(toRadians);
            const float nyDir = -std::cos(toRadians);
            const float tipX = ex + txDir * R * 0.36f;
            const float tipY = ey + tyDir * R * 0.36f;
            const float baseX = ex - txDir * R * 0.14f;
            const float baseY = ey - tyDir * R * 0.14f;
            const float halfW = R * 0.32f;
            Path head;
            head.startNewSubPath(tipX, tipY);
            head.lineTo(baseX + nxDir * halfW, baseY + nyDir * halfW);
            head.lineTo(baseX - nxDir * halfW, baseY - nyDir * halfW);
            head.closeSubPath();
            g.fillPath(head);
        } else if (icon == Icon::link) {
            Graphics::ScopedSaveState ss(g);
            g.addTransform(AffineTransform::rotation(-MathConstants<float>::pi * 0.25f, cx, cy));
            const float lw = w * 0.44f, lh = h * 0.26f, r = lh * 0.5f;
            g.drawRoundedRectangle(cx - lw * 0.82f, cy - lh * 0.5f, lw, lh, r, 1.55f);
            g.drawRoundedRectangle(cx - lw * 0.18f, cy - lh * 0.5f, lw, lh, r, 1.55f);
        } else if (icon == Icon::copy) {
            const float bw = w * 0.52f, bh = h * 0.60f;
            // back sheet
            Path back;
            back.startNewSubPath(x + w * 0.14f, y + h * 0.68f);
            back.lineTo(x + w * 0.14f, y + h * 0.14f);
            back.lineTo(x + w * 0.14f + bw, y + h * 0.14f);
            g.strokePath(back, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            // front sheet
            g.drawRoundedRectangle(x + w * 0.34f, y + h * 0.30f, bw, bh, 2.0f, 1.5f);
        } else if (icon == Icon::leave) {
            // exit doorway + arrow pointing right
            Path door;
            door.startNewSubPath(x + w * 0.52f, y + h * 0.14f);
            door.lineTo(x + w * 0.18f, y + h * 0.14f);
            door.lineTo(x + w * 0.18f, y + h * 0.86f);
            door.lineTo(x + w * 0.52f, y + h * 0.86f);
            g.strokePath(door, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
            Path arrow;
            arrow.startNewSubPath(x + w * 0.40f, cy);
            arrow.lineTo(x + w * 0.86f, cy);
            arrow.startNewSubPath(x + w * 0.66f, y + h * 0.28f);
            arrow.lineTo(x + w * 0.86f, cy);
            arrow.lineTo(x + w * 0.66f, y + h * 0.72f);
            g.strokePath(arrow, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
        } else if (icon == Icon::pip) {
            // outer frame + filled bottom-right mini window
            g.drawRoundedRectangle(x + w * 0.08f, y + h * 0.16f, w * 0.84f, h * 0.68f, 2.2f, 1.5f);
            g.fillRoundedRectangle(x + w * 0.48f, y + h * 0.48f, w * 0.36f, h * 0.28f, 1.4f);
        } else if (icon == Icon::pipExit) {
            // clean diagonal expand-to-window icon (⤢)
            const float pad = w * 0.16f;
            const float arm = w * 0.28f;
            const float l = x + pad, r = x + w - pad;
            const float t = y + pad, b = y + h - pad;
            Path expand;
            // top-right arrowhead + shaft
            expand.startNewSubPath(r - arm, t);
            expand.lineTo(r, t);
            expand.lineTo(r, t + arm);
            expand.startNewSubPath(r, t);
            expand.lineTo(cx + w * 0.08f, cy - h * 0.08f);
            // bottom-left arrowhead + shaft
            expand.startNewSubPath(l + arm, b);
            expand.lineTo(l, b);
            expand.lineTo(l, b - arm);
            expand.startNewSubPath(l, b);
            expand.lineTo(cx - w * 0.08f, cy + h * 0.08f);
            g.strokePath(expand, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
        } else if (icon == Icon::chat) {
            Path bubble;
            const auto rect = juce::Rectangle<float>(x + w * 0.10f, y + h * 0.14f, w * 0.80f, h * 0.58f);
            bubble.addRoundedRectangle(rect, 3.2f);
            g.strokePath(bubble, PathStrokeType(1.55f, PathStrokeType::curved, PathStrokeType::rounded));
            Path tail;
            tail.startNewSubPath(x + w * 0.30f, rect.getBottom());
            tail.lineTo(x + w * 0.22f, y + h * 0.88f);
            tail.lineTo(x + w * 0.48f, rect.getBottom());
            g.strokePath(tail, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
        } else if (icon == Icon::send) {
            Path plane;
            plane.startNewSubPath(x + w * 0.12f, y + h * 0.20f);
            plane.lineTo(x + w * 0.90f, cy);
            plane.lineTo(x + w * 0.12f, y + h * 0.80f);
            plane.lineTo(x + w * 0.28f, cy);
            plane.closeSubPath();
            g.fillPath(plane);
        } else if (icon == Icon::chevronDown) {
            Path chev;
            chev.startNewSubPath(x + w * 0.20f, y + h * 0.36f);
            chev.lineTo(cx, y + h * 0.66f);
            chev.lineTo(x + w * 0.80f, y + h * 0.36f);
            g.strokePath(chev, PathStrokeType(1.7f, PathStrokeType::curved, PathStrokeType::rounded));
        } else if (icon == Icon::speaker || icon == Icon::speakerMuted) {
            Path sp;
            sp.startNewSubPath(x + w * 0.08f, y + h * 0.36f);
            sp.lineTo(x + w * 0.28f, y + h * 0.36f);
            sp.lineTo(x + w * 0.54f, y + h * 0.14f);
            sp.lineTo(x + w * 0.54f, y + h * 0.86f);
            sp.lineTo(x + w * 0.28f, y + h * 0.64f);
            sp.lineTo(x + w * 0.08f, y + h * 0.64f);
            sp.closeSubPath();
            g.fillPath(sp);
            if (icon == Icon::speakerMuted) {
                g.drawLine(x + w * 0.64f, y + h * 0.32f, x + w * 0.92f, y + h * 0.68f, 1.6f);
                g.drawLine(x + w * 0.92f, y + h * 0.32f, x + w * 0.64f, y + h * 0.68f, 1.6f);
            } else {
                Path wave;
                wave.startNewSubPath(x + w * 0.68f, y + h * 0.30f);
                wave.quadraticTo(x + w * 0.98f, cy, x + w * 0.68f, y + h * 0.70f);
                g.strokePath(wave, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            }
        } else if (icon == Icon::eye || icon == Icon::eyeSlash) {
            Path eye;
            eye.startNewSubPath(x + w * 0.08f, cy);
            eye.cubicTo(x + w * 0.28f, y + h * 0.18f, x + w * 0.72f, y + h * 0.18f, x + w * 0.92f, cy);
            eye.cubicTo(x + w * 0.72f, y + h * 0.82f, x + w * 0.28f, y + h * 0.82f, x + w * 0.08f, cy);
            eye.closeSubPath();
            g.strokePath(eye, PathStrokeType(1.55f, PathStrokeType::curved, PathStrokeType::rounded));
            g.fillEllipse(cx - w * 0.11f, cy - h * 0.20f, w * 0.22f, h * 0.40f);
            if (icon == Icon::eyeSlash)
                g.drawLine(x + w * 0.12f, y + h * 0.86f, x + w * 0.88f, y + h * 0.14f, 1.9f);
        } else if (icon == Icon::pencil) {
            Path pen;
            pen.startNewSubPath(x + w * 0.18f, y + h * 0.82f);
            pen.lineTo(x + w * 0.24f, y + h * 0.58f);
            pen.lineTo(x + w * 0.68f, y + h * 0.14f);
            pen.lineTo(x + w * 0.86f, y + h * 0.32f);
            pen.lineTo(x + w * 0.42f, y + h * 0.76f);
            pen.closeSubPath();
            g.strokePath(pen, PathStrokeType(1.45f, PathStrokeType::mitered, PathStrokeType::rounded));
        } else if (icon == Icon::close) {
            g.drawLine(x + w * 0.22f, y + h * 0.22f, x + w * 0.78f, y + h * 0.78f, 1.7f);
            g.drawLine(x + w * 0.78f, y + h * 0.22f, x + w * 0.22f, y + h * 0.78f, 1.7f);
        } else if (icon == Icon::lock || icon == Icon::unlock) {
            const float bodyW = w * 0.68f;
            const float bodyH = h * 0.44f;
            const float bodyX = cx - bodyW * 0.5f;
            const float bodyY = y + h * 0.44f;
            g.fillRoundedRectangle(bodyX, bodyY, bodyW, bodyH, 2.0f);
            const float sr = w * 0.20f;
            const float scy = bodyY - h * 0.14f;
            Path shackle;
            if (icon == Icon::lock) {
                shackle.startNewSubPath(cx - sr, bodyY + 1.0f);
                shackle.lineTo(cx - sr, scy);
                shackle.addCentredArc(cx, scy, sr, sr, 0.0f, -MathConstants<float>::halfPi,
                                      MathConstants<float>::halfPi, false);
                shackle.lineTo(cx + sr, bodyY + 1.0f);
            } else {
                const float openOffsetX = -w * 0.04f;
                const float openCenterX = cx + openOffsetX;
                shackle.startNewSubPath(openCenterX - sr, bodyY + 1.0f);
                shackle.lineTo(openCenterX - sr, scy - h * 0.06f);
                shackle.addCentredArc(openCenterX, scy - h * 0.06f, sr, sr, 0.0f, -MathConstants<float>::halfPi,
                                      MathConstants<float>::halfPi * 0.85f, false);
            }
            g.strokePath(shackle, PathStrokeType(1.6f, PathStrokeType::curved, PathStrokeType::rounded));
            // subtle keyhole cutout on the lock body
            g.setColour(inkBg.withAlpha(0.75f));
            g.fillEllipse(cx - 1.3f, bodyY + bodyH * 0.34f, 2.6f, 2.6f);
            g.fillRect(cx - 0.7f, bodyY + bodyH * 0.50f, 1.4f, bodyH * 0.26f);
        }
    }

private:
    void setTargetState(bool nextHovered, bool nextPressed)
    {
        targetHover = nextHovered ? 1.0f : 0.0f;
        targetPress = nextPressed ? 1.0f : 0.0f;
        if (!isVisible())
            return;
        if (std::abs(targetHover - hover) >= 0.005f || std::abs(targetPress - press) >= 0.005f) {
            if (!isTimerRunning())
                startTimerHz(60);
        }
    }

    void timerCallback() override
    {
        if (!isVisible()) {
            stopTimer();
            return;
        }
        hover += (targetHover - hover) * 0.32f;
        press += (targetPress - press) * 0.45f;
        if (std::abs(hover - targetHover) < 0.005f && std::abs(press - targetPress) < 0.005f) {
            hover = targetHover;
            press = targetPress;
            hoverSpin = hover;
            stopTimer();
            repaint();
            return;
        }
        hoverSpin = hover;
        repaint();
    }

    void drawBadge(Graphics& g, juce::Rectangle<float> bounds) const
    {
        const String badgeText = badgeCount > 9 ? "9+" : String(badgeCount);
        const auto font = roomFont(9.5f, Font::bold);
        const float badgeH = 14.0f;
        const float badgeW = jmax(badgeH, GlyphArrangement::getStringWidth(font, badgeText) + 6.0f);
        const auto badgeRect =
            juce::Rectangle<float>(bounds.getRight() - badgeW + 0.5f, bounds.getY() - 0.5f, badgeW, badgeH);
        g.setColour(redDestruct);
        g.fillRoundedRectangle(badgeRect, badgeH * 0.5f);
        g.setColour(inkBg);
        g.drawRoundedRectangle(badgeRect, badgeH * 0.5f, 1.2f);
        g.setColour(Colours::white);
        g.setFont(font);
        g.drawText(badgeText, badgeRect.toNearestInt(), Justification::centred, false);
    }

    Style style;
    Icon icon = Icon::none;
    bool iconOnly = false;
    bool activeDanger = false;
    bool activeWarning = false;
    int badgeCount = 0;
    Colour accent;
    float targetHover = 0.0f, targetPress = 0.0f;
    float hover = 0.0f, press = 0.0f;
};

// Hold-to-peek eye button used beside masked room code / server fields.
// The real value is only surfaced while the pointer is physically held down
// (or Space/Enter is held while focused) and Live mode is active. Any mouse
// up, mouse exit, or focus loss immediately re-masks.
class RoomPeekButton final : public Component, public SettableTooltipClient
{
public:
    RoomPeekButton()
    {
        setWantsKeyboardFocus(true);
        setMouseCursor(MouseCursor::PointingHandCursor);
        setRepaintsOnMouseActivity(true);
    }

    std::function<void(bool)> onRevealChanged;

    void setLiveModeEnabled(bool enabled)
    {
        if (liveModeEnabled == enabled)
            return;
        liveModeEnabled = enabled;
        if (!enabled)
            resetHeld();
        repaint();
    }

    bool isRevealing() const { return liveModeEnabled && held; }

    void resetHeld()
    {
        mouseHeld = false;
        keyHeld = false;
        setHeld(false);
    }

    void mouseEnter(const MouseEvent&) override
    {
        hovered = true;
        repaint();
    }
    void mouseExit(const MouseEvent&) override
    {
        hovered = false;
        mouseHeld = false;
        updateHeld();
        repaint();
    }
    void mouseDown(const MouseEvent& e) override
    {
        if (e.mods.isLeftButtonDown()) {
            if (!hasKeyboardFocus(false))
                grabKeyboardFocus();
            mouseHeld = true;
            updateHeld();
        }
    }
    void mouseUp(const MouseEvent&) override
    {
        mouseHeld = false;
        updateHeld();
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (!getLocalBounds().contains(e.getPosition())) {
            mouseHeld = false;
            updateHeld();
        }
    }
    bool keyPressed(const KeyPress& key) override
    {
        if (key == KeyPress::spaceKey || key == KeyPress::returnKey) {
            keyHeld = true;
            updateHeld();
            return true;
        }
        return false;
    }
    bool keyStateChanged(bool isKeyDown) override
    {
        if (!isKeyDown && keyHeld) {
            keyHeld = false;
            updateHeld();
            return true;
        }
        return false;
    }
    void focusLost(FocusChangeType) override
    {
        mouseHeld = false;
        keyHeld = false;
        updateHeld();
        repaint();
    }
    void focusGained(FocusChangeType) override { repaint(); }
    void enablementChanged() override
    {
        if (!isEnabled())
            resetHeld();
        repaint();
    }
    void visibilityChanged() override
    {
        if (!isVisible())
            resetHeld();
        repaint();
    }
    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const float radius = 8.0f;
        if (held && liveModeEnabled)
            g.setColour(violetAccent.withAlpha(0.20f));
        else
            g.setColour(hovered ? surfaceHigh : fieldBg);
        g.fillRoundedRectangle(bounds, radius);
        g.setColour((held && liveModeEnabled) ? violetAccent : edgeControl.withAlpha(0.75f));
        g.drawRoundedRectangle(bounds, radius, 1.2f);
        const float iconSize = jmin(17.0f, jmax(12.0f, jmin(bounds.getWidth(), bounds.getHeight()) * 0.62f));
        const auto iconArea = juce::Rectangle<float>(bounds.getCentreX() - iconSize * 0.5f,
                                                     bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize);
        const bool revealing = isRevealing();
        RoomButton::drawIcon(g, (liveModeEnabled && !revealing) ? RoomButton::Icon::eyeSlash : RoomButton::Icon::eye,
                             iconArea, revealing ? violetAccent : textSecondary);
        if (shouldDrawFocusRing(*this)) {
            g.setColour(focusRing);
            g.drawRoundedRectangle(bounds.reduced(1.0f), radius, 2.0f);
        }
    }

private:
    void updateHeld()
    {
        const bool next = liveModeEnabled && (mouseHeld || keyHeld);
        setHeld(next);
    }
    void setHeld(bool next)
    {
        if (held == next)
            return;
        held = next;
        repaint();
        if (onRevealChanged)
            onRevealChanged(held);
    }

    bool liveModeEnabled = false;
    bool hovered = false;
    bool mouseHeld = false;
    bool keyHeld = false;
    bool held = false;
};

} // namespace roomstyle
