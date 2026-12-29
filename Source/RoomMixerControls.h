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

juce::Font stripFont(float height, int style = juce::Font::plain);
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
    PowerIcon();

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;
};

// ---------------------------------------------------------------------------
// PresetIcon: compact 3-line preset menu icon button matching PowerIcon chrome.
// ---------------------------------------------------------------------------
class PresetIcon final : public juce::Button
{
public:
    PresetIcon();

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;
};

// ---------------------------------------------------------------------------
// AddIcon: compact plus glyph button matching PowerIcon / PresetIcon chrome.
// ---------------------------------------------------------------------------
class AddIcon final : public juce::Button
{
public:
    AddIcon();

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;
};

// ---------------------------------------------------------------------------
// StudioButton: compact rectangular Studio One console button.
// ---------------------------------------------------------------------------
class StudioButton final : public juce::Button
{
public:
    enum class Icon { none, mute, micMute };

    explicit StudioButton(const juce::String& label, juce::Colour activeColour = console::blue);

    void setIcon(Icon newIcon);

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;

private:
    juce::Colour active;
    Icon icon = Icon::none;
};

// ---------------------------------------------------------------------------
// ToolbarIconButton: crisp vector icon-only button for console toolbar
// actions (Undo, Redo, Insert height +/-, Recording folder/settings).
// ---------------------------------------------------------------------------
class ToolbarIconButton final : public juce::Button
{
public:
    enum class Icon { undo, redo, minus, plus, folder, gear };

    explicit ToolbarIconButton(Icon iconIn);

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;

private:
    Icon icon;
};

// ---------------------------------------------------------------------------
// RecordToolbarButton: compact one-click multitrack record button for the
// console toolbar. Idle shows a subtle red dot + REC; recording shows solid
// red active fill with a crisp stop square, elapsed MM:SS / H:MM:SS timer,
// and an optional '!' suffix when dropped samples are detected.
// ---------------------------------------------------------------------------
class RecordToolbarButton final : public juce::Button
{
public:
    RecordToolbarButton();

    void setRecordingState(bool recording, double elapsedSec, uint64_t droppedSamples);
    bool isRecordingActive() const noexcept { return recordingActive; }

    static juce::String formatElapsedTime(double elapsedSec);

    void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;

private:
    bool recordingActive = false;
    int64_t displayedSeconds = 0;
    bool hasDroppedSamples = false;
};

// ---------------------------------------------------------------------------
// PanBar: horizontal center-origin pan control. Drag to pan, double-click
// resets to centre. Painted flat with the Studio One blue fill.
// ---------------------------------------------------------------------------
class PanBar final : public juce::Slider
{
public:
    PanBar();

    std::function<void(double startValue, double endValue)> onUserChangeCommitted;

    void paint(juce::Graphics& g) override;

    void mouseDown(const juce::MouseEvent& e) override;

    void mouseUp(const juce::MouseEvent& e) override;

    void mouseDoubleClick(const juce::MouseEvent& e) override;

    bool keyPressed(const juce::KeyPress& key) override;

private:
    void commitChange(double startValue, double endValue);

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
    StudioFader();

    ~StudioFader() override;

    std::function<void(double startValue, double endValue)> onUserChangeCommitted;

    void setSnapToMousePreference(bool /*snap*/);
    bool getSnapToMousePreference() const;

    static double computeRelativeNorm(double startNorm, double dragStartY, double currentY,
                                      double trackLength) noexcept;

    void setLiveSmoothEnabled(bool enabled);
    bool isLiveSmoothEnabled() const;

    void setLiveSmoothDurationMs(int ms);
    int getLiveSmoothDurationMs() const;

    bool isGhostGliding() const;

    void cancelGhostGlide();

    void paint(juce::Graphics& g) override;

    float positionForValue(double value, float top, float bottom) const;

    void mouseDown(const juce::MouseEvent& e) override;

    void mouseDrag(const juce::MouseEvent& e) override;

    void mouseUp(const juce::MouseEvent&) override;

    void mouseDoubleClick(const juce::MouseEvent& e) override;

