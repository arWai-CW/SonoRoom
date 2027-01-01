#pragma once

// Shared strip chrome and insert rack components for RoomMixerView.

#include "RoomFxChainPreset.h"
#include "RoomMixerControls.h"

namespace roommixer
{

// ---------------------------------------------------------------------------
// InsertDragPayload: drag-and-drop payload carrying plugin description, full
// state snapshot, and source metadata for cross-strip copy and same-strip
// reorder / Alt-duplicate.
// ---------------------------------------------------------------------------
struct InsertDragPayload final : public juce::ReferenceCountedObject {
    using Ptr = juce::ReferenceCountedObjectPtr<InsertDragPayload>;

    juce::String sourceKey;
    int sourceSlot = -1;
    std::weak_ptr<roompeerreceive::Insert> sourceInsert;
    roomeffectpresets::SlotSnapshot snapshot;
    bool duplicate = false;
};

// ---------------------------------------------------------------------------
// StripBase: the shared vertical chrome. Owns the band layout so every strip
// in the console lines up: inserts rack, sends rack, colour accent bar,
// routing/pan section, control buttons, fader lane, footer.
// ---------------------------------------------------------------------------
class StripBase : public juce::Component
{
public:
    StripBase(juce::Colour accentIn, int widthIn);

    void openDbEditor();

    void closeDbEditor();

    void commitDbEditor();

    // Hook for subclasses: applies a typed dB value to the strip. The default
    // converts to gain, clamps to the fader range and drives the fader (which
    // updates the processor through its attachment / onValueChange handler).
    virtual void applyDbValue(float db);

    int getStripWidth() const;

    void setCustomInsertWellHeight(int h);

    int getInsertWellHeight() const;
    int getInsertDividerY() const;

    void setChannelMode(int numChannels);

    juce::Rectangle<int> insertHeaderRect, insertWellRect;
    juce::Rectangle<int> sendsHeaderRect, sendsWellRect;
    juce::Rectangle<int> colorBarRect, panRect, buttonsRect, faderRect, footerRect;

    void paint(juce::Graphics& g) override;

    void resized() override;

    void layoutPanHeader();

    virtual void layoutContent();

    // Re-applies every localizable static string after a language change.
    virtual void refreshLocalizedText();

    juce::Rectangle<int> rowOf(juce::Rectangle<int> area, int index, int rowHeight, int gap = 0);

    juce::Colour accent;
    int stripWidth;
    int customInsertWellHeight = bands::insertWell;
    int currentInsertWellHeight = bands::insertWell;
    int channelMode = 0;
    juce::String footerTag, footerName;
    PanBar panBar;
    StudioFader fader;
    PeakMeter meter;
    LufsReadoutPlate lufsPlate;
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

    InsertSlotRow();

    std::function<void(int, bool)> onToggleBypass;
    std::function<void(int)> onOpenEditor;
    std::function<void(int, juce::Component&)> onAdd;
    std::function<void(int)> onRemove;
    std::function<void(int from, int to)> onReorder;
    std::function<void(int, juce::Point<int>)> onContextMenu;
    std::function<void(juce::Point<int>, juce::Component&)> onEmptyContextMenu;
    std::function<juce::var(int slot, bool altHeld)> onCreateDragDescription;

    int slot = -1;
    bool occupied = false;
    bool bypassed = false;
    bool editorOpen = false;
    bool dragEnabled = true;
    bool isNextEmptySlot = false;
    int latencySamples = 0;
    double sampleRate = 48000.0;
    juce::String pluginName;
    juce::String emptyHint;
    juce::String dragSourceKey;

    void updateTooltip();

    juce::String buildAccessibilityTitle() const;

    void triggerDefaultAction();

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    void paint(juce::Graphics& g) override;

    bool keyPressed(const juce::KeyPress& key) override;

    void mouseEnter(const juce::MouseEvent& e) override;

    void mouseMove(const juce::MouseEvent& e) override;

    void mouseExit(const juce::MouseEvent&) override;

    void mouseDown(const juce::MouseEvent& e) override;

    void mouseDrag(const juce::MouseEvent& e) override;

    void mouseUp(const juce::MouseEvent& e) override;

private:
    HoverZone hitZone(int x) const;

    void setHoverZone(HoverZone z);

    HoverZone hoverZone = HoverZone::none;
    bool dragStarted = false;
    bool handledOnDown = false;
};

class InsertSlotRowAccessibilityHandler final : public juce::AccessibilityHandler
{
public:
    explicit InsertSlotRowAccessibilityHandler(InsertSlotRow& rowIn);

    juce::String getTitle() const override;
    juce::String getDescription() const override;
    juce::AccessibleState getCurrentState() const override;

private:
    InsertSlotRow& row;
};

// ---------------------------------------------------------------------------
// InsertRack: 8-slot channel insert rack with fixed 24px rows inside a
// scrollable Viewport, inline plugin picker, shared EditorManager, bypass
// toggle, context menu, channel preset menu, and drag-to-reorder.
// ---------------------------------------------------------------------------
class InsertRack final : public juce::Component
{
public:
    static constexpr int capacity = roompeerreceive::Insert::capacity;
    static constexpr int rowHeight = 24;

