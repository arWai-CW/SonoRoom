#pragma once

// Studio One style console mixer for the SonoRoom room surface.
// Peer, Metronome, Shared Reverb and Master channels share one identical
// vertical strip chrome so every horizontal band lines up across the console.

#include "RoomMixerInsertRack.h"
#include "RoomMixerInputsStrip.h"
#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace roommixer
{
// ---------------------------------------------------------------------------
// Shared mixer helpers: latency badges, async insert-chain restore for undo,
// shared reverb snapshot capture/restore, and insert rack undo wiring.
// ---------------------------------------------------------------------------
namespace detail
{
struct LatencyBadgeInfo
{
    int samples = 0;
    double sampleRate = 48000.0;
    bool warn = false;
    bool high = false;
};

LatencyBadgeInfo latencyBadgeFor(int samples, double sampleRate);

juce::String fxTooltipWithLatency(const juce::String& base, const LatencyBadgeInfo& info);

void paintLatencyOverlay(juce::Graphics& g, juce::Rectangle<int> bounds, const LatencyBadgeInfo& info);

bool snapshotsEqual(const std::vector<roomeffectpresets::SlotSnapshot>& a,
                    const std::vector<roomeffectpresets::SlotSnapshot>& b);

std::mutex& chainRestoreMutex();

uint64_t& chainRestoreCounter();

std::unordered_map<const roompeerreceive::Insert*, uint64_t>& chainRestoreGenerations();

bool isChainRestoreCurrent(const roompeerreceive::Insert* key, uint64_t generation);

// Restores a full 8-slot insert chain asynchronously on the message thread.
// A per-Insert generation token makes rapid undo/redo safe: stale plugin
// instantiation callbacks are discarded instead of overwriting newer state.
void applyInsertChainSnapshots(std::weak_ptr<roompeerreceive::Insert> weakTarget,
                               std::vector<roomeffectpresets::SlotSnapshot> slots, std::function<void()> onChanged);

void recordInsertChainUndo(juce::UndoManager& um, const juce::String& name,
                           std::weak_ptr<roompeerreceive::Insert> target,
                           std::vector<roomeffectpresets::SlotSnapshot> before,
                           std::vector<roomeffectpresets::SlotSnapshot> after, std::function<void()> onRestored);

void wireInsertRackUndo(InsertRack& rack, SonobusAudioProcessor& processor,
                        std::weak_ptr<roompeerreceive::Insert> target, std::function<void()> onRestored = {});

std::optional<roomeffectpresets::SlotSnapshot> captureSharedReverbSnapshot(SonobusAudioProcessor& processor);
} // namespace detail

// ---------------------------------------------------------------------------
// AuxSendBar: compact horizontal send slider placed in the Sends well for
// Aux 2 (Shared Delay / Glue Bus). Drag horizontally to adjust 0..200%,
// double-click to reset to OFF (0%), wheel to fine-tune.
// ---------------------------------------------------------------------------
class AuxSendBar final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit AuxSendBar(juce::Colour accentIn = juce::Colour(0xff9b6bff));

    void setLabel(const juce::String& labelIn);
    void setValue(float gainLinear);
    float getValue() const noexcept { return value; }

    std::function<void(float)> onValueChange;
    std::function<void(float startVal, float endVal)> onUserChangeCommitted;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override;

private:
    void setFromX(float x);

    juce::Colour accent;
    juce::String label{"AUX 2"};
    float value = 0.0f;
    float dragStartValue = 0.0f;
    bool dragging = false;
};

// ---------------------------------------------------------------------------
// CueVerticalMeterFader: all-in-one vertical headphone Cue mix fader layered
// directly over a live stereo output meter (scaled by the active Cue offset
// gain). Drag anywhere vertically to adjust -60..+6 dB (linear dB aligned to
// meter ticks); mouse wheel fine-tunes; double-click resets to 0.0 dB.
// ---------------------------------------------------------------------------
class CueVerticalMeterFader final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit CueVerticalMeterFader(juce::Colour accentIn = console::blue);

    void setDb(float dbIn);
    float getDb() const noexcept { return dbValue; }
    bool isDragging() const noexcept { return dragging; }

    void pushStereoLevels(float left, float right, double timestampSec);

    std::function<void(float)> onDbChange;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;

    static juce::String formatPlateText(float db);
    static float fractionForDb(float db) noexcept;

