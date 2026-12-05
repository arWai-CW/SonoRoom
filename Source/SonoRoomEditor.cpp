// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "SonobusPluginProcessor.h"
#include "SonobusPluginEditor.h"
#include "RoomMicTest.h"

#include "PeersContainerView.h"
#include "RoomInvite.h"

#include <cmath>

using namespace SonoAudio;

namespace
{
// ---------------------------------------------------------------------------
// "Dark room" palette: deep violet-tinged blacks, one violet accent,
// green for the active speaker, red for destructive/muted states.
// ---------------------------------------------------------------------------
const Colour inkBg(0xff12101a);        // window background
const Colour inkGlow(0xff241c38);      // radial ambience glow
const Colour surface(0xff1e1a2b);      // tile / control bar surface
const Colour surfaceHigh(0xff272135);  // hovered / raised surface
const Colour edge(0x1fffffff);         // hairline border on dark
const Colour textPrimary(0xfff1eef8);
const Colour textSecondary(0xff9b93ad);
const Colour textMuted(0xff635b76);
const Colour violetAccent(0xff9d86e0); // primary action, meter
const Colour violetDeep(0xff6c52b8);   // primary button fill
const Colour greenSpeak(0xff40c98a);   // active speaker
const Colour redDestruct(0xffe0585f);  // leave, muted accents
const Colour redMutedText(0xffff8089);
const Colour fieldBg(0xff1a1626);

inline Font roomFont(float height, int style = Font::plain)
{
    return Font(height, style);
}

// ---------------------------------------------------------------------------
// Look and feel for the simple room surface.
// ---------------------------------------------------------------------------
class SimpleRoomLookAndFeel : public SonoLookAndFeel
{
public:
    SimpleRoomLookAndFeel()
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

    Font getTextButtonFont(TextButton&, int) override
    {
        return roomFont(14.5f, Font::bold);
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
    }

    void fillTextEditorBackground(Graphics& g, int width, int height, TextEditor& editor) override
    {
        g.setColour(editor.findColour(TextEditor::backgroundColourId));
        g.fillRoundedRectangle(Rectangle<float>(0.5f, 0.5f, width - 1.0f, height - 1.0f), 10.0f);
    }

    void drawTextEditorOutline(Graphics& g, int width, int height, TextEditor& editor) override
    {
        const bool focused = editor.hasKeyboardFocus(true);
        g.setColour(editor.findColour(focused ? TextEditor::focusedOutlineColourId : TextEditor::outlineColourId));
        g.drawRoundedRectangle(Rectangle<float>(0.5f, 0.5f, width - 1.0f, height - 1.0f), 10.0f,
                               focused ? 1.5f : 1.0f);
    }

    void drawLinearSlider(Graphics& g, int x, int y, int width, int height,
                          float sliderPos, float, float,
                          const Slider::SliderStyle, Slider& slider) override
    {
        auto track = Rectangle<float>((float)x, (float)y + height * 0.5f - 1.5f, (float)width, 3.0f);
        g.setColour(Colour(0x2affffff));
        g.fillRoundedRectangle(track, 1.5f);
        const float fillW = jlimit(0.0f, (float)width, sliderPos - (float)x);
        if (fillW > 0.5f) {
            g.setColour(violetAccent.withAlpha(slider.isEnabled() ? 1.0f : 0.4f));
            g.fillRoundedRectangle(track.withWidth(fillW), 1.5f);
        }
        const float cx = x + fillW;
        const float cy = y + height * 0.5f;
        g.setColour(Colour(0x55000000));
        g.fillEllipse(cx - 6.0f, cy - 5.0f, 12.0f, 12.0f);
        g.setColour(Colour(0xfff4f0ff).withAlpha(slider.isEnabled() ? 1.0f : 0.5f));
        g.fillEllipse(cx - 5.0f, cy - 6.0f, 10.0f, 10.0f);
    }

    int getSliderThumbRadius(Slider&) override { return 5; }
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
            auto fill = violetDeep.brighter(0.10f + hover * 0.12f - press * 0.04f);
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
            g.setColour(edge.withMultipliedAlpha(alpha));
            g.drawRoundedRectangle(bounds, radius, 1.0f);
        } else { // ghost
            if (hover > 0.02f) {
                g.setColour(Colour(0x14ffffff).withMultipliedAlpha(hover * alpha));
                g.fillRoundedRectangle(bounds, radius);
            }
        }

        const Colour textColour = style == Style::ghost ? textSecondary.interpolatedWith(textPrimary, hover)
                                : style == Style::danger ? redMutedText
                                : textPrimary;
        g.setColour(textColour.withMultipliedAlpha(alpha));
        g.setFont(roomFont(getHeight() >= 40 ? 15.5f : 14.0f, Font::bold));

        if (iconOnly) {
            const float iconSize = 22.0f;
            Graphics::ScopedSaveState rotateState(g);
            if (icon == Icon::gear)
                g.addTransform(AffineTransform::rotation(hoverSpin * 0.5f, bounds.getCentreX(), bounds.getCentreY()));
            const auto iconColour = textSecondary.interpolatedWith(textPrimary, hover);
            drawIcon(g, icon, Rectangle<float>(bounds.getCentreX() - iconSize * 0.5f,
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
            drawIcon(g, icon, Rectangle<float>(ix, bounds.getCentreY() - iconSize * 0.5f, iconSize, iconSize), textColour.withMultipliedAlpha(alpha));
            textArea = Rectangle<float>(ix + iconSize + gap - 4.0f, bounds.getY(), bounds.getRight() - ix - iconSize - gap, bounds.getHeight());
            textWidth = textArea.getWidth();
        }
        g.drawFittedText(getButtonText(), textArea.toNearestInt(), Justification::centred, 1);
    }

    enum class Icon { none, mic, micMuted, gear };
    void setIcon(Icon i) { icon = i; repaint(); }
    void setIconOnly(bool only) { iconOnly = only; repaint(); }

    float hoverSpin = 0.0f;

    static void drawIcon(Graphics& g, Icon icon, Rectangle<float> area, Colour colour)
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

// ---------------------------------------------------------------------------
// Self-animating horizontal level bar with peak-hold. Used for peer input on
// tiles and for the user's own input in the control bar.
// ---------------------------------------------------------------------------
class SmoothLevelBar : public Component, private Timer
{
public:
    SmoothLevelBar() { startTimerHz(30); }
    ~SmoothLevelBar() override { stopTimer(); }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(0.0f, (getHeight() - 5.0f) * 0.5f).withHeight(5.0f);
        g.setColour(Colour(0x22ffffff));
        g.fillRoundedRectangle(bounds, 2.5f);

        const float w = bounds.getWidth();
        const float fill = w * level;
        if (fill > 1.0f) {
            auto fillRect = bounds.withWidth(fill);
            ColourGradient grad(greenSpeak, Point<float>(fillRect.getX(), 0.0f),
                                violetAccent, Point<float>(fillRect.getRight(), 0.0f), false);
            grad.addColour(0.85, violetAccent);
            grad.addColour(1.0, redDestruct);
            g.setGradientFill(grad);
            Path p;
            p.addRoundedRectangle(fillRect, 2.5f);
            g.fillPath(p);
        }
        if (peak > 0.01f && peak < 0.995f) {
            g.setColour(Colour(0xccffffff));
            g.fillRect(bounds.getX() + w * peak - 0.5f, bounds.getY(), 1.0f, bounds.getHeight());
        }
    }

    void pushLevel(float measured, double nowMs)
    {
        measured = jlimit(0.0f, 1.0f, measured);
        const double dtMs = jmax(1.0, nowMs - lastMs);
        lastMs = nowMs;
        const float release = (float)std::exp(-dtMs / 280.0);
        level = jmax(measured, level * release);
        if (level < 0.003f) level = 0.0f;
        const float peakRelease = (float)std::exp(-dtMs / 1400.0);
        peak = jmax(measured, peak * peakRelease);
        if (peak < 0.003f) peak = 0.0f;
        repaint();
    }

    float level = 0.0f;
    float peak = 0.0f;

private:
    void timerCallback() override {}
    double lastMs = Time::getMillisecondCounterHiRes();
};

// ---------------------------------------------------------------------------
// Meter polling one remote peer.
// ---------------------------------------------------------------------------
class SimplePeerMeter : public Component, private Timer
{
public:
    SimplePeerMeter(SonobusAudioProcessor& owner, int peerIndex)
        : processor(owner), index(peerIndex)
    {
        setAccessible(false);
        bar.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(bar);
        startTimerHz(30);
    }