    bool keyPressed(const juce::KeyPress& key) override;

    static constexpr float capHeight = 14.0f;
    static constexpr float capWidth = 26.0f;

private:
    float trackTop() const;
    float trackBottom() const;

    double proportionForY(float y) const;

    double valueForY(float y) const;

    void timerCallback() override;

    void beginGesture(double startValue);

    void commitGesture(bool onlyIfChanged);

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
struct MeterFrameTimer final : private juce::Timer {
    std::function<void(double)> onTick;
    void start(std::function<void(double)> cb, int hz = 60)
    {
        onTick = std::move(cb);
        startTimerHz(hz);
    }
    void stop()
    {
        stopTimer();
        onTick = {};
    }
    ~MeterFrameTimer() override { stopTimer(); }

private:
    void timerCallback() override
    {
        if (onTick)
            onTick(juce::Time::getMillisecondCounterHiRes() * 0.001);
    }
};

class PeakMeter final : public juce::Component, public juce::SettableTooltipClient
{
public:
    PeakMeter();
    ~PeakMeter() override;

    void refreshLocalizedText();

    std::function<void()> onResetClip;

    void setMeterSource(foleys::LevelMeterSource* newSource, int numChannels, int startChannel = 0);

    void setRawPeakMode();
    void setRawPeakMode(int numChannels);
    void pushRawPeak(float peak);
    void pushRawPeak(float left, float right);
    void resetPendingPeaks();

    void tick();
    void tick(double timestampSec);
    uint64_t getTickCount() const noexcept { return tickCount; }

    void setShowGainReduction(bool show);
    bool isShowingGainReduction() const;

    void setGainReductionDb(float grDb);
    float getGainReductionDb() const;

    void setClipLatched(bool latched);
    bool isClipLatched() const;

    void paint(juce::Graphics& g) override;

    void mouseDown(const juce::MouseEvent& e) override;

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

    bool isClipVisible() const;

    juce::Rectangle<float> clipBadgeHitBounds() const;

    Layout computeLayout() const;

    void drawGainReduction(juce::Graphics& g, juce::Rectangle<float> lane);

    static float fractionForDb(float db);

    void drawScale(juce::Graphics& g, const Layout& layout) const;

    void drawReferenceLines(juce::Graphics& g, const Layout& layout) const;

    void drawChannel(juce::Graphics& g, juce::Rectangle<float> lane, int ch);

    foleys::LevelMeterSource* source = nullptr;
    int sourceStartChannel = 0;
    int channels = 1;
    float level[2] = { 0.0f, 0.0f };
    float hold[2] = { 0.0f, 0.0f };
    float rawPeak = 0.0f;
    float rawPeakR = 0.0f;
    bool showGainReduction = false;
    float gainReductionDb = 0.0f;
    float lastRenderedGrDb = 0.0f;
    bool clipLatched = false;
    bool lastClipVisible = false;
    double lastVBlankSec = -1.0;
    uint64_t tickCount = 0;
};

// ---------------------------------------------------------------------------
// LufsReadoutPlate: full-width integrated loudness readout with click-to-reset.
// Two-row layout when tall enough, compact single-row layout otherwise.
// ---------------------------------------------------------------------------
class LufsReadoutPlate final : public juce::Component, public juce::SettableTooltipClient
{
public:
    LufsReadoutPlate();

    void refreshLocalizedText();

    void setIntegratedLufs(float lufs);

    std::function<void()> onResetLufs;

    void mouseMove(const juce::MouseEvent&) override;

    void mouseExit(const juce::MouseEvent&) override;

    void mouseDown(const juce::MouseEvent&) override;

    void paint(juce::Graphics& g) override;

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
    ValuePlate();

    std::function<void()> onDoubleClick;
    void setText(const juce::String& text);
    void mouseDoubleClick(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void paint(juce::Graphics& g) override;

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
    ChannelModeBadge();

    bool setNumChannels(int ch);

    void refreshTooltip();

    int getPreferredWidth() const;

    void paint(juce::Graphics& g) override;

private:
    int numChannels = 0;
};

} // namespace roommixer