private:
    juce::Rectangle<float> trackBounds() const noexcept;
    void setDbFromY(float y);
    void setDbInternal(float nextDb, bool notify);

    juce::Colour accent;
    float dbValue = 0.0f;
    float level[2] = {0.0f, 0.0f};
    float hold[2] = {0.0f, 0.0f};
    double lastTickSec = -1.0;
    bool dragging = false;
};

// ---------------------------------------------------------------------------
// PeerStrip
// ---------------------------------------------------------------------------
class PeerStrip final : public StripBase
{
public:
    using Peer = SonobusAudioProcessor::MixerPeer;
    using Control = SonobusAudioProcessor::MixerControl;
    static constexpr int width = 100;

    PeerStrip(SonobusAudioProcessor& p, const Peer& peer,
              std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {});

    ~PeerStrip() override;

    bool matches(const Peer& peer) const;
    bool matchesInsert(const std::weak_ptr<roompeerreceive::Insert>& insert) const;
    const roompeerreceive::Insert* getInsertKey() const noexcept { return insertKey; }
    void pushPeerPeak(float peakL, float peakR, int numChannels);

    void refresh(const Peer& peer, int index);

    void layoutContent() override;

    void paintOverChildren(juce::Graphics& g) override;

private:
    void openInsertWindow();

    void change(Control control, double value);

public:
    void refreshLocalizedText() override;

private:
    void updateFxLatencyBadge();

    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    const roompeerreceive::Insert* insertKey = nullptr;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    AddIcon addButton;
    InsertRack insertRack;
    juce::Label sendStatus { {}, TRANS("Shared Reverb") };
    StudioButton preFaderButton { "Pre", console::amberSolo };
    AuxSendBar aux2SendBar;
    StudioButton mute { "M", console::redMute };
    StudioButton solo { "S", console::amberSolo };
    StudioButton abButton{"A", console::blue};
    juce::TextButton vcaBadge{"-"};
    int currentVcaGroup = roomvca::kUnassigned;
};

// ---------------------------------------------------------------------------
// SelfStreamStrip: the 'You (Stream)' console strip pinned at the far left.
// Drives the processor's dedicated stream-output insert chain so the OBS
// virtual device carries your effected voice, with local audition on 'S'.
// ---------------------------------------------------------------------------
class SelfStreamStrip final : public StripBase
{
public:
    static constexpr int width = 100;

    explicit SelfStreamStrip(
        SonobusAudioProcessor& p,
        std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {});

    ~SelfStreamStrip() override;

    void layoutContent() override;

    void paintOverChildren(juce::Graphics& g) override;

    void refreshLocalizedText() override;

    void pollPeak();

    void refresh();

private:
    void syncStreamOutputState(bool muted);

    void openInsertWindow();

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    AddIcon addButton;
    InsertRack insertRack;
    StudioButton streamToggle { "Stream Output", juce::Colour(0xff2ea67a) };
    AuxSendBar aux2SendBar;
    StudioButton mute { "M", console::redMute };
    StudioButton audition { "S", console::amberSolo };
    StudioButton abButton{"A", console::blue};
    juce::TextButton vcaBadge{"-"};
    int currentVcaGroup = roomvca::kUnassigned;
};

// ---------------------------------------------------------------------------
// MetronomeStrip
// ---------------------------------------------------------------------------
class MetronomeStrip final : public StripBase
{
public:
    static constexpr int width = 100;

    explicit MetronomeStrip(SonobusAudioProcessor& p);

    void layoutContent() override;

public:
    void refreshLocalizedText() override;

    void refresh();

    void tickBeatIndicator();

private:
    // ---------------------------------------------------------------------
    // BeatLedRow: multi-beat visual LED bar driven by lock-free audio state
    // (no juce::Timer; polled by roommixer::View's meter timer). Beat 1
    // highlights amber/gold; remaining beats highlight cool cyan/blue and
    // decay smoothly after each beat. Wraps cleanly to 2 rows for > 6 beats.
    // ---------------------------------------------------------------------
    class BeatLedRow final : public juce::Component
    {
    public:
        void updateState(const SonoAudio::MetronomeBeatState& nextState);
        int preferredHeight() const noexcept;
        void paint(juce::Graphics& g) override;