    ~SimplePeerMeter() override { stopTimer(); }

    void resized() override { bar.setBounds(getLocalBounds()); }
    void paint(Graphics&) override {}

    float smoothedLevel() const { return bar.level; }

private:
    void timerCallback() override
    {
        if (!isShowing())
            return;
        const auto peak = processor.consumeRemotePeerRecvPeak(index);
        const float measured = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(peak, -60.0f) + 60.0f) / 60.0f);
        bar.pushLevel(measured, Time::getMillisecondCounterHiRes());
    }

    SonobusAudioProcessor& processor;
    const int index;
    SmoothLevelBar bar;
};

// ---------------------------------------------------------------------------
// The user's own send level, polled from the shared meter source.
// ---------------------------------------------------------------------------
class SendLevelMeter : public Component, public SettableTooltipClient, private Timer
{
public:
    explicit SendLevelMeter(foleys::LevelMeterSource& source) : meterSource(source)
    {
        setAccessible(false);
        setTooltip(TRANS("Your input"));
        bar.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(bar);
        startTimerHz(30);
    }

    ~SendLevelMeter() override { stopTimer(); }

    void resized() override { bar.setBounds(getLocalBounds()); }
    void paint(Graphics&) override {}

private:
    void timerCallback() override
    {
        if (!isShowing())
            return;
        float maxLevel = 0.0f;
        for (int ch = 0; ch < meterSource.getNumChannels(); ++ch)
            maxLevel = jmax(maxLevel, meterSource.getMaxLevel(ch));
        const float measured = jlimit(0.0f, 1.0f, (Decibels::gainToDecibels(maxLevel, -60.0f) + 60.0f) / 60.0f);
        bar.pushLevel(measured, Time::getMillisecondCounterHiRes());
    }

    foleys::LevelMeterSource& meterSource;
    SmoothLevelBar bar;
};

// ---------------------------------------------------------------------------
// Large participant tile: name, live meter and speaking glow are the visual
// focus. Volume and mute live inside the tile.
// ---------------------------------------------------------------------------
class ParticipantTile : public Component, private Timer
{
public:
    ParticipantTile(SonobusAudioProcessor& processor, int index)
        : meter(processor, index),
          volume(Slider::LinearHorizontal, Slider::NoTextBox)
    {
        name.setFont(roomFont(16.5f, Font::bold));
        name.setColour(Label::textColourId, textPrimary);
        name.setMinimumHorizontalScale(1.0f);
        name.setInterceptsMouseClicks(false, false);
        connection.setFont(roomFont(13.0f));
        connection.setColour(Label::textColourId, textSecondary);
        connection.setInterceptsMouseClicks(false, false);
        connection.setTooltip(TRANS("Estimated incoming audio latency and current jitter buffer"));

        volume.setTitle(TRANS("Participant volume"));
        volume.setWantsKeyboardFocus(true);
        volume.setRange(0.0, 2.0);
        volume.setSkewFactor(0.5);
        volume.setDoubleClickReturnValue(true, 1.0);
        volume.setScrollWheelEnabled(false);
        volume.onValueChange = [this, &processor, index] {
            if (representsPeer(processor, index))
                processor.setRemotePeerLevelGain(index, (float)volume.getValue());
        };

        peerMute.setClickingTogglesState(true);
        peerMute.setWantsKeyboardFocus(true);
        peerMute.onClick = [this, &processor, index] {
            if (representsPeer(processor, index)) {
                if (peerMute.getToggleState())
                    processor.setRemotePeerRecvAllow(index, false);
                else
                    processor.setRemotePeerRecvActive(index, true);
            }
        };
        meter.setInterceptsMouseClicks(false, false);
        for (auto* child : std::initializer_list<Component*> { &name, &connection, &meter, &volume, &peerMute })
            addAndMakeVisible(child);

        revealMs = Time::getMillisecondCounterHiRes();
        startTimerHz(30);
    }

    ~ParticipantTile() override { stopTimer(); }

    void staggerReveal(double offsetMs) { revealMs += offsetMs; }

    void update(SonobusAudioProcessor& processor, int index)
    {
        userName = processor.getRemotePeerUserName(index);
        const auto displayName = processor.getRemotePeerDisplayName(index);
        name.setText(displayName, dontSendNotification);
        initial = displayName.isNotEmpty() ? displayName.substring(0, 1).toUpperCase() : "?";
        uint32 h = 5381;
        for (const auto c : userName)
            h = h * 33 + (uint32)c;
        // palette of distinct, deep jewel tones; pick by hash so peers rarely collide
        static const float hues[] = { 0.74f, 0.55f, 0.94f, 0.45f, 0.63f, 0.85f, 0.36f, 0.70f, 0.50f, 0.90f };
        avatarHue = hues[h % 10];

        String connectionText;
        bool reconnecting = false;
        if (processor.isRemotePeerAwaitingRoomRoster(index) || processor.isRemotePeerRetrying(index)) {
            connectionText = TRANS("Reconnecting...");
            reconnecting = true;
        } else if (processor.getRemotePeerConnected(index)) {
            SonobusAudioProcessor::LatencyInfo latency;
            bool haveLatency = processor.getRemotePeerLatencyInfo(index, latency)
                && latency.pingMs > 0.0f && std::isfinite(latency.incomingMs) && latency.incomingMs > 0.0f;
            const float bufferMs = processor.getRemotePeerBufferTime(index);
            // Humanised quality dot; the raw numbers stay in the tooltip.
            if (reconnecting)
                quality = 2;
            else if (haveLatency && latency.incomingMs + bufferMs > 130.0f)
                quality = 1;
            else
                quality = 0;
            if (haveLatency)
                connectionText = String((int)std::round(latency.incomingMs)) + " ms";
            String detail = processor.getRemotePeerRelayed(index) ? TRANS("Relayed") : TRANS("Direct");
            if (haveLatency)
                detail << " | " << TRANS("Latency") << " " << String(latency.incomingMs, 0) << " ms";
            detail << " | " << TRANS("Buffer") << " " << String(bufferMs, 0) << " ms";
            connection.setTooltip(detail);
        }
        if (reconnecting)
            quality = 2;
        connection.setText(connectionText, dontSendNotification);

        const bool muted = !processor.getRemotePeerRecvAllow(index);
        peerMute.setToggleState(muted, dontSendNotification);
        const auto action = muted ? TRANS("Unmute participant") : TRANS("Mute participant");
        peerMute.setTitle(action);
        peerMute.setTooltip(action);
        if (!volume.isMouseButtonDown())
            volume.setValue(processor.getRemotePeerLevelGain(index), dontSendNotification);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(16, 14);
        auto top = area.removeFromTop(20);
        dotBounds = Rectangle<float>((float)top.getX() + 1.0f, (float)top.getCentreY() - 3.5f, 7.0f, 7.0f);
        top.removeFromLeft(15);
        peerMute.setBounds(top.removeFromRight(28).translated(0, -2));
        top.removeFromRight(4);
        name.setBounds(top);
        area.removeFromTop(2);
        connection.setBounds(area.removeFromTop(15).withTrimmedLeft(15));

        // bottom row: speaker glyph + volume slider
        auto bottom = area.removeFromBottom(26);
        volGlyphBounds = Rectangle<float>((float)bottom.getX() + 15.0f, (float)bottom.getCentreY() - 5.0f, 11.0f, 10.0f);
        volume.setBounds(bottom.withTrimmedLeft(32).withTrimmedRight(30).translated(0, 1));
        // thin level strip directly above the volume row
        area.removeFromBottom(9);
        meter.setBounds(area.removeFromBottom(5).withTrimmedLeft(15).withTrimmedRight(30));

        // centre composition: monogram avatar is the protagonist
        auto centre = area.reduced(0, 4);
        const int avatarSize = jlimit(30, 96, jmin(jmax(64, getWidth() / 4), centre.getHeight() - 2));
        if (avatarSize >= 28) {
            avatarBounds = Rectangle<float>((float)centre.getCentreX() - avatarSize * 0.5f,
                                            (float)centre.getCentreY() - avatarSize * 0.5f,
                                            (float)avatarSize, (float)avatarSize);
        } else {
            avatarBounds = {};
        }
    }