    std::function<void(int occupiedCount, bool anyActive)> onStateChanged;
    std::function<void()> onOpenPanel;
    std::function<void(const juce::String& name,
                       std::vector<roomeffectpresets::SlotSnapshot> before,
                       std::vector<roomeffectpresets::SlotSnapshot> after)> onUndoableChainChange;

    InsertRack(std::weak_ptr<roompeerreceive::Insert> targetIn, juce::String channelNameIn);

    void setChannelName(const juce::String& name);

    void setUndoManager(juce::UndoManager* um);
    juce::UndoManager* getUndoManager() const;

    void setRestoreChainCallback(std::function<void(const std::vector<roomeffectpresets::SlotSnapshot>&)> fn);

    int getTotalActiveLatencySamples() const;

    int getMaxActiveLatencySamples() const;

    double getLastSampleRate() const;

    void openAddPicker(juce::Component& anchor);

    void refresh();

    void refresh(double sr);

    void refreshLocalizedText();

    // P4-1: Insert A/B Compare (message-thread state snapshot swap)
    void toggleAB();
    bool isSlotBActive() const noexcept { return abIsB; }
    bool hasAnyInsertOrAB() const noexcept { return lastOccupied > 0 || abHasA || abHasB; }
    void copyAToB();
    void copyBToA();
    std::function<void()> onABStateChanged;
    std::function<void()> onPluginEditorClosed;

    // P4-1: FX Chain Presets (FxChainPresets/ XML files)
    void promptSaveFxChainPreset();
    void populateFxChainPresetMenu(juce::PopupMenu& menu);

    void resized() override;

private:
    std::vector<roomeffectpresets::SlotSnapshot> captureChainSnapshot() const;

    static bool snapshotsEqual(const std::vector<roomeffectpresets::SlotSnapshot>& a,
                               const std::vector<roomeffectpresets::SlotSnapshot>& b);

    void recordChainChange(const juce::String& name, std::vector<roomeffectpresets::SlotSnapshot> before,
                           std::vector<roomeffectpresets::SlotSnapshot> after);

    std::function<void()> makeChainChangeCallback(const juce::String& name,
                                                  std::vector<roomeffectpresets::SlotSnapshot> before);

    class SlotList final : public juce::Component, public juce::DragAndDropTarget
    {
    public:
        explicit SlotList(InsertRack& ownerIn);

        InsertSlotRow rows[capacity];
        int dragFromSlot = -1;
        int dropInsertBefore = -1;
        bool dropIsCopy = false;

        void mouseDown(const juce::MouseEvent& e) override;

        void mouseUp(const juce::MouseEvent& e) override;

        void paintOverChildren(juce::Graphics& g) override;

        // -- juce::DragAndDropTarget -------------------------------------
        bool isInterestedInDragSource(const SourceDetails& details) override;

        void itemDragEnter(const SourceDetails& details) override;

        void itemDragMove(const SourceDetails& details) override;

        void itemDragExit(const SourceDetails&) override;

        void itemDropped(const SourceDetails& details) override;

    private:
        int computeInsertBefore(int localY, int occupied) const;

        void updateDropTarget(const SourceDetails& details);

        InsertRack& owner;
        bool handledPopupOnDown = false;
    };

    void updateSlotListLayout();

    int parseDragSlot(const juce::DragAndDropTarget::SourceDetails& details) const;
    InsertDragPayload::Ptr parseDragPayload(const juce::DragAndDropTarget::SourceDetails& details) const;
    void applyChainSnapshots(std::vector<roomeffectpresets::SlotSnapshot> slots, const juce::String& undoLabel);

    void openEditor(int slot);

    void openPickerForSlot(juce::Component& anchor, int slotIndex, bool isReplace);

    void showEmptyContextMenu(juce::Point<int> screenPos, juce::Component& anchor);

    void showContextMenu(int slot, juce::Point<int> screenPos);

    std::weak_ptr<roompeerreceive::Insert> target;
    juce::String channelName;
    juce::String dragKey;
    juce::SharedResourcePointer<roomplugins::EditorManager> editorManager;
    SlotList slotList;
    juce::Viewport viewport;
    int lastOccupied = -1;
    bool lastAnyActive = false;
    bool stateInitialized = false;
    double lastSampleRate = 48000.0;
    juce::UndoManager* undoManager = nullptr;
    std::function<void(const std::vector<roomeffectpresets::SlotSnapshot>&)> restoreChainCallback;
    std::vector<roomeffectpresets::SlotSnapshot> abSlotA;
    std::vector<roomeffectpresets::SlotSnapshot> abSlotB;
    bool abHasA = false;
    bool abHasB = false;
    bool abIsB = false;
};

juce::String panText(double pan);

} // namespace roommixer