    private:
        SonoAudio::MetronomeBeatState state{};
        float displayedIntensity = 0.0f;
    };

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

        BpmEntry();

        void refreshDisplay();

        void paint(juce::Graphics& g) override;

        void resized() override;

    private:
        double clampBpm(double v) const;

        void commitText();

        void nudge(double delta);

        struct NudgeButton final : juce::Button
        {
            explicit NudgeButton(const juce::String& n);
            void paintButton(juce::Graphics& g, bool hovered, bool pressed) override;
        };

        juce::Label value;
        NudgeButton minus { "-" }, plus { "+" };
        juce::Rectangle<int> captionRect;
    };

    SonobusAudioProcessor& processor;
    PowerIcon power, sendsPower;
    BeatLedRow beatLedRow;
    juce::Slider bpm;
    BpmEntry bpmEntry;
    StudioButton tapButton{"Tap", juce::Colour(0xffe08b3e)};
    juce::ComboBox timeSigBox;
    juce::ComboBox subdivBox;
    juce::ComboBox soundBox;
    StudioButton syncHost { {}, console::blue }, record { {}, console::blue };
    StudioButton sendRow { {}, console::blue };
    StudioButton preFaderButton { {}, console::amberSolo };
    StudioButton streamRow { {}, juce::Colour(0xff2ea67a) };
    StudioButton muteButton { "M", console::redMute };
    StudioButton streamButton { "STR", juce::Colour(0xff2ea67a) };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> powerAttach, syncAttach, recordAttach, sendsPowerAttach, sendAttach, streamRowAttach, muteAttach, streamBtnAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> bpmAttach, gainAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> timeSigAttach, subdivAttach, soundAttach;
    int lastLedBeatsPerBar = 0;
};

// ---------------------------------------------------------------------------
// BackingTrackStrip: lock-free single-track backing track player strip in the
// right busBay beside MetronomeStrip. Supports async file picker + drag/drop,
// Play/Pause/Stop/Loop, seek bar + time display, Room Broadcast toggle + send
// gain, Stream toggle, Mute, volume fader, and stereo peak meter.
// ---------------------------------------------------------------------------
class BackingTrackStrip final : public StripBase, public juce::FileDragAndDropTarget
{
public:
    static constexpr int width = 100;

    explicit BackingTrackStrip(SonobusAudioProcessor& p);
    ~BackingTrackStrip() override = default;

    void layoutContent() override;
    void paintOverChildren(juce::Graphics& g) override;
    void refreshLocalizedText() override;
    void pollPeak();
    void refresh();

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    void openFileChooser();
    void loadDroppedOrChosenFile(const juce::File& file);
    static juce::String formatTime(double seconds);

    SonobusAudioProcessor& processor;
    std::unique_ptr<juce::FileChooser> fileChooser;
    AddIcon loadIcon;
    StudioButton loadButton{{}, juce::Colour(0xff34b3c8)};
    juce::Label trackNameLabel;
    StudioButton playPauseButton{">", juce::Colour(0xff34b3c8)};
    StudioButton stopButton{"[]", console::blue};
    StudioButton loopButton{"L", console::amberSolo};
    juce::Slider seekSlider;
    juce::Label timeLabel;
    PowerIcon sendsPower;
    StudioButton sendRoomRow{{}, juce::Colour(0xff34b3c8)};
    juce::Slider sendGainSlider;
    StudioButton muteButton{"M", console::redMute};
    StudioButton streamButton{"STR", juce::Colour(0xff2ea67a)};
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> sendsPowerAttach, sendRoomAttach, muteAttach,
        streamBtnAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> gainAttach, sendGainAttach;
    bool fileDragHover = false;
    bool userSeeking = false;
};

// ---------------------------------------------------------------------------
// SharedReverbStrip
// ---------------------------------------------------------------------------
class SharedReverbStrip final : public StripBase
{
public:
    static constexpr int width = 100;

    SharedReverbStrip(SonobusAudioProcessor& p, std::function<void()> openSharedReverbIn);

    void layoutContent() override;

    void paintOverChildren(juce::Graphics& g) override;

public:
    void refreshLocalizedText() override;