    void paint(Graphics& g) override
    {
        const double nowMs = Time::getMillisecondCounterHiRes();
        // Entrance: staggered fade + rise.
        const double ageMs = nowMs - revealMs;
        float entrance = jlimit(0.0f, 1.0f, (float)(ageMs / 340.0));
        entrance = 1.0f - (1.0f - entrance) * (1.0f - entrance); // ease-out
        const float rise = (1.0f - entrance) * 10.0f;

        auto bounds = getLocalBounds().toFloat().reduced(1.5f).translated(0.0f, rise);

        // Ambient noise floor: slow minimum tracking, so a constant room hiss
        // or fan never counts as 'speaking'.
        const float rawLevel = meter.smoothedLevel();
        const double dt = nowMs - floorMs;
        if (dt > 40.0) {
            floorMs = nowMs;
            if (rawLevel < noiseFloor)
                noiseFloor += (rawLevel - noiseFloor) * 0.5f;          // drop fast to follow quieter input
            else
                noiseFloor += (rawLevel - noiseFloor) * 0.008f;        // rise very slowly
            noiseFloor = jlimit(0.0f, 0.5f, noiseFloor);
        }
        const float act = jlimit(0.0f, 1.0f, (rawLevel - noiseFloor - 0.05f) / 0.15f);
        activity = activity + (act - activity) * 0.22f;
        const bool mutedNow = peerMute.getToggleState();
        if (mutedNow)
            activity *= 0.85f;
        const float glow = jlimit(0.0f, 1.0f, activity);
        const float pulse = 0.72f + 0.28f * (float)std::sin(nowMs / 300.0);

        Graphics::ScopedSaveState save(g);
        g.setOpacity(entrance);

        // Floating shadow deepens slightly while the speaker is active.
        Path tilePath;
        tilePath.addRoundedRectangle(bounds, 14.0f);
        DropShadow(Colour(0x59000000), 12 + (int)(glow * 6.0f), { 0, 4 }).drawForPath(g, tilePath);

        g.setColour(surface.interpolatedWith(Colour(0xff223327), glow * 0.22f));
        g.fillPath(tilePath);

        if (glow > 0.02f) {
            Colour speakGlow = greenSpeak.withAlpha(0.09f * glow * pulse);
            g.setColour(speakGlow);
            g.fillPath(tilePath);
            g.setColour(greenSpeak.withAlpha((0.15f + 0.45f * glow) * glow * pulse));
            g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.3f);
        } else {
            g.setColour(edge);
            g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.0f);
        }

        // Connection quality dot: green good / amber high latency / red reconnecting.
        const Colour dotColour = quality == 2 ? redDestruct : quality == 1 ? Colour(0xffe0b040) : greenSpeak;
        g.setColour(dotColour.withAlpha(peerMute.getToggleState() || quality == 2 ? 0.95f : 0.85f));
        g.fillEllipse(dotBounds);

        // volume glyph: small speaker shape marking the slider row
        if (volGlyphBounds.getWidth() > 0.0f) {
            g.setColour(textMuted);
            const float vx = volGlyphBounds.getX(), vy = volGlyphBounds.getY(), vw = volGlyphBounds.getWidth(), vh = volGlyphBounds.getHeight();
            Path sp;
            sp.startNewSubPath(vx, vy + vh * 0.34f);
            sp.lineTo(vx + vw * 0.28f, vy + vh * 0.34f);
            sp.lineTo(vx + vw * 0.62f, vy + vh * 0.08f);
            sp.lineTo(vx + vw * 0.62f, vy + vh * 0.92f);
            sp.lineTo(vx + vw * 0.28f, vy + vh * 0.66f);
            sp.lineTo(vx, vy + vh * 0.66f);
            sp.closeSubPath();
            g.fillPath(sp);
            Path wave;
            wave.startNewSubPath(vx + vw * 0.72f, vy + vh * 0.28f);
            wave.quadraticTo(vx + vw * 1.05f, vy + vh * 0.5f, vx + vw * 0.72f, vy + vh * 0.72f);
            g.strokePath(wave, PathStrokeType(1.1f, PathStrokeType::curved, PathStrokeType::rounded));
        }

        // Monogram avatar with deterministic hue, speaking ring.
        if (avatarBounds.getWidth() > 0.0f) {
            if (glow > 0.02f) {
                g.setColour(greenSpeak.withAlpha((0.25f + 0.55f * glow) * glow * pulse));
                g.drawEllipse(avatarBounds.expanded(2.5f), 2.0f);
            }
            const auto hue = std::fmod((float)avatarHue, 1.0f);
            const Colour fill = Colour::fromHSV(hue, 0.48f, 0.38f, 1.0f);
            g.setColour(fill.brighter(0.08f));
            g.fillEllipse(avatarBounds.translated(0.0f, 1.0f));
            g.setColour(fill);
            g.fillEllipse(avatarBounds);
            g.setColour(Colour(0x30ffffff));
            g.drawEllipse(avatarBounds.reduced(0.5f), 1.0f);
            g.setColour(Colour(0xf2ffffff));
            g.setFont(roomFont(avatarBounds.getWidth() * 0.42f, Font::bold));
            g.drawText(initial, avatarBounds.toNearestInt(), Justification::centred);
        }

        // Muted peers recede.
        if (peerMute.getToggleState()) {
            g.setColour(inkBg.withAlpha(0.38f));
            g.fillPath(tilePath);
        }
    }

