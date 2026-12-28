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
    return Font(height, style);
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
#if JUCE_MAC || JUCE_IOS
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

    void positionComboBoxText(ComboBox& box, Label& label, Drawable*) override
    {
        // inset the text off the pill caps: 13px left, 27px right for the arrow
        label.setBounds(13, 1, box.getWidth() - 13 - 27, box.getHeight() - 2);
        label.setFont(roomFont(jmin(15.0f, box.getHeight() * 0.6f)));
    }
};

// ---------------------------------------------------------------------------
// Smooth-animated push button. Handles its own hover/press fade so state
// changes never snap.
// ---------------------------------------------------------------------------
class RoomButton : public TextButton, private Timer
{
public:
    enum class Style { primary, ghost, pill, danger };

    explicit RoomButton(Style styleIn = Style::pill) : style(styleIn)
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        startTimerHz(60);
    }

    void setAccentColour(Colour c) { accent = c; repaint(); }

    void paintButton(Graphics& g, bool hovered, bool pressed) override
    {
        hover = hover + ((hovered ? 1.0f : 0.0f) - hover) * 0.32f;
        hoverSpin = hover;
        press = press + ((pressed ? 1.0f : 0.0f) - press) * 0.45f;
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const float radius = style == Style::ghost ? 8.0f : bounds.getHeight() * 0.5f;
        const float depth = press * 0.5f; // pressed: shift down half a pixel
        bounds = bounds.translated(0.0f, depth);

        const float alpha = isEnabled() ? 1.0f : 0.45f;

        if (style == Style::primary) {
            auto fill = violetDeep.interpolatedWith(violetDeepHover, hover).darker(press * 0.08f);
            DropShadow(Colour(0x66000000), 8, { 0, 3 }).drawForRectangle(g, bounds.getSmallestIntegerContainer());
            g.setColour(fill.withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(bounds, radius);
        } else if (style == Style::danger) {
            g.setColour(Colour(0x2ae0585f).withMultipliedAlpha(alpha * (1.0f + hover * 0.8f)));
            g.fillRoundedRectangle(bounds, radius);
            g.setColour(Colour(0x66e0585f).withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds, radius, 1.0f);
        } else if (style == Style::pill) {
            g.setColour(surface.interpolatedWith(surfaceHigh, hover).withMultipliedAlpha(alpha));
            g.fillRoundedRectangle(bounds, radius);
            g.setColour(edgeControl.withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds, radius, 1.0f);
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
                                : style == Style::danger ? redMutedText
                                : textPrimary;
        g.setColour(textColour.withMultipliedAlpha(alpha));
        g.setFont(roomFont(getHeight() >= 40 ? 15.5f : 14.0f, Font::bold));

        if (iconOnly) {
            const float iconSize = 22.0f;
            Graphics::ScopedSaveState rotateState(g);
            if (icon == Icon::gear || icon == Icon::refresh)
                g.addTransform(AffineTransform::rotation(hoverSpin * 0.5f, bounds.getCentreX(), bounds.getCentreY()));
            const auto iconColour = textSecondary.interpolatedWith(textPrimary, hover);
            drawIcon(g, icon, juce::Rectangle<float>(bounds.getCentreX() - iconSize * 0.5f,
                                               bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize),
                     iconColour.withMultipliedAlpha(alpha));
            return;
        }
        auto textArea = bounds.reduced(6.0f, 0.0f);
        float textWidth = textArea.getWidth();
        if (icon != Icon::none) {
            const float iconSize = 16.0f;
            const float gap = 7.0f;
            const float total = iconSize + gap + (float)g.getCurrentFont().getStringWidth(getButtonText());
            float ix = bounds.getCentreX() - total * 0.5f;
            drawIcon(g, icon, juce::Rectangle<float>(ix, bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize), textColour.withMultipliedAlpha(alpha));
            // text hugs the icon with a fixed gap so the icon+text pair stays
            // centred as one group instead of the text drifting right
            const float stringWidth = (float)g.getCurrentFont().getStringWidth(getButtonText());
            textArea = juce::Rectangle<float>(ix + iconSize + gap, bounds.getY(), stringWidth + 2.0f, bounds.getHeight());
            textWidth = textArea.getWidth();
        }
        g.drawFittedText(getButtonText(), textArea.toNearestInt(), Justification::centred, 1);
    }

    enum class Icon { none, mic, micMuted, gear, refresh };
    void setIcon(Icon i) { icon = i; repaint(); }
    void setIconOnly(bool only) { iconOnly = only; repaint(); }

    float hoverSpin = 0.0f;

    static void drawIcon(Graphics& g, Icon icon, juce::Rectangle<float> area, Colour colour)
    {
        g.setColour(colour);
        if (icon == Icon::mic || icon == Icon::micMuted) {
            const float cx = area.getCentreX();
            const float top = area.getY() + 1.0f;
            Path capsule;
            capsule.addRoundedRectangle(cx - 3.0f, top, 6.0f, 8.5f, 3.0f);
            g.fillPath(capsule);
            Path cradle;
            cradle.startNewSubPath(cx - 5.0f, top + 6.0f);
            cradle.cubicTo(cx - 5.0f, top + 12.0f, cx + 5.0f, top + 12.0f, cx + 5.0f, top + 6.0f);
            g.strokePath(cradle, PathStrokeType(1.4f, PathStrokeType::curved, PathStrokeType::rounded));
            g.fillRect(cx - 0.7f, top + 11.5f, 1.4f, 3.0f);
            g.fillRect(cx - 3.2f, top + 14.5f, 6.4f, 1.4f);
            if (icon == Icon::micMuted) {
                g.setColour(redMutedText);
                g.drawLine(area.getX() + 1.0f, area.getBottom() - 1.0f, area.getRight() - 1.0f, area.getY() + 1.0f, 1.8f);
            }
        } else if (icon == Icon::gear) {
            // classic settings gear: thick squared teeth, chunky ring, large centre hole
            const float cx = area.getCentreX(), cy = area.getCentreY();
            const float R = area.getWidth() * 0.47f;   // tooth tip radius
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
            const float cx = area.getCentreX(), cy = area.getCentreY();
            const float R = area.getWidth() * 0.36f;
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
        }
    }

private:
    void timerCallback() override
    {
        const float targetHover = isMouseOver(true) ? 1.0f : 0.0f;
        const float targetPress = isMouseButtonDown(true) ? 1.0f : 0.0f;
        if (std::abs(targetHover - hover) > 0.01f || std::abs(targetPress - press) > 0.01f)
            repaint();
    }

    Style style;
    Icon icon = Icon::none;
    bool iconOnly = false;
    Colour accent;
    float hover = 0.0f, press = 0.0f;
};

} // namespace roomstyle