    void refresh();

private:
    class ReverbEditorWindow final : public juce::DocumentWindow
    {
    public:
        explicit ReverbEditorWindow(const juce::String& title, std::function<void()> onClosedIn = {});

        ~ReverbEditorWindow() override;

        void closeButtonPressed() override;

    private:
        std::function<void()> onClosed;
    };

    void openSharedReverbPluginEditor();

    void openReverbPicker(juce::Component& anchor);

    void handleHostButton();

    void showReverbContextMenu(juce::Point<int> screenPos);

    void syncMeterSource();

    void updateFxLatencyBadge(int, double, bool);

    SonobusAudioProcessor& processor;
    std::function<void()> openSharedReverb;
    PresetIcon setupButton;
    AddIcon addButton;
    InsertSlotRow reverbSlot;
    juce::Label status;
    StudioButton hostButton { {}, console::blue };
    StudioButton sendMuteButton { {}, console::amberSolo };
    StudioButton preFaderButton { {}, console::amberSolo };
    juce::Label listenerStatus;
    StudioButton mute { "M", console::redMute };
    StudioButton meterPreButton { "PRE", console::amberSolo };
    bool preFaderMeterActive = false;
    bool meterSourceBound = false;
};

// ---------------------------------------------------------------------------
// SharedAux2Strip: Aux 2 (Shared Delay / Glue Bus) with full 8-slot Insert
// Rack (supporting P4-1 cross-strip drag/drop, FX Chain Presets, and A/B
// Compare), editable bus label, MON/STR routing toggles, return fader, meter,
// mute, solo, and bypass.
// ---------------------------------------------------------------------------
class SharedAux2Strip final : public StripBase
{
public:
    static constexpr int width = 104;

    explicit SharedAux2Strip(
        SonobusAudioProcessor& p,
        std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {});
    ~SharedAux2Strip() override;

    void layoutContent() override;
    void refreshLocalizedText() override;
    void pollPeak();
    void refresh();

private:
    void openInsertWindow();

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    PowerIcon bypassAll;
    StudioButton abButton{"A", console::blue};
    PresetIcon presetButton;
    AddIcon addButton;
    InsertRack insertRack;
    juce::Label busNameLabel;
    StudioButton monButton{"MON", juce::Colour(0xff9b6bff)};
    StudioButton strButton{"STR", juce::Colour(0xff2ea67a)};
    StudioButton mute{"M", console::redMute};
    StudioButton solo{"S", console::amberSolo};
};

// ---------------------------------------------------------------------------
// MasterLimiterPanel: popover content for the built-in configurable limiter
// ---------------------------------------------------------------------------
class MasterLimiterPanel final : public juce::Component, private juce::Timer
{
public:
    explicit MasterLimiterPanel(SonobusAudioProcessor& p);

    ~MasterLimiterPanel() override;

    std::function<void()> onChanged;

    void paint(juce::Graphics& g) override;

    void resized() override;

    void visibilityChanged() override;

private:
    void wireSliderUndo(juce::Slider& slider, std::optional<double>& dragStart, double& committedValue,
                        const juce::String& actionName, std::function<void(SonobusAudioProcessor&, float)> setter,
                        std::function<float(const SonobusAudioProcessor&)> getter);

    void timerCallback() override;

    void syncFromProcessor();

    SonobusAudioProcessor& processor;
    juce::Label title, thresholdLabel, ceilingLabel, prePeakLabel, grLabel;
    juce::TextButton enableButton, resetButton;
    juce::Slider threshold, ceiling;
    std::optional<double> thresholdDragStart, ceilingDragStart;
    double thresholdCommitted = -1.0, ceilingCommitted = -0.2;
    bool syncing = false;
    juce::String lastPrePeakText, lastGrText;
};

// ---------------------------------------------------------------------------
// RecordingSettingsPanel: Studio One dark popover for P3-3 multitrack
// recording folder, stem toggles, lossless format, and self/stop behavior.
// ---------------------------------------------------------------------------
class RecordingSettingsPanel final : public juce::Component
{
public:
    explicit RecordingSettingsPanel(SonobusAudioProcessor& p);