private:
    void timerCallback() override
    {
        const double nowMs = Time::getMillisecondCounterHiRes();
        const bool entranceRunning = nowMs - revealMs < 380.0;
        const float act = jlimit(0.0f, 1.0f, (meter.smoothedLevel() - 0.03f) / 0.16f);
        if (entranceRunning || act > 0.01f || activity > 0.01f)
            repaint();
    }

    bool representsPeer(SonobusAudioProcessor& processor, int index) const
    {
        return index < processor.getNumberRemotePeers() && processor.getRemotePeerUserName(index) == userName;
    }

    // Icon-only mute toggle drawn on the tile.
    class PeerMuteButton : public TextButton
    {
        void paintButton(Graphics& g, bool hovered, bool pressed) override
        {
            ignoreUnused(pressed);
            auto bounds = getLocalBounds().toFloat();
            if (hovered) {
                g.setColour(Colour(0x1affffff));
                g.fillRoundedRectangle(bounds.reduced(1.0f), 7.0f);
            }
            const bool muted = getToggleState();
            g.setColour(muted ? redMutedText : textSecondary.interpolatedWith(textPrimary, hovered ? 1.0f : 0.0f));
            auto icon = bounds.reduced((bounds.getWidth() - 14.0f) * 0.5f, (bounds.getHeight() - 14.0f) * 0.5f);
            const float x = icon.getX(), y = icon.getY(), w = icon.getWidth(), h = icon.getHeight();
            Path speaker;
            speaker.startNewSubPath(x, y + h * 0.36f);
            speaker.lineTo(x + w * 0.22f, y + h * 0.36f);
            speaker.lineTo(x + w * 0.52f, y + h * 0.12f);
            speaker.lineTo(x + w * 0.52f, y + h * 0.88f);
            speaker.lineTo(x + w * 0.22f, y + h * 0.64f);
            speaker.lineTo(x, y + h * 0.64f);
            speaker.closeSubPath();
            g.fillPath(speaker);
            if (muted) {
                g.drawLine(x + w * 0.62f, y + h * 0.30f, x + w * 0.95f, y + h * 0.70f, 1.6f);
                g.drawLine(x + w * 0.95f, y + h * 0.30f, x + w * 0.62f, y + h * 0.70f, 1.6f);
            } else {
                Path wave;
                wave.startNewSubPath(x + w * 0.66f, y + h * 0.30f);
                wave.quadraticTo(x + w * 1.02f, y + h * 0.5f, x + w * 0.66f, y + h * 0.70f);
                g.strokePath(wave, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            }
        }
    };

    String userName;
    String initial;
    float avatarHue = 0.7f;
    Label name, connection;
    SimplePeerMeter meter;
    Slider volume;
    PeerMuteButton peerMute;
    Rectangle<float> dotBounds;
    Rectangle<float> avatarBounds;
    Rectangle<float> volGlyphBounds;
    float activity = 0.0f;
    float noiseFloor = 0.02f;
    double floorMs = 0.0;
    int quality = 0;
    double revealMs = 0.0;
};

// ---------------------------------------------------------------------------
// Tile for a peer that has not connected yet.
// ---------------------------------------------------------------------------
class PendingTile : public Component
{
public:
    PendingTile()
    {
        name.setFont(roomFont(16.5f, Font::bold));
        name.setColour(Label::textColourId, textPrimary);
        status.setFont(roomFont(13.0f));
        status.setColour(Label::textColourId, textSecondary);
        addAndMakeVisible(name);
        addAndMakeVisible(status);
        addAndMakeVisible(advanced);
    }

    void update(const PeersContainerView::PendingPeerStatus& peer)
    {
        using State = PeersContainerView::PendingPeerStatus;
        name.setText(peer.name, dontSendNotification);
        status.setText(peer.state == State::blocked ? TRANS("Blocked") : peer.state == State::failed
            ? TRANS("Couldn't connect") : TRANS("Connecting..."), dontSendNotification);
        advanced.setVisible(peer.state != State::connecting);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14, 12);
        advanced.setBounds(area.removeFromRight(92).reduced(0, 20));
        name.setBounds(area.removeFromTop(18).withTrimmedLeft(16));
        status.setBounds(area.removeFromTop(15).withTrimmedLeft(16));
    }

    void paint(Graphics& g) override
    {
        auto bounds = getLocalBounds().toFloat().reduced(1.5f);
        Path tilePath;
        tilePath.addRoundedRectangle(bounds, 14.0f);
        DropShadow(Colour(0x44000000), 10, { 0, 4 }).drawForPath(g, tilePath);
        g.setColour(surface.withAlpha(0.72f));
        g.fillPath(tilePath);
        g.setColour(edge);
        g.drawRoundedRectangle(bounds.reduced(0.5f), 13.5f, 1.0f);
        // hollow dot: not yet a real presence in the room
        g.setColour(textMuted);
        g.drawEllipse(15.5f, 17.0f, 7.0f, 7.0f, 1.4f);
    }

    RoomButton advanced { RoomButton::Style::pill };

private:
    Label name, status;
};

} // namespace

class SonobusAudioProcessorEditor::RoomSurface : public Component, private Timer
{
public:
    explicit RoomSurface(SonobusAudioProcessor& processor)
        : meter(processor.getSendMeterSource())
    {
        setLookAndFeel(&look);
        setOpaque(true);

        title.setFont(roomFont(30.0f, Font::bold));
        title.setColour(Label::textColourId, textPrimary);
        title.setInterceptsMouseClicks(false, false);
        for (auto* label : { &subtitle, &nameLabel, &serverLabel, &codeLabel, &waiting, &inputLabel })
            label->setColour(Label::textColourId, textSecondary);
        for (auto* label : { &subtitle, &nameLabel, &serverLabel, &codeLabel, &waiting, &inputLabel })
            label->setFont(roomFont(14.0f));
        for (auto* label : { &nameLabel, &serverLabel, &codeLabel })
            label->setFont(roomFont(12.0f, Font::bold).withExtraKerningFactor(0.05f));
        intro.setColour(Label::textColourId, textMuted);
        intro.setFont(roomFont(12.0f, Font::bold).withExtraKerningFactor(0.24f));
        intro.setInterceptsMouseClicks(false, false);
        inputLabel.setFont(roomFont(11.5f));
        inputLabel.setColour(Label::textColourId, textMuted);
        inputLabel.setInterceptsMouseClicks(false, false);
        roomLink.setFont(roomFont(14.0f));
        roomLink.setColour(Label::textColourId, violetAccent);
        roomLink.setInterceptsMouseClicks(false, false);

        for (auto* field : { &name, &server, &code }) {
            field->setColour(TextEditor::backgroundColourId, fieldBg);
            field->setColour(TextEditor::outlineColourId, Colour(0x26ffffff));
            field->setColour(TextEditor::focusedOutlineColourId, violetAccent);
            field->setColour(TextEditor::textColourId, textPrimary);
            field->setColour(TextEditor::highlightColourId, Colour(0x669d86e0));
            field->setColour(TextEditor::highlightedTextColourId, textPrimary);
            field->setColour(CaretComponent::caretColourId, violetAccent);
            field->setFont(roomFont(17.0f));
            field->setIndents(13, 14);
        }
        name.setTitle(TRANS("Your name"));
        name.setInputRestrictions(AooServerConnectionInfo::maxNicknameLength);
        server.setTitle(TRANS("Server address"));
        server.setTextToShowWhenEmpty("host[:port]", textMuted);
        code.setTitle(TRANS("Room code or invite link"));
        code.setTextToShowWhenEmpty("room:CODE@host[:port]", textMuted);

        mute.setClickingTogglesState(true);
        mute.setIcon(RoomButton::Icon::mic);
        audioSettings.setIcon(RoomButton::Icon::gear);
        audioSettings.setIconOnly(true);
        muteAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            processor.getValueTreeState(), SonobusAudioProcessor::paramMainSendMute, mute);

        chip.setFont(roomFont(13.5f));
        chip.setColour(Label::textColourId, textPrimary);
        chip.setJustificationType(Justification::centred);
        chip.setInterceptsMouseClicks(false, false);
        chip.setVisible(false);

        peers.setViewedComponent(&participantList, false);
        peers.setScrollBarsShown(true, false);
        peers.setScrollBarThickness(8);
        peers.getVerticalScrollBar().setColour(ScrollBar::thumbColourId, Colour(0x33ffffff));

        // Control bar owns the in-room call controls.
        for (auto* item : std::initializer_list<Component*> { &reverb, &inputLabel, &meter, &mute, &leave, &audioSettings })
            controls.addAndMakeVisible(item);

        for (auto* item : std::initializer_list<Component*> { &intro, &title, &subtitle, &nameLabel,
                            &serverLabel, &codeLabel, &roomLink, &waiting, &name, &server, &code,
                            &advanced, &micTest, &join, &create, &lobby, &copy,
                            &copyCode, &peers, &controls, &chip })
            addAndMakeVisible(item);