    std::function<void()> onSettingsChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void syncFromProcessor();
    void updateFolderDisplay();
    void toggleStemOption(uint32 bit, StudioButton& button);
    void chooseFolder();
    void openFolder();

    SonobusAudioProcessor& processor;
    juce::Label title;
    juce::Label liveTakeNote;
    juce::Label folderHeader;
    juce::Label folderPath;
    juce::TextButton chooseButton;
    juce::TextButton openButton;
    juce::Label stemsHeader;
    StudioButton stemMix{"Master Mix", console::blue};
    StudioButton stemSelf{"Self", console::blue};
    StudioButton stemPeers{"Remote Peers", console::blue};
    StudioButton stemAux1{"Shared Aux 1", console::blue};
    StudioButton stemAux2{"Shared Aux 2", console::blue};
    StudioButton stemMixMinus{"Mix-Minus Self", console::blue};
    juce::Label formatLabel;
    juce::ComboBox formatBox;
    juce::Label behaviorHeader;
    StudioButton selfPreFxButton{"Self Pre-FX", console::amberSolo};
    StudioButton selfMuteSilenceButton{"Mute Self -> Silence", console::amberSolo};
    StudioButton openOnStopButton{"Open folder on stop", console::blue};
    std::unique_ptr<juce::FileChooser> fileChooser;
};

// ---------------------------------------------------------------------------
// MasterStrip: Pre-Limiter + Post-Limiter insert racks, Soft Limiter module,
// GR/CLIP metering and INT LUFS readout.
// ---------------------------------------------------------------------------
class MasterStrip final : public StripBase
{
public:
    static constexpr int width = 100;
    static constexpr int cueExtraWidth = 40; // 4px column gap + 36px Cue plate/meter column

    explicit MasterStrip(
        SonobusAudioProcessor& p,
        std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {});

    ~MasterStrip() override;

    int getEffectiveWidth() const noexcept;

    std::function<void()> onWidthChanged;

    void layoutContent() override;

    void paintOverChildren(juce::Graphics& g) override;

public:
    void refreshLocalizedText() override;

private:
    void updateLimiterSummary();

    void syncMasterControls();

    void updateRackHeaderLabels();

    void updateFxLatencyBadge();

    void openLimiterPanel();

    void openInsertWindow();

public:
    void pollMeterState(double nowSec = -1.0);

    void refresh();

    uint64_t getRefreshCount() const noexcept { return refreshCount; }

private:
    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    InsertRack preRack, postRack;
    juce::Label preLabel, postLabel;
    PresetIcon panelMenuButton;
    AddIcon preAddButton, postAddButton;
    PowerIcon limiterPower;
    juce::TextButton limiterSummary;
    StudioButton targetButton { "Stream", console::blue };
    StudioButton monButton { "MON", console::amberSolo };
    StudioButton mute { "M", console::redMute };
    StudioButton cueButton{"CUE", console::blue};
    ValuePlate cueDbPlate;
    CueVerticalMeterFader cueMeterFader{console::blue};
    bool lastMonVisible = false;
    bool lastCueLayoutActive = false;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> wetAttach;
    uint64_t refreshCount = 0;
};

// ---------------------------------------------------------------------------
// InputBayResizer: 6px draggable vertical bar between the input bay and the
// scrollable peer bay, or a 12px slim drawer tab when the input bay is
// collapsed flush to the left edge. Click the tab (or Enter/Space) to toggle;
// drag to resize or collapse. Double-click resets; Left/Right adjust by 12px.
// ---------------------------------------------------------------------------
class InputBayResizer final : public juce::Component, public juce::SettableTooltipClient
{
public:
    InputBayResizer();

    void setCollapsed(bool c);

    bool isCollapsed() const;

    std::function<void()> onDragStart;
    std::function<void(int)> onDragDelta;
    std::function<void(int)> onStep;
    std::function<void()> onReset;
    std::function<void()> onClickToggle;

    void mouseEnter(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void paint(juce::Graphics& g) override;

private:
    bool hovered = false;
    bool collapsed = false;
    bool dragged = false;
};

// ---------------------------------------------------------------------------
// HorizontalInsertDivider: 6px global insert-height grip sitting inside the
// bands::insertDividerGap band between insertWellRect and sendsHeaderRect.
// ---------------------------------------------------------------------------
class HorizontalInsertDivider final : public juce::Component, public juce::SettableTooltipClient
{
public:
    HorizontalInsertDivider();