        startTimerHz(30);
    }

    ~RoomSurface() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    void paint(Graphics& g) override
    {
        g.fillAll(inkBg);
        // faint violet ambience rising from the lower half of the window
        ColourGradient glow(inkGlow.withAlpha(0.55f), (float)getWidth() * 0.5f, (float)getHeight() * 0.92f,
                            inkBg.withAlpha(0.0f), (float)getWidth() * 0.5f, (float)getHeight() * 0.1f, true);
        g.setGradientFill(glow);
        g.fillRect(getLocalBounds());

        if (!inRoom && formWidth > 0) {
            // hairline separators in the home form
            auto area = getLocalBounds();
            const float cx = area.getCentreX();
            for (const auto y : separators) {
                g.setColour(Colour(0x12ffffff));
                g.fillRect(cx - formWidth * 0.5f, (float)y, (float)formWidth, 1.0f);
                g.setColour(textMuted);
                g.setFont(roomFont(10.5f, Font::bold).withExtraKerningFactor(0.14f));
                const int labelW = g.getCurrentFont().getStringWidth(separatorLabel) + 20;
                const float lx = cx - labelW * 0.5f;
                const float edgeL = cx - formWidth * 0.5f, edgeR = cx + formWidth * 0.5f;
                g.setColour(Colour(0x14ffffff));
                g.fillRect(edgeL, (float)y - 0.5f, lx - 8.0f - edgeL, 1.0f);
                g.fillRect(lx + labelW + 8.0f, (float)y - 0.5f, edgeR - (lx + labelW + 8.0f), 1.0f);
                g.setColour(Colour(0xff756c89));
                g.drawText(separatorLabel, (int)lx, (int)((float)y - 7.0f), labelW, 14, Justification::centred);
            }
        }
    }

    void paintOverChildren(Graphics& g) override
    {
        if (inRoom && waiting.isVisible())
            paintWaitingFigure(g);
        if (!chip.isVisible())
            return;
        auto b = chip.getBounds().toFloat().expanded(10.0f, 5.0f);
        DropShadow(Colour(0x66000000), 10, { 0, 3 }).drawForRectangle(g, b.getSmallestIntegerContainer());
        g.setColour(Colour(0xf22c2740));
        g.fillRoundedRectangle(b, b.getHeight() * 0.5f);
        g.setColour(edge);
        g.drawRoundedRectangle(b, b.getHeight() * 0.5f, 1.0f);
    }

    void paintControlsBackground(Graphics& g, Rectangle<int> bounds)
    {
        auto b = bounds.toFloat();
        DropShadow(Colour(0x66000000), 16, { 0, 5 }).drawForRectangle(g, b.getSmallestIntegerContainer());
        g.setColour(Colour(0xf21c1827));
        g.fillRoundedRectangle(b, b.getHeight() * 0.5f);
        g.setColour(Colour(0x1effffff));
        g.drawRoundedRectangle(b.reduced(0.5f), b.getHeight() * 0.5f - 0.5f, 1.0f);
    }

    void setRoom(bool joined)
    {
        inRoom = joined;
        // audioSettings lives in the control bar in-room (icon only), in the footer on home (text)
        if (joined) {
            controls.addAndMakeVisible(&audioSettings);
            audioSettings.setIconOnly(true);
        } else {
            addAndMakeVisible(&audioSettings);
            audioSettings.setIconOnly(false);
        }
        for (auto* item : std::initializer_list<Component*> { &intro, &subtitle, &nameLabel, &serverLabel, &codeLabel,
                            &name, &server, &code, &join, &create, &lobby, &micTest })
            item->setVisible(!joined);
        for (auto* item : std::initializer_list<Component*> { &roomLink, &copy, &copyCode, &controls })
            item->setVisible(joined);
        separators.clear();
        if (!joined) {
            chip.setVisible(false);
        }
        resized();
        repaint();
    }

    void showChip(const String& text)
    {
        if (text.isEmpty()) {
            chip.setVisible(false);
            repaint();
            return;
        }
        chip.setText(text, dontSendNotification);
        chip.setSize(chip.getFont().getStringWidth(text) + 4, 20);
        // Anchor near the footer on home, or just above the control bar in-room.
        const int chipY = inRoom ? controls.getY() - 36 : footerLinksY - 38;
        chip.setTopLeftPosition(getWidth() / 2 - chip.getWidth() / 2, jmax(48, chipY));
        chip.setVisible(true);
        chipSinceMs = Time::getMillisecondCounterHiRes();
        repaint();
    }

    void timerCallback() override
    {
        if (chip.isVisible() && Time::getMillisecondCounterHiRes() - chipSinceMs > 2600.0) {
            chip.setVisible(false);
            repaint();
        }
        if (inRoom && waiting.isVisible())
            repaint();
    }

    void updateParticipants(SonobusAudioProcessor& processor, int count,
                            const Array<PeersContainerView::PendingPeerStatus>& pending)
    {
        while (participantTiles.size() > count)
            participantTiles.removeLast();
        const bool added = participantTiles.size() < count;
        while (participantTiles.size() < count) {
            auto* tile = participantTiles.add(new ParticipantTile(processor, participantTiles.size()));
            tile->staggerReveal(participantTiles.size() * 70.0);
            participantList.addAndMakeVisible(tile);
        }
        for (int i = 0; i < count; ++i)
            participantTiles[i]->update(processor, i);

        while (pendingTiles.size() > pending.size())
            pendingTiles.removeLast();
        while (pendingTiles.size() < pending.size()) {
            auto* tile = pendingTiles.add(new PendingTile());
            tile->advanced.onClick = advanced.onClick;
            participantList.addAndMakeVisible(tile);
        }
        for (int i = 0; i < pending.size(); ++i)
            pendingTiles[i]->update(pending.getReference(i));

        const int total = count + pending.size();
        peers.setVisible(inRoom && total > 0);
        waiting.setVisible(inRoom && total == 0);
        if (added || participantTiles.size() + pendingTiles.size() != lastTileCount) {
            lastTileCount = participantTiles.size() + pendingTiles.size();
            layoutTiles();
        }
    }

    void layoutTiles()
    {
        const int total = participantTiles.size() + pendingTiles.size();
        if (total == 0)
            return;

        const int availW = peers.getMaximumVisibleWidth();
        const int availH = jmax(200, peers.getHeight() - 8);
        const int gap = 14;

        int cols = 1;
        if (total >= 5)
            cols = availW >= 620 ? 3 : 2;
        else if (total >= 3)
            cols = availW >= 560 ? 2 : 1;
        else if (total == 2)
            cols = availW >= 520 ? 2 : 1;

        const int rows = (total + cols - 1) / cols;
        int tileH = jlimit(120, total == 1 ? 320 : total <= 4 ? 200 : 152,
                           (availH - gap * (rows - 1)) / rows);
        int tileW = (availW - gap * (cols - 1) - 24) / cols;
        tileW = jmin(tileW, jmin(total == 1 ? 640 : 400, (int)(tileH * 2.3f)));

        int gridW = cols * tileW + (cols - 1) * gap;
        int gridH = rows * tileH + (rows - 1) * gap;
        const bool fits = gridH <= availH + 4;
        const int x0 = jmax(0, (availW - gridW) / 2);
        const int y0 = fits ? jmax(0, (availH - gridH) / 2) : 4;

        participantList.setSize(availW, jmax(gridH + 12, availH));
        auto place = [&](Component* c, int i) {
            const int r = i / cols, col = i % cols;
            c->setBounds(x0 + col * (tileW + gap), y0 + r * (tileH + gap), tileW, tileH);
        };
        for (int i = 0; i < participantTiles.size(); ++i)
            place(participantTiles[i], i);
        for (int i = 0; i < pendingTiles.size(); ++i)
            place(pendingTiles[i], i + participantTiles.size());
    }

    void resized() override
    {
        auto area = getLocalBounds();

        advanced.setBounds(area.removeFromTop(44).removeFromRight(110).reduced(0, 8));

        if (inRoom) {
            // Header band: room name left, invite actions trailing the title
            auto header = area.removeFromTop(70).reduced(26, 0);
            title.setFont(roomFont(22.0f, Font::bold));
            auto titleRow = header.removeFromTop(30);
            const int titleW = title.getFont().getStringWidth(title.getText()) + 6;
            auto titleZone = titleRow.removeFromLeft(jmin(titleRow.getWidth(), titleW + 190));
            title.setBounds(titleZone.removeFromLeft(titleW));
            copy.setBounds(titleZone.removeFromLeft(84).reduced(0, 2));
            titleZone.removeFromLeft(6);
            copyCode.setBounds(titleZone.removeFromLeft(84).reduced(0, 2));
            header.removeFromTop(2);
            roomLink.setBounds(header.removeFromTop(18));
            area.removeFromTop(2);

            // Floating control bar along the bottom
            controlBarHeight = 64;
            auto barArea = area.removeFromBottom(controlBarHeight + 12).reduced(16, 0).removeFromTop(controlBarHeight);
            const int barW = jmin(barArea.getWidth(), 660);
            controls.setBounds(barArea.withSizeKeepingCentre(barW, controlBarHeight));
            layoutControls();

            area.removeFromBottom(6);
            waiting.setJustificationType(Justification::centred);
            waiting.setFont(roomFont(15.5f));
            auto wa = area.reduced(30, 0);
            waiting.setBounds(wa.withY((int)(wa.getCentreY() + 40)).withHeight(22));
            peers.setBounds(area);
            layoutTiles();
        } else {
            // Home: single centred column
            controlBarHeight = 0;
            controls.setBounds({});
            peers.setBounds({});
            waiting.setBounds({});
            roomLink.setBounds({});
            copy.setBounds({});
            copyCode.setBounds({});

            const int w = jmin(area.getWidth() - 48, 460);
            formWidth = w;
            auto col = Rectangle<int>(area.getCentreX() - w / 2, 0, w, area.getHeight());
            // content column is roughly 600pt tall; bias slightly above true centre
            int y = jmax(30, (area.getHeight() - 600) / 2 + 10);

            auto place = [&](Component& c, int h, int gapAfter) {
                c.setBounds(col.getX(), y, w, h);
                y += h + gapAfter;
            };

            intro.setJustificationType(Justification::centred);
            title.setFont(roomFont(34.0f, Font::bold));
            title.setJustificationType(Justification::centred);
            subtitle.setJustificationType(Justification::centred);
            intro.setBounds(col.getX(), y, w, 16);
            y += 16 + 8;
            title.setBounds(col.getX(), y, w, 44);
            y += 44 + 8;
            subtitle.setBounds(col.getX(), y, w, 20);
            y += 20 + 38;

            nameLabel.setBounds(col.getX(), y, w, 16);
            y += 16 + 6;
            name.setBounds(col.getX(), y, w, 50);
            y += 50 + 20;

            codeLabel.setBounds(col.getX(), y, w, 16);
            y += 16 + 6;
            code.setBounds(col.getX(), y, w - 102, 50);
            join.setBounds(col.getX() + w - 92, y, 92, 50);
            y += 50 + 32;

            // hairline separator position recorded for paint()
            separators.clear();
            separators.add(y);
            separatorLabel = TRANS("SERVER & OTHER OPTIONS").toUpperCase();
            y += 26;

            serverLabel.setBounds(col.getX(), y, w, 16);
            y += 16 + 6;
            server.setBounds(col.getX(), y, w, 46);
            y += 44 + 26;

            create.setBounds(col.getX(), y, w, 50);
            y += 50 + 8;
            lobby.setBounds(col.getX(), y, w, 34);
            y += 34 + 24;

            // footer links centred as a pair
            const int fw = 110;
            const int fx = col.getCentreX() - fw - 10;
            micTest.setBounds(fx, y, fw, 26);
            audioSettings.setBounds(fx + fw + 20, y, fw + 10, 26);
            footerLinksY = y + 26;
            y += 26;
        }
        showChipBoundsOnly();
        repaint();
    }

    void layoutControls()
    {
        auto c = controls.getLocalBounds().reduced(14, 0);
        leave.setBounds(c.removeFromRight(96).reduced(0, 13));
        c.removeFromRight(8);
        mute.setBounds(c.removeFromRight(128).reduced(0, 11));
        c.removeFromRight(10);
        audioSettings.setBounds(c.removeFromRight(42).reduced(0, 11));
        c.removeFromRight(16);
        reverb.setBounds(c.removeFromLeft(96).reduced(0, 13));
        c.removeFromLeft(14);
        // own monogram: the user's presence in the room
        selfAvatarBounds = Rectangle<float>((float)c.getX() + 2.0f, (float)c.getCentreY() - 19.0f, 38.0f, 38.0f);
        c.removeFromLeft(52);
        // input level strip sits vertically centred next to the avatar;
        // the device-buffer detail moved into the meter's tooltip
        meter.setBounds(c.reduced(2, 0).withSizeKeepingCentre(jmax(60, c.getWidth() - 4), 5));
        inputLabel.setBounds({});
    }

    void showChipBoundsOnly() {}

    void paintWaitingFigure(Graphics& g)
    {
        // centred on the tile area (peers' region), not on the text label
        auto wb = peers.getBounds().toFloat();
        const float cx = wb.getCentreX();
        const float cy = wb.getCentreY() - 14.0f;
        const double nowMs = Time::getMillisecondCounterHiRes();
        const float breath = 0.5f + 0.5f * (float)std::sin(nowMs / 900.0);
        // two expanding ripple rings: the room is listening for someone
        for (int i = 0; i < 2; ++i) {
            const float phase = (float)std::fmod(nowMs / 2400.0 + i * 0.5, 1.0);
            const float r = 26.0f + phase * 30.0f;
            g.setColour(violetAccent.withAlpha(0.22f * (1.0f - phase)));
            g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.5f);
        }
        // ghost avatar disc
        const float r = 24.0f;
        g.setColour(surface.interpolatedWith(surfaceHigh, breath * 0.5f));
        g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour(edge);
        g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.0f);
        // person silhouette
        g.setColour(textMuted.interpolatedWith(textPrimary, breath * 0.7f));
        g.fillEllipse(cx - 5.0f, cy - 11.0f, 10.0f, 10.0f);          // head
        Path body;
        body.addEllipse(cx - 9.0f, cy + 2.0f, 18.0f, 16.0f);
        g.fillPath(body, AffineTransform::identity);
        g.setColour(surface);
        g.fillRect(Rectangle<float>(cx - 12.0f, cy + 10.5f, 24.0f, 10.0f)); // crop bottom of the shoulders oval
    }

    void paintSelfAvatar(Graphics& g)
    {
        if (selfAvatarBounds.getWidth() <= 0.0f)
            return;
        auto local = selfAvatarBounds;
        const bool mutedNow = mute.getToggleState();
        // deterministic violet-leaning hue from the user's own name
        uint32 h = 5381;
        for (const auto c : selfName)
            h = h * 33 + (uint32)c;
        static const float hues[] = { 0.74f, 0.55f, 0.94f, 0.45f, 0.63f, 0.85f, 0.36f, 0.70f, 0.50f, 0.90f };
        const float hue = hues[h % 10];
        const Colour fill = Colour::fromHSV(hue, 0.48f, 0.38f, 1.0f);
        g.setColour(fill.withMultipliedAlpha(mutedNow ? 0.55f : 1.0f));
        g.fillEllipse(local);
        g.setColour(Colour(0x30ffffff));
        g.drawEllipse(local.reduced(0.5f), 1.0f);
        g.setColour(Colour(0xf2ffffff).withMultipliedAlpha(mutedNow ? 0.6f : 1.0f));
        g.setFont(roomFont(local.getWidth() * 0.42f, Font::bold));
        g.drawText(selfInitial, local.toNearestInt(), Justification::centred);
        if (mutedNow) {
            g.setColour(redMutedText);
            const float cx = local.getCentreX(), cy = local.getCentreY();
            const float r = local.getWidth() * 0.5f;
            g.drawLine(cx - r * 0.7f, cy + r * 0.7f, cx + r * 0.7f, cy - r * 0.7f, 1.8f);
        }
    }

    void updateSelfIdentity(const String& userName)
    {
        selfName = userName;
        selfInitial = userName.isNotEmpty() ? userName.substring(0, 1).toUpperCase() : "?";
    }

    // ---- child components -------------------------------------------------
    SimpleRoomLookAndFeel look;
    Label intro { {}, TRANS("MUSIC TOGETHER, LIVE") };
    Label title { {}, TRANS("SonoRoom") };
    Label subtitle { {}, TRANS("Create a room or join a friend to start playing.") };
    Label nameLabel { {}, TRANS("YOUR NAME") };
    Label serverLabel { {}, TRANS("SERVER ADDRESS") };
    Label codeLabel { {}, TRANS("ROOM CODE OR INVITE LINK") };
    Label roomLink;
    String shareableRoomCode, shareableRoomLink;
    Label inputLabel { {}, TRANS("Your input") };
    Label waiting { {}, TRANS("Waiting for someone to join. Send them your link.") };
    Label chip;
    TextEditor name, server, code;

    RoomButton advanced { RoomButton::Style::ghost };
    RoomButton audioSettings { RoomButton::Style::ghost };
    RoomButton micTest { RoomButton::Style::ghost };
    RoomButton join { RoomButton::Style::primary };
    RoomButton create { RoomButton::Style::primary };
    RoomButton lobby { RoomButton::Style::ghost };
    RoomButton copy { RoomButton::Style::pill };
    RoomButton copyCode { RoomButton::Style::pill };
    RoomButton leave { RoomButton::Style::danger };
    RoomButton mute { RoomButton::Style::pill };
    RoomButton reverb { RoomButton::Style::pill };

    SendLevelMeter meter;
    Component participantList;
    OwnedArray<ParticipantTile> participantTiles;
    OwnedArray<PendingTile> pendingTiles;
    Viewport peers;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> muteAttachment;

    // The floating control bar: paints its own pill behind the controls.
    class ControlBar : public Component
    {
    public:
        explicit ControlBar(RoomSurface& ownerIn) : owner(ownerIn) {}
        void paint(Graphics& g) override { owner.paintControlsBackground(g, getLocalBounds()); }
        void paintOverChildren(Graphics& g) override { owner.paintSelfAvatar(g); }
    private:
        RoomSurface& owner;
    };

    ControlBar controls { *this };
    String selfName, selfInitial;
    Rectangle<float> selfAvatarBounds;
    int footerLinksY = 0;
    bool inRoom = false;
    int formWidth = 0;
    int controlBarHeight = 0;
    int lastTileCount = -1;
    double chipSinceMs = 0.0;
    Array<int> separators;
    String separatorLabel;

    friend class ParticipantTile;
};

void SonobusAudioProcessorEditor::RoomSurfaceDeleter::operator()(RoomSurface* surface) const
{
    delete surface;
}

void SonobusAudioProcessorEditor::setupSimpleRoom()
{
    roomHome.reset(new RoomSurface(processor));
    roomHome->advanced.setButtonText(TRANS("Advanced"));
    roomHome->audioSettings.setButtonText(TRANS("Audio settings"));
    roomHome->micTest.setButtonText(TRANS("Mic test"));
    roomHome->join.setButtonText(TRANS("Join"));
    roomHome->create.setButtonText(TRANS("Create room"));
    roomHome->lobby.setButtonText(TRANS("Lobby"));
    roomHome->copy.setButtonText(TRANS("Copy link"));
    roomHome->copyCode.setButtonText(TRANS("Copy code"));
    roomHome->leave.setButtonText(TRANS("Leave"));
    roomHome->mute.setButtonText(TRANS("Mute"));
    roomHome->reverb.setButtonText(TRANS("Reverb"));
    roomHome->name.setText(processor.getCurrentUsername(), false);
    roomHome->name.onTextChange = [this] {
        const auto name = roomHome->name.getText().trim();
        if (name.isNotEmpty())
            processor.setCurrentUsername(name);
    };
    roomHome->code.onReturnKey = [this] { joinFromInvite(roomHome->code.getText()); };
    roomHome->server.setText(processor.getRoomServerAddress(), false);
    roomHome->server.onTextChange = [this] { processor.setRoomServerAddress(roomHome->server.getText().trim()); };
    roomHome->server.onReturnKey = [this] {
        if (roomHome->code.getText().isNotEmpty())
            joinFromInvite(roomHome->code.getText());
    };
    roomHome->join.onClick = roomHome->code.onReturnKey;
    roomHome->create.onClick = [this] {
        if (processor.isRetryingServerConnection()) {
            processor.disconnectFromServer();
            roomHome->showChip({});
            updatePeerState(true);
        } else {
            joinFromInvite(RoomInvite::createCode(), {}, true);
        }
    };
    roomHome->lobby.onClick = [this] {
        AooServerConnectionInfo info;
        if (readSimpleRoomServer(info)) {
            showConnectPopup(true);
            mConnectView->setUsernameFields(processor.getCurrentUsername());
            mConnectView->showPublicGroupTab();
        }
    };
    roomHome->copy.onClick = [this] {
        SystemClipboard::copyTextToClipboard(roomHome->shareableRoomLink);
        roomHome->showChip(TRANS("Link copied."));
    };
    roomHome->copyCode.onClick = [this] {
        SystemClipboard::copyTextToClipboard(roomHome->shareableRoomCode);
        roomHome->showChip(TRANS("Code copied."));
    };
    roomHome->leave.onClick = [this] {
        processor.disconnectFromServer();
        roomHome->showChip({});
        updatePeerState(true);
    };
    roomHome->reverb.onClick = mSharedReverbButton.onClick;
    roomHome->advanced.onClick = [this] { showSimpleRoom(false); };
    roomHome->audioSettings.onClick = [this] {
        if (showStandaloneAudioSettings)
            showStandaloneAudioSettings();
    };
    roomHome->micTest.onClick = [this] {
        DialogWindow::LaunchOptions options;
        options.content.setOwned(new RoomMicTest(processor));
        options.dialogTitle = TRANS("Mic Test");
        options.dialogBackgroundColour = options.content->getLookAndFeel().findColour(ResizableWindow::backgroundColourId);
        options.componentToCentreAround = this;
        options.escapeKeyTriggersCloseButton = true;
        options.useNativeTitleBar = true;
        options.resizable = false;
        micTestDialog = options.launchAsync();
    };
    simpleViewButton.setButtonText(TRANS("Simple view"));
    simpleViewButton.onClick = [this] { showSimpleRoom(true); };
    mTopLevelContainer->addAndMakeVisible(simpleViewButton);
    addAndMakeVisible(roomHome.get());
    showSimpleRoom(true);
}