    std::function<void()> onDragStart;
    std::function<void(int)> onDragDelta;
    std::function<void(int)> onStep;
    std::function<void()> onReset;

    void mouseEnter(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void paint(juce::Graphics& g) override;

private:
    bool hovered = false;
};

// ---------------------------------------------------------------------------
// View: pinned input bay + resizer + scrollable peer bay + divider + pinned
// right bus bay, with a 32px Live Smooth / Undo / insert-height toolbar.
// ---------------------------------------------------------------------------
class View final : public juce::Component, public juce::DragAndDropContainer, private juce::MultiTimer
{
public:
    static constexpr int toolbarHeight = 32;
    static constexpr int defaultInputBayWidth = 116;
    enum class MixerModule { metronome, backing, sharedReverb, aux2 };
    static constexpr int kNumMixerModules = 4;
    static constexpr int embeddedMinWidth =
        LocalInputsStrip::collapsedWidth + 6 + (12 + MasterStrip::width) + 4 + 5 +
        SelfStreamStrip::width + 5;
    int getBusBayWidth() const noexcept;
    bool isModuleVisible(MixerModule module) const noexcept;
    void setModuleVisible(MixerModule module, bool visible);
    bool isModuleActive(MixerModule module) const;
    int getVisibleModuleCount() const noexcept;
    static constexpr int kMeterTimerId = 1;
    static constexpr int kControlTimerId = 2;
    static constexpr int kMeterTimerHz = 60;
    static constexpr int kControlTimerHz = 10;

    struct PollingStats {
        uint64_t meterTicks = 0;
        uint64_t controlTicks = 0;
        uint64_t selfStripRefreshes = 0;
        uint64_t metStripRefreshes = 0;
        uint64_t reverbStripRefreshes = 0;
        uint64_t masterStripRefreshes = 0;
        uint64_t inputsStripRefreshes = 0;
        uint64_t peakMeterTicks = 0;
    };

    explicit View(SonobusAudioProcessor& p, std::function<void()> openSharedReverbFn = {},
                  std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {},
                  std::function<juce::StringArray()> getInputChannelNamesFnIn = {});

    ~View() override;

    // Re-applies every localizable static string after a language change.
    void refreshLocalizedText();

    std::function<void(const juce::String&)> onRecordingMessage;

    bool keyPressed(const juce::KeyPress& key) override;

    void paint(juce::Graphics& g) override;

    void resized() override;

    void visibilityChanged() override;

    void parentHierarchyChanged() override;

    PollingStats getPollingStats() const noexcept { return pollingStats; }
    void resetPollingStats() noexcept { pollingStats = {}; }
    bool isPollingActive() const noexcept { return pollingActive; }
    bool isMeterTimerRunning() const noexcept { return isTimerRunning(kMeterTimerId); }
    bool isControlTimerRunning() const noexcept { return isTimerRunning(kControlTimerId); }
    uint64_t getMasterStripRefreshCount() const noexcept { return masterStrip ? masterStrip->getRefreshCount() : 0; }
    uint64_t getTotalPeakMeterTickCount() const noexcept;

private:
    struct AncestorVisibilityListener final : public juce::ComponentListener {
        explicit AncestorVisibilityListener(View& ownerIn) : owner(ownerIn) {}
        void componentVisibilityChanged(juce::Component&) override { owner.updatePollingState(); }
        void componentParentHierarchyChanged(juce::Component&) override
        {
            owner.rebuildAncestorListeners();
            owner.updatePollingState();
        }
        void componentBroughtToFront(juce::Component&) override { owner.updatePollingState(); }
        void componentMovedOrResized(juce::Component&, bool, bool) override { owner.updatePollingState(); }
        void componentBeingDeleted(juce::Component& c) override { owner.onObservedAncestorDeleted(c); }
        View& owner;
    };

    int maxInputBayWidth() const;

    bool isAnyGhostGliding() const;

    void timerCallback(int timerID) override;

    void detachAncestorListeners();

    void rebuildAncestorListeners();

    void onObservedAncestorDeleted(juce::Component& component);

    void updatePollingState();

    void stopPollingTimers();