bool SonobusAudioProcessorEditor::isSimpleRoomVisible() const
{
    return roomHome && roomHome->isVisible();
}

bool SonobusAudioProcessorEditor::layoutSimpleRoom(juce::Rectangle<int> bounds)
{
    if (!isSimpleRoomVisible())
        return false;

    roomHome->setBounds(bounds);
    roomHome->resized();
    return true;
}

void SonobusAudioProcessorEditor::setSimpleRoomStatus(const String& status)
{
    if (roomHome)
        roomHome->showChip(status);
}

void SonobusAudioProcessorEditor::refreshSimpleRoomParticipants()
{
    if (!isSimpleRoomVisible() || !currConnected || currGroup.isEmpty())
        return;

    const auto rate = processor.getSampleRate();
    const auto block = processor.getBlockSize();
    roomHome->inputLabel.setText({}, dontSendNotification);
    roomHome->meter.setTooltip(rate > 0 && block > 0
        ? TRANS("Your input") + " - " + TRANS("Device buffer") + ": " + String(1000.0 * block / rate, 1) + " ms"
        : TRANS("Your input"));
    roomHome->updateSelfIdentity(processor.getCurrentUsername());
    roomHome->updateParticipants(processor, processor.getNumberRemotePeers(),
                                 mPeerContainer->getPendingPeers(currGroup));
    roomHome->layoutTiles();
}