    void rebuildPeerStripLookup();

    void tickMeters();

    void tickControls();

    void syncAllStrips();

    void refresh();

    void layoutToolbar(juce::Rectangle<int> toolbarArea);

    void applyLiveSmoothSettings();

    void syncToolbarFromProcessor();

    void openRecordingSettingsPanel();

    void handleRecordButtonClick();

    void handleRecordFolderClick();

    int currentInsertWellHeight() const;

    void setInsertWellHeight(int h);

    void applyInsertWellHeight(int h);

    void layoutInsertDivider();

    void cancelAllGhostGlides();

    // Exact shared geometry for peer strips and bus strips: same top Y and
    // same height on both sides of the divider, so every horizontal band
    // (inserts/sends headers, colour bar, pan, buttons, fader, footer) aligns
    // to the exact pixel across the entire console. The horizontal scrollbar
    // inset is applied identically on both bays.
    int stripHeightForWidth(int deskContentWidth) const;

    void layoutDesk();

    void layoutBusBay();

    bool applyModuleVisibility(bool force = false, bool triggerLayout = true);

    roomstyle::RoomLookAndFeel lookAndFeel;
    SonobusAudioProcessor& processor;
    juce::Component desk, busBay;
    juce::Viewport viewport;
    juce::Label empty;
    std::unique_ptr<SelfStreamStrip> selfStrip;
    std::unique_ptr<LocalInputsStrip> inputsStrip;
    std::unique_ptr<MetronomeStrip> metStrip;
    std::unique_ptr<BackingTrackStrip> backingTrackStrip;
    std::unique_ptr<SharedReverbStrip> reverbStrip;
    std::unique_ptr<SharedAux2Strip> aux2Strip;
    std::unique_ptr<MasterStrip> masterStrip;
    InputBayResizer inputBayResizer;
    HorizontalInsertDivider insertDivider;
    StudioButton liveSmoothButton { "Live Smooth", console::ghostAccent };
    juce::ComboBox smoothDurationBox;
    ToolbarIconButton undoButton { ToolbarIconButton::Icon::undo };
    ToolbarIconButton redoButton { ToolbarIconButton::Icon::redo };
    ToolbarIconButton insertHeightDown { ToolbarIconButton::Icon::minus };
    ToolbarIconButton insertHeightUp { ToolbarIconButton::Icon::plus };
    StudioButton vcaToggleButton{"VCA", juce::Colour(0xffe87d43)};
    StudioButton snapshotsButton{"Snaps", console::blue};
    bool snapshotIncludeSelfAndBuses = true;
    RecordToolbarButton recButton;
    ToolbarIconButton recFolderButton{ToolbarIconButton::Icon::folder};
    ToolbarIconButton recSettingsButton{ToolbarIconButton::Icon::gear};
    juce::Component vcaBay;
    bool vcaBayVisible = false;
    bool lastModuleVisible[kNumMixerModules] = {false, false, false, false};
    struct VcaStripUi {
        int groupIndex = 0;
        juce::Label title;
        StudioButton mute{"M", console::redMute};
        StudioFader fader;
        ValuePlate dbPlate;
    };
    std::array<VcaStripUi, roomvca::kNumGroups> vcaStrips;
    void layoutVcaBay();
    void syncVcaFromProcessor();
    void showMixSnapshotsMenu();
    void promptSaveMixSnapshot();
    void applyMixSnapshotWithUndo(const juce::String& name);
    std::vector<std::unique_ptr<PeerStrip>> strips;
    std::vector<std::unique_ptr<PeerStrip>> orderedStripsScratch;
    std::unordered_map<const roompeerreceive::Insert*, PeerStrip*> peerStripLookup;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::function<juce::StringArray()> getInputChannelNamesFn;
    int dividerX = 0;
    int lastInputCount = -1;
    bool hasActiveInputs = false;
    int inputResizeStartWidth = defaultInputBayWidth;
    bool inputResizeStartCollapsed = false;
    int dividerDragStartHeight = bands::insertWell;
    bool pollingActive = false;
    AncestorVisibilityListener ancestorListener{*this};
    std::vector<juce::Component::SafePointer<juce::Component>> observedAncestors;
    PollingStats pollingStats;
};
} // namespace roommixer