void SonobusAudioProcessorEditor::handleURL(const String & urlstr, const String & usernameOverride)
{
    const auto text = urlstr.trim().unquoted();
    if (text.startsWithIgnoreCase("sonoroom://") || RoomInvite::isParameterLink(URL(text))) {
        if (currConnected && currGroup.isNotEmpty()) {
            if (roomHome && roomHome->isVisible())
                roomHome->showChip(TRANS("Leave your current room before opening another invitation."));
            return;
        }
        joinFromInvite(text, usernameOverride);
    }
}

void SonobusAudioProcessorEditor::joinFromInvite(const String& text, const String& usernameOverride, bool creating)
{
    if (roomJoinPending || processor.isRetryingServerConnection())
        return;

    if (roomHome && usernameOverride.isNotEmpty()) {
        if (!isSimpleRoomVisible())
            showSimpleRoom(true);
        roomHome->name.setText(usernameOverride.substring(0, AooServerConnectionInfo::maxNicknameLength), false);
    }

    const auto name = roomHome && roomHome->isVisible()
        ? roomHome->name.getText().trim() : processor.getCurrentUsername();
    if (name.isEmpty()) {
        if (roomHome) {
            roomHome->code.setText(text, false);
            roomHome->showChip(TRANS("Enter your name first."));
            if (roomHome->name.isShowing())
                roomHome->name.grabKeyboardFocus();
        }
        return;
    }

    AooServerConnectionInfo info {};
    info.userName = name;
    const auto link = RoomInvite::extractLink(text);
    const auto& invite = link.isNotEmpty() ? link : text;
    const auto shortInvite = RoomInvite::parseShortInvite(invite);
    info.groupName = shortInvite.code;
    info.serverHost = shortInvite.server.host;
    info.serverPort = shortInvite.server.port;
    const URL url(invite);
    if (info.groupName.isEmpty()
        && (!mConnectView->handleSonobusURL(url, info)
            || info.groupName.length() > AooServerConnectionInfo::maxRoomNameLength)) {
        if (roomHome)
            roomHome->showChip(TRANS("Enter a valid room code or invitation link."));
        return;
    }

    if (roomHome)
        roomHome->code.setText(invite, false);
    if (info.serverHost.isNotEmpty()) {
        processor.setRoomServerAddress(RoomServerAddress::Address { info.serverHost, info.serverPort }.toString());
        updateSimpleRoomServerField();
    } else if (!readSimpleRoomServer(info)) {
        return;
    }

    if (roomHome) {
        roomJoinPending = true;
        if (creating)
            roomCodeToCopy = RoomInvite::shareableCode(info.groupName, { info.serverHost, info.serverPort });
        roomHome->showChip(TRANS("Joining room..."));
        roomHome->join.setEnabled(false);
        roomHome->create.setEnabled(false);
        roomHome->lobby.setEnabled(false);
    }
    mConnectView->connectWithInfo(info);
}

bool SonobusAudioProcessorEditor::readSimpleRoomServer(AooServerConnectionInfo& info)
{
    const auto address = RoomServerAddress::parse(isSimpleRoomVisible() ? roomHome->server.getText()
                                                                      : processor.getRoomServerAddress());
    if (!address) {
        const auto message = TRANS("Enter a server address (host[:port]).");
        if (roomHome) {
            showSimpleRoom(true);
            roomHome->showChip(message);
            if (roomHome->server.isShowing())
                roomHome->server.grabKeyboardFocus();
        } else {
            AlertWindow::showMessageBoxAsync(AlertWindow::InfoIcon, TRANS("Server address required"), message);
        }
        return false;
    }
    processor.setRoomServerAddress(address.toString());
    info.serverHost = address.host;
    info.serverPort = address.port;
    return true;
}

void SonobusAudioProcessorEditor::updateSimpleRoomServerField()
{
    if (roomHome)
        roomHome->server.setText(processor.getRoomServerAddress(), false);
}

void SonobusAudioProcessorEditor::finishInviteJoin(const String& status)
{
    if (!roomJoinPending)
        return;
    roomJoinPending = false;
    auto copyStatus = status;
    if (copyStatus.isEmpty() && roomCodeToCopy.isNotEmpty()) {
        SystemClipboard::copyTextToClipboard(roomCodeToCopy);
        copyStatus = TRANS("Room created. Code copied.");
    }
    roomCodeToCopy.clear();
    roomHome->join.setEnabled(true);
    roomHome->create.setEnabled(true);
    roomHome->lobby.setEnabled(true);
    roomHome->showChip(copyStatus);
}

void SonobusAudioProcessorEditor::showSimpleRoom(bool show)
{
    if (show != roomHome->isVisible()) {
        const auto name = processor.getCurrentUsername();
        if (show) {
            roomHome->name.setText(name, false);
            updateSimpleRoomServerField();
        } else
            mConnectView->setUsernameFields(name);
    }
    if (show)
        showConnectPopup(false);
    roomHome->setVisible(show);
    mTopLevelContainer->setVisible(!show);
    if (mMenuBar)
        mMenuBar->setLookAndFeel(show ? &roomHome->look : nullptr);
    if (tooltipWindow)
        tooltipWindow->enableDarkMode(show);
    updateSimpleRoom();
    updateLayout();
    resized();
}

void SonobusAudioProcessorEditor::updateSimpleRoom()
{
    if (!roomHome)
        return;

    const bool joined = currConnected && currGroup.isNotEmpty();
    const bool reconnecting = processor.isRetryingServerConnection();
    roomHome->setRoom(joined);
    roomHome->create.setButtonText(reconnecting ? TRANS("Cancel reconnect") : TRANS("Create room"));
    roomHome->join.setEnabled(!roomJoinPending && !reconnecting);
    roomHome->lobby.setEnabled(!roomJoinPending && !reconnecting);
    if (joined && isSimpleRoomVisible())
        refreshSimpleRoomParticipants();
    else
        roomHome->updateParticipants(processor, 0, {});
    roomHome->title.setText(joined ? TRANS("Room") + " " + currGroup : TRANS("SonoRoom"), dontSendNotification);
    const auto code = RoomInvite::parseCode(currGroup);
    const bool shortInvite = code.isNotEmpty() && code == currGroup && !currConnectionInfo.groupIsPublic
        && currConnectionInfo.groupPassword.isEmpty();
    roomHome->copy.setVisible(joined && shortInvite);
    roomHome->copyCode.setVisible(joined && shortInvite);
    const auto server = RoomServerAddress::Address { currConnectionInfo.serverHost, currConnectionInfo.serverPort };
    roomHome->shareableRoomCode = shortInvite ? RoomInvite::shareableCode(code, server) : String();
    roomHome->shareableRoomLink = shortInvite ? RoomInvite::link(code, server) : String();
    roomHome->roomLink.setText(shortInvite ? roomHome->shareableRoomCode : TRANS("Use Advanced to share this room."), dontSendNotification);
    const bool muted = processor.getValueTreeState().getRawParameterValue(SonobusAudioProcessor::paramMainSendMute)->load() > 0;
    roomHome->mute.setButtonText(muted ? TRANS("Unmute") : TRANS("Mute"));
    roomHome->mute.setIcon(muted ? RoomButton::Icon::micMuted : RoomButton::Icon::mic);
    roomHome->controls.repaint();

    if (roomHome->isVisible())
        resized();
}
