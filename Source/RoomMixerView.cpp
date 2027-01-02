#include "RoomMixerView.h"

namespace roommixer
{
namespace detail
{
static void styleVcaBadge(juce::TextButton& badge, int groupIndex)
{
    const bool assigned = roomvca::isValidGroup(groupIndex);
    const auto col = juce::Colour(roomvca::groupColorArgb(groupIndex));
    badge.setButtonText(assigned ? juce::String(roomvca::groupLabel(groupIndex)) : juce::String("-"));
    badge.setColour(juce::TextButton::buttonColourId, assigned ? col.withAlpha(0.28f) : console::well);
    badge.setColour(juce::TextButton::buttonOnColourId, col.withAlpha(0.42f));
    badge.setColour(juce::TextButton::textColourOffId, assigned ? col.brighter(0.35f) : console::textDim);
    badge.setTooltip(assigned ? (TRANS("VCA Group") + " " + juce::String(roomvca::groupLabel(groupIndex)))
                              : TRANS("Assign VCA Group"));
}

static void showVcaMenu(juce::Component& target, int currentGroup, std::function<void(int)> onChoose)
{
    juce::PopupMenu menu;
    menu.addItem(100, TRANS("None"), true, currentGroup == roomvca::kUnassigned);
    menu.addSeparator();
    for (int g = 0; g < roomvca::kNumGroups; ++g)
        menu.addItem(g + 1, roomvca::kGroupMetas[(size_t)g].label, true, currentGroup == g);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
                       [onChoose = std::move(onChoose)](int result) {
                           if (result == 0 || !onChoose)
                               return;
                           onChoose(result == 100 ? roomvca::kUnassigned : (result - 1));
                       });
}

static void syncAbButton(StudioButton& btn, const InsertRack& rack)
{
    const bool show = rack.hasAnyInsertOrAB();
    if (btn.isVisible() != show)
        btn.setVisible(show);
    const bool isB = rack.isSlotBActive();
    btn.setButtonText(isB ? "B" : "A");
    btn.setToggleState(isB, juce::dontSendNotification);
    btn.setTooltip(isB ? TRANS("Insert A/B (B active — click to switch to A)")
                       : TRANS("Insert A/B (A active — click to switch to B)"));
}

template <typename Owner, typename T, typename ApplyProcessorFn, typename ApplyUiFn>
static void performOwnedValueChange(Owner* owner, SonobusAudioProcessor& processor, const juce::String& actionName,
                                    T oldValue, T newValue, ApplyProcessorFn&& applyProcessor, ApplyUiFn&& applyUi)
{
    auto* proc = &processor;
    juce::Component::SafePointer<Owner> safe(owner);
    roomundo::performValueChange(proc->getUndoManager(), actionName, std::move(oldValue), std::move(newValue),
                                 [proc, safe, applyProcessor = std::forward<ApplyProcessorFn>(applyProcessor),
                                  applyUi = std::forward<ApplyUiFn>(applyUi)](const T& v) {
                                     applyProcessor(*proc, v);
                                     if (safe)
                                         applyUi(*safe, v);
                                 });
}

template <typename Owner, typename ButtonT, typename ApplyProcessorFn>
static void bindUndoToggleButton(Owner* owner, SonobusAudioProcessor& processor, ButtonT& button,
                                 const juce::String& actionName, ApplyProcessorFn&& applyProcessor,
                                 bool invertState = false)
{
    button.onClick = [owner, &processor, &button, actionName,
                      applyProcessor = std::forward<ApplyProcessorFn>(applyProcessor), invertState] {
        const bool newState = invertState ? !button.getToggleState() : button.getToggleState();
        performOwnedValueChange(owner, processor, actionName, !newState, newState, applyProcessor,
                                [&button, invertState](Owner&, bool v) {
                                    button.setToggleState(invertState ? !v : v, juce::dontSendNotification);
                                });
    };
}

template <typename ValueT, typename Owner, typename ControlT, typename ApplyProcessorFn, typename ApplyUiFn>
static void bindCommittedUndoControl(Owner* owner, SonobusAudioProcessor& processor, ControlT& control,
                                     const juce::String& actionName, ApplyProcessorFn&& applyProcessor,
                                     ApplyUiFn&& applyUi)
{
    control.onUserChangeCommitted = [owner, &processor, actionName,
                                     applyProcessor = std::forward<ApplyProcessorFn>(applyProcessor),
                                     applyUi = std::forward<ApplyUiFn>(applyUi)](ValueT startValue, ValueT endValue) {
        performOwnedValueChange(owner, processor, actionName, startValue, endValue, applyProcessor, applyUi);
    };
}

template <typename Owner, typename FaderT, typename PlateT, typename ApplyProcessorFn>
static void bindCommittedFaderUndo(Owner* owner, SonobusAudioProcessor& processor, FaderT& fader, PlateT& dbPlate,
                                   const juce::String& actionName, ApplyProcessorFn&& applyProcessor)
{
    bindCommittedUndoControl<double>(
        owner, processor, fader, actionName, std::forward<ApplyProcessorFn>(applyProcessor),
        [&fader, &dbPlate](Owner&, double v) {
            if (!fader.isMouseButtonDown(true))
                fader.setValue(v, juce::dontSendNotification);
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(v), 1));
        });
}

template <typename Owner, typename PanBarT, typename PlateT, typename ApplyProcessorFn>
static void bindCommittedPanUndo(Owner* owner, SonobusAudioProcessor& processor, PanBarT& panBar, PlateT& panPlate,
                                 const juce::String& actionName, ApplyProcessorFn&& applyProcessor)
{
    bindCommittedUndoControl<double>(owner, processor, panBar, actionName,
                                     std::forward<ApplyProcessorFn>(applyProcessor),
                                     [&panBar, &panPlate](Owner&, double v) {
                                         if (!panBar.isMouseButtonDown(true))
                                             panBar.setValue(v, juce::dontSendNotification);
                                         panPlate.setText(panText(v));
                                     });
}

template <typename Owner, typename AuxBarT, typename ApplyProcessorFn>
static void bindCommittedAuxSendUndo(Owner* owner, SonobusAudioProcessor& processor, AuxBarT& auxBar,
                                     const juce::String& actionName, ApplyProcessorFn&& applyProcessor)
{
    bindCommittedUndoControl<float>(owner, processor, auxBar, actionName,
                                    std::forward<ApplyProcessorFn>(applyProcessor), [&auxBar](Owner&, float v) {
                                        if (!auxBar.isMouseButtonDown(true))
                                            auxBar.setValue(v);
                                    });
}

template <typename Owner>
static void configureInsertRackHeader(Owner& owner, SonobusAudioProcessor& processor,
                                      std::weak_ptr<roompeerreceive::Insert> target, const juce::String& channelName,
                                      PowerIcon& bypassAll, PresetIcon& presetButton, AddIcon& addButton,
                                      StudioButton& abButton, InsertRack& insertRack,
                                      std::function<void()> openInsertWindow)
{
    presetButton.setTooltip(TRANS("Channel effect presets..."));
    presetButton.onClick = [&owner, target, &channelName, &presetButton, &insertRack, openInsertWindow] {
        juce::PopupMenu menu;
        juce::Component::SafePointer<Owner> safe(&owner);
        roomplugins::populatePresetMenu(
            menu, target, channelName, &owner,
            [safe, &insertRack] {
                if (safe)
                    insertRack.refresh();
            },
            [safe, openInsertWindow] {
                if (safe && openInsertWindow)
                    openInsertWindow();
            });
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
    };
    owner.addAndMakeVisible(presetButton);
    addButton.setTooltip(TRANS("Add insert plugin"));
    addButton.setTitle(TRANS("Add insert plugin"));
    addButton.onClick = [&insertRack, &addButton] { insertRack.openAddPicker(addButton); };
    owner.addAndMakeVisible(addButton);
    insertRack.onOpenPanel = openInsertWindow;
    insertRack.onStateChanged = [&bypassAll, &addButton, &abButton, &insertRack, &processor](int occupied,
                                                                                             bool anyActive) {
        bypassAll.setEnabled(occupied > 0);
        bypassAll.setToggleState(anyActive, juce::dontSendNotification);
        addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        syncAbButton(abButton, insertRack);
        processor.notifyPluginStateChanged();
    };
    insertRack.onPluginEditorClosed = [&processor] { processor.notifyPluginStateChanged(); };
    insertRack.onABStateChanged = [&abButton, &insertRack] { syncAbButton(abButton, insertRack); };
    abButton.setClickingTogglesState(false);
    abButton.onClick = [&insertRack] { insertRack.toggleAB(); };
    owner.addChildComponent(abButton);
    wireInsertRackUndo(insertRack, processor, target);
    owner.addAndMakeVisible(insertRack);
}

LatencyBadgeInfo latencyBadgeFor(int samples, double sampleRate)
{
    LatencyBadgeInfo info;
    info.samples = juce::jmax(0, samples);
    info.sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    const auto tier = roomundo::classifyLatency(info.samples, info.sampleRate);
    info.warn = tier == roomundo::LatencyTier::Warn;
    info.high = tier == roomundo::LatencyTier::High;
    return info;
}

juce::String fxTooltipWithLatency(const juce::String& base, const LatencyBadgeInfo& info)
{
    if (!info.warn && !info.high)
        return base;
    const double ms = (double)info.samples * 1000.0 / info.sampleRate;
    return base + " (" + TRANS("Latency") + " " + juce::String(ms, 1) + " ms)";
}

void paintLatencyOverlay(juce::Graphics& g, juce::Rectangle<int> bounds, const LatencyBadgeInfo& info)
{
    if ((!info.warn && !info.high) || bounds.isEmpty())
        return;
    const auto colour = info.high ? console::latencyHigh : console::latencyWarn;
    auto r = bounds.toFloat().reduced(0.5f);
    g.setColour(colour.withAlpha(0.24f));
    g.fillRect(r);
    g.setColour(colour);
    g.drawRect(r, 2.0f);
    g.fillRect(r.getRight() - 3.0f, r.getY(), 3.0f, r.getHeight());
}

bool snapshotsEqual(const std::vector<roomeffectpresets::SlotSnapshot>& a,
                    const std::vector<roomeffectpresets::SlotSnapshot>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].bypassed != b[i].bypassed || a[i].state != b[i].state ||
            a[i].description.createIdentifierString() != b[i].description.createIdentifierString())
            return false;
    }
    return true;
}

std::mutex& chainRestoreMutex()
{
    static std::mutex m;
    return m;
}

uint64_t& chainRestoreCounter()
{
    static uint64_t counter = 0;
    return counter;
}

std::unordered_map<const roompeerreceive::Insert*, uint64_t>& chainRestoreGenerations()
{
    static std::unordered_map<const roompeerreceive::Insert*, uint64_t> generations;
    return generations;
}

bool isChainRestoreCurrent(const roompeerreceive::Insert* key, uint64_t generation)
{
    std::lock_guard<std::mutex> lock(chainRestoreMutex());
    auto& generations = chainRestoreGenerations();
    auto it = generations.find(key);
    return it != generations.end() && it->second == generation;
}

void applyInsertChainSnapshots(std::weak_ptr<roompeerreceive::Insert> weakTarget,
                               std::vector<roomeffectpresets::SlotSnapshot> slots, std::function<void()> onChanged)
{
    auto insert = weakTarget.lock();
    if (!insert)
        return;
    const auto playback = insert->getPlayback();
    if (playback.rate <= 0 || playback.blockSize <= 0)
        return;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(chainRestoreMutex());
        generation = ++chainRestoreCounter();
        chainRestoreGenerations()[insert.get()] = generation;
    }
    juce::SharedResourcePointer<roomplugins::EditorManager>()->closeForInsert(weakTarget);
    insert->clear();
    if (onChanged)
        onChanged();
    if (slots.empty())
        return;

    struct RestoreBatch : std::enable_shared_from_this<RestoreBatch> {
        std::weak_ptr<roompeerreceive::Insert> target;
        std::vector<roomeffectpresets::SlotSnapshot> slots;
        std::shared_ptr<juce::AudioPluginFormatManager> formats;
        roompeerreceive::Insert::Playback playback{};
        std::function<void()> onChanged;
        uint64_t generation = 0;
        int outIndex = 0;

        void loadNext(size_t index)
        {
            if (index >= slots.size() || outIndex >= roompeerreceive::Insert::capacity)
                return;
            auto locked = target.lock();
            if (!locked || !isChainRestoreCurrent(locked.get(), generation))
                return;
            const auto snap = slots[index];
            auto self = shared_from_this();
            formats->createPluginInstanceAsync(
                snap.description, playback.rate, playback.blockSize,
                [self, index, snap](std::unique_ptr<juce::AudioPluginInstance> plugin, const juce::String&) {
                    auto lockedTarget = self->target.lock();
                    if (!lockedTarget || !isChainRestoreCurrent(lockedTarget.get(), self->generation))
                        return;
                    if (plugin && self->outIndex < roompeerreceive::Insert::capacity) {
                        if (lockedTarget->install(self->outIndex, std::move(plugin), snap.bypassed, &snap.state)) {
                            ++self->outIndex;
                            if (self->onChanged)
                                self->onChanged();
                        }
                    }
                    self->loadNext(index + 1);
                });
        }
    };

    auto batch = std::make_shared<RestoreBatch>();
    batch->target = weakTarget;
    batch->slots = std::move(slots);
    batch->playback = playback;
    batch->onChanged = std::move(onChanged);
    batch->generation = generation;
    batch->formats = std::make_shared<juce::AudioPluginFormatManager>();
    juce::addDefaultFormatsToManager(*batch->formats);
    batch->loadNext(0);
}

void recordInsertChainUndo(juce::UndoManager& um, const juce::String& name,
                           std::weak_ptr<roompeerreceive::Insert> target,
                           std::vector<roomeffectpresets::SlotSnapshot> before,
                           std::vector<roomeffectpresets::SlotSnapshot> after, std::function<void()> onRestored)
{
    if (snapshotsEqual(before, after))
        return;
    um.beginNewTransaction(name);
    um.perform(new roomundo::InsertChainUndoAction(
        target, std::move(before), std::move(after),
        [target, onRestored](const std::vector<roomeffectpresets::SlotSnapshot>& slots) {
            applyInsertChainSnapshots(target, slots, onRestored);
        },
        true));
}

void wireInsertRackUndo(InsertRack& rack, SonobusAudioProcessor& processor,
                        std::weak_ptr<roompeerreceive::Insert> target, std::function<void()> onRestored)
{
    auto* proc = &processor;
    rack.setUndoManager(&proc->getUndoManager());
    rack.setRestoreChainCallback([proc, target, onRestored](const std::vector<roomeffectpresets::SlotSnapshot>& slots) {
        applyInsertChainSnapshots(target, slots, [proc, onRestored] {
            if (onRestored)
                onRestored();
            proc->notifyPluginStateChanged();
        });
    });
}

std::optional<roomeffectpresets::SlotSnapshot> captureSharedReverbSnapshot(SonobusAudioProcessor& processor)
{
    if (auto* plugin = processor.getSharedReverbPlugin()) {
        roomeffectpresets::SlotSnapshot snap;
        snap.description = plugin->getPluginDescription();
        plugin->getStateInformation(snap.state);
        return snap;
    }
    return std::nullopt;
}
} // namespace detail

// -----------------------------------------------------------------------
// AuxSendBar: compact horizontal send slider for Aux 2
// -----------------------------------------------------------------------
AuxSendBar::AuxSendBar(juce::Colour accentIn) : accent(accentIn)
{
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    setTooltip(TRANS("Drag left/right to adjust Aux 2 send level (double-click resets to OFF)"));
}

void AuxSendBar::setLabel(const juce::String& labelIn)
{
    if (label != labelIn) {
        label = labelIn;
        repaint();
    }
}

void AuxSendBar::setValue(float gainLinear)
{
    const float clamped = roomsharedaux::clampSendGain(gainLinear);
    if (std::abs(value - clamped) > 0.0005f) {
        value = clamped;
        repaint();
    }
}

void AuxSendBar::setFromX(float x)
{
    const float w = juce::jmax(1.0f, static_cast<float>(getWidth()));
    const float norm = juce::jlimit(0.0f, 1.0f, x / w);
    const float next = norm * roomsharedaux::kMaxSendGain;
    if (std::abs(value - next) > 0.0005f) {
        value = next;
        repaint();
        if (onValueChange)
            onValueChange(value);
    }
}

void AuxSendBar::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(juce::Colour(0xff14171c));
    g.fillRoundedRectangle(bounds, 3.0f);

    const float frac = juce::jlimit(0.0f, 1.0f, value / roomsharedaux::kMaxSendGain);
    if (frac > 0.002f) {
        auto fill = bounds.reduced(1.0f);
        fill.setWidth(fill.getWidth() * frac);
        g.setColour(accent.withAlpha(0.55f));
        g.fillRoundedRectangle(fill, 2.0f);
        g.setColour(accent);
        g.fillRect(bounds.getX() + 1.0f, bounds.getY() + 2.0f, 2.0f, bounds.getHeight() - 4.0f);
    }

    g.setColour(frac > 0.002f ? accent.withAlpha(0.65f) : console::border);
    g.drawRoundedRectangle(bounds, 3.0f, 1.0f);

    const auto textBounds = getLocalBounds().reduced(5, 0);
    g.setFont(console::stripFont(8.5f, juce::Font::bold));
    g.setColour(frac > 0.002f ? console::textBright : console::textFaint);
    g.drawText(label, textBounds, juce::Justification::centredLeft, true);

    const juce::String pct =
        (value <= roomsharedaux::kSilenceThreshold)
            ? juce::String("OFF")
            : juce::String(static_cast<int>(std::lround(roomsharedaux::linearToPercent(value)))) + "%";
    g.setFont(console::stripFont(8.5f));
    g.setColour(frac > 0.002f ? console::textBright : console::textDim);
    g.drawText(pct, textBounds, juce::Justification::centredRight, false);
}

void AuxSendBar::mouseDown(const juce::MouseEvent& e)
{
    if (!isEnabled())
        return;
    dragging = true;
    dragStartValue = value;
    setFromX(e.position.x);
}

void AuxSendBar::mouseDrag(const juce::MouseEvent& e)
{
    if (!dragging || !isEnabled())
        return;
    setFromX(e.position.x);
}

void AuxSendBar::mouseUp(const juce::MouseEvent&)
{
    if (!dragging)
        return;
    dragging = false;
    if (std::abs(value - dragStartValue) > 0.0005f && onUserChangeCommitted)
        onUserChangeCommitted(dragStartValue, value);
}

void AuxSendBar::mouseDoubleClick(const juce::MouseEvent&)
{
    if (!isEnabled())
        return;
    const float startVal = value;
    value = 0.0f;
    repaint();
    if (onValueChange)
        onValueChange(0.0f);
    if (std::abs(startVal) > 0.0005f && onUserChangeCommitted)
        onUserChangeCommitted(startVal, 0.0f);
}

void AuxSendBar::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (!isEnabled())
        return;
    const float startVal = value;
    const float next = roomsharedaux::clampSendGain(value + wheel.deltaY * 0.15f);
    if (std::abs(next - startVal) > 0.0005f) {
        value = next;
        repaint();
        if (onValueChange)
            onValueChange(value);
        if (onUserChangeCommitted)
            onUserChangeCommitted(startVal, value);
    }
}

// -----------------------------------------------------------------------
// CueVerticalMeterFader: integrated vertical headphone Cue fader + meter
// -----------------------------------------------------------------------
CueVerticalMeterFader::CueVerticalMeterFader(juce::Colour accentIn) : accent(accentIn)
{
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    setTooltip(TRANS("Headphone Cue Trim (local monitor only, does not affect OBS stream)"));
}

float CueVerticalMeterFader::fractionForDb(float db) noexcept
{
    return juce::jlimit(0.0f, 1.0f, (db - roomvca::kMinDb) / (roomvca::kMaxDb - roomvca::kMinDb));
}

juce::String CueVerticalMeterFader::formatPlateText(float db)
{
    if (db <= roomvca::kMinDb + 0.05f)
        return juce::String::fromUTF8("-\xe2\x88\x9e");
    const juce::String sign = db > 0.05f ? "+" : "";
    return sign + juce::String(db, 1);
}

void CueVerticalMeterFader::setDb(float dbIn)
{
    setDbInternal(dbIn, false);
}

void CueVerticalMeterFader::setDbInternal(float nextDb, bool notify)
{
    const float clamped = juce::jlimit(roomvca::kMinDb, roomvca::kMaxDb, nextDb);
    if (std::abs(dbValue - clamped) > 0.04f) {
        dbValue = clamped;
        repaint();
        if (notify && onDbChange)
            onDbChange(dbValue);
    }
}

juce::Rectangle<float> CueVerticalMeterFader::trackBounds() const noexcept
{
    auto b = getLocalBounds().toFloat().reduced(0.5f);
    const float scaleW = b.getWidth() >= 48.0f ? 20.0f : 0.0f;
    if (scaleW > 0.0f)
        b.removeFromLeft(scaleW);
    return b;
}

void CueVerticalMeterFader::setDbFromY(float y)
{
    const auto well = trackBounds().reduced(1.0f);
    const float capPad = 6.0f;
    const float top = well.getY() + capPad;
    const float bottom = well.getBottom() - capPad;
    const float span = juce::jmax(1.0f, bottom - top);
    const float norm = juce::jlimit(0.0f, 1.0f, (bottom - y) / span);
    const float rawDb = roomvca::kMinDb + norm * (roomvca::kMaxDb - roomvca::kMinDb);
    const float snapped = std::round(rawDb * 2.0f) * 0.5f;
    setDbInternal(snapped, true);
}

void CueVerticalMeterFader::pushStereoLevels(float left, float right, double timestampSec)
{
    const double nowSec = timestampSec >= 0.0 ? timestampSec : (juce::Time::getMillisecondCounterHiRes() * 0.001);
    if (left <= 0.0f && right <= 0.0f && level[0] == 0.0f && level[1] == 0.0f && hold[0] == 0.0f && hold[1] == 0.0f) {
        lastTickSec = nowSec;
        return;
    }
    const double dtSec =
        (lastTickSec >= 0.0 && nowSec > lastTickSec) ? juce::jlimit(0.001, 0.1, nowSec - lastTickSec) : (1.0 / 60.0);
    lastTickSec = nowSec;

    const float frames30 = static_cast<float>(dtSec * 30.0);
    const float levelDecay = std::pow(0.90f, frames30);
    const float levelFloor = 0.003f * frames30;
    const float holdDecay = std::pow(0.985f, frames30);

    const float targets[2] = {juce::jmax(0.0f, left), juce::jmax(0.0f, right)};
    bool changed = false;
    for (int ch = 0; ch < 2; ++ch) {
        const float target = targets[ch];
        float next = target >= level[ch] ? target : juce::jmax(target, level[ch] * levelDecay - levelFloor);
        if (next < 0.0005f)
            next = 0.0f;
        if (std::abs(next - level[ch]) > 0.0004f || (next == 0.0f && level[ch] != 0.0f)) {
            level[ch] = next;
            changed = true;
        }
        float nextHold = target >= hold[ch] ? target : juce::jmax(level[ch], hold[ch] * holdDecay);
        if (nextHold < 0.0005f)
            nextHold = 0.0f;
        if (std::abs(nextHold - hold[ch]) > 0.0004f || (nextHold == 0.0f && hold[ch] != 0.0f)) {
            hold[ch] = nextHold;
            changed = true;
        }
    }
    if (changed)
        repaint();
}

void CueVerticalMeterFader::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
    if (bounds.getWidth() < 8.0f || bounds.getHeight() < 24.0f)
        return;

    const auto wellOuter = trackBounds();
    const float scaleWidth = wellOuter.getX() - bounds.getX();
    const auto well = wellOuter.reduced(1.0f);
    constexpr float capPad = 6.0f;
    const float trackTop = well.getY() + capPad;
    const float trackBottom = well.getBottom() - capPad;
    const float trackHeight = juce::jmax(1.0f, trackBottom - trackTop);

    const auto yForDb = [&](float db) { return trackBottom - fractionForDb(db) * trackHeight; };

    // Dark recessed meter-fader well
    g.setColour(accent.withAlpha(0.55f));
    g.fillRoundedRectangle(wellOuter, 2.5f);
    g.setColour(juce::Colour(0xff101217));
    g.fillRoundedRectangle(well, 1.8f);

    // Scale gutter ticks and labels
    static const float tickDbs[] = {6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -48.0f};
    for (const float db : tickDbs) {
        const float y = yForDb(db);
        const bool isUnity = (db == 0.0f);
        if (scaleWidth > 0.0f) {
            g.setColour(isUnity ? juce::Colour(0xffffffff) : juce::Colour(0xff8a92a0));
            g.fillRect(wellOuter.getX() - 4.0f, y - (isUnity ? 0.75f : 0.5f), isUnity ? 4.0f : 3.0f,
                       isUnity ? 1.5f : 1.0f);
            g.setFont(console::stripFont(7.5f, isUnity ? juce::Font::bold : juce::Font::plain));
            g.setColour(isUnity ? juce::Colour(0xffffffff) : juce::Colour(0xffb8c0ce));
            const juce::String text = db > 0.0f ? "+" + juce::String((int)db) : juce::String((int)db);
            const float labelY =
                juce::jlimit(bounds.getY(), juce::jmax(bounds.getY(), bounds.getBottom() - 10.0f), y - 5.0f);
            g.drawFittedText(text,
                             juce::Rectangle<float>(bounds.getX(), labelY, scaleWidth - 5.0f, 10.0f).toNearestInt(),
                             juce::Justification::centredRight, 1, 0.85f);
        }
    }

    // Stereo live meter lanes (scaled by Cue offset gain)
    auto barArea = well.reduced(2.0f, capPad);
    constexpr float laneGap = 2.0f;
    const float laneW = juce::jmax(1.0f, (barArea.getWidth() - laneGap) * 0.5f);
    const juce::Rectangle<float> lanes[2] = {barArea.withWidth(laneW),
                                             barArea.withLeft(barArea.getX() + laneW + laneGap).withWidth(laneW)};

    for (int ch = 0; ch < 2; ++ch) {
        const auto& lane = lanes[ch];
        const float db = juce::Decibels::gainToDecibels(level[ch], roomvca::kMinDb);
        const float frac = fractionForDb(db);
        if (frac > 0.001f) {
            const float h = lane.getHeight() * frac;
            auto fill = lane.withTop(lane.getBottom() - h);
            juce::ColourGradient grad(juce::Colour(0xffe04a42), lane.getX(), lane.getY(), juce::Colour(0xff3fbf6f),
                                      lane.getX(), lane.getBottom(), false);
            grad.addColour(juce::jlimit(0.0, 1.0, 18.0 / 66.0), juce::Colour(0xffe0a53e));
            g.setGradientFill(grad);
            g.fillRect(fill);
        }
        const float peakDb = juce::Decibels::gainToDecibels(hold[ch], roomvca::kMinDb);
        const float peakFrac = fractionForDb(peakDb);
        if (peakFrac > 0.001f) {
            const float py = lane.getBottom() - lane.getHeight() * peakFrac;
            g.setColour(peakDb >= 0.0f ? juce::Colour(0xffff6a60) : console::textBright.withAlpha(0.85f));
            g.fillRect(lane.getX(), py - 0.5f, lane.getWidth(), 1.5f);
        }
    }

    // Subtle center lane divider
    g.setColour(console::border.withAlpha(0.8f));
    g.fillRect(lanes[0].getRight(), barArea.getY(), laneGap, barArea.getHeight());

    // Reference tick lines inside the meter well
    g.setColour(juce::Colour(0x22ffffff));
    g.fillRect(barArea.getX(), yForDb(-12.0f) - 0.5f, barArea.getWidth(), 1.0f);
    g.fillRect(barArea.getX(), yForDb(-24.0f) - 0.5f, barArea.getWidth(), 1.0f);
    g.setColour(juce::Colour(0x66ffffff));
    g.fillRect(barArea.getX(), yForDb(0.0f) - 0.5f, barArea.getWidth(), 1.0f);

    // Translucent accent fader fill region up to the current Cue offset position
    const float capY = yForDb(dbValue);
    if (capY < trackBottom - 0.5f) {
        g.setColour(accent.withAlpha(0.14f));
        g.fillRect(well.getX() + 1.0f, capY, well.getWidth() - 2.0f, trackBottom - capY);
    }

    // Crisp integrated fader cap / horizontal unity-style indicator across meter lane
    const float capH = 10.0f;
    const auto cap = juce::Rectangle<float>(wellOuter.getX(), capY - capH * 0.5f, wellOuter.getWidth(), capH);
    const bool isUnity = std::abs(dbValue) < 0.05f;
    g.setColour((isUnity ? juce::Colour(0xffffffff) : accent).withAlpha(0.92f));
    g.fillRect(well.getX(), capY - 1.0f, well.getWidth(), 2.0f);

    juce::ColourGradient capGrad(juce::Colour(0xe8eef4fa), cap.getX(), cap.getY(), juce::Colour(0xcc8b94a4), cap.getX(),
                                 cap.getBottom(), false);
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 2.0f);
    g.setColour(isUnity ? accent : console::border);
    g.drawRoundedRectangle(cap, 2.0f, 1.0f);
    // Center notch line matching StudioFader
    g.setColour(juce::Colour(0xff181b22));
    g.fillRect(cap.getX() + 2.0f, capY - 0.75f, cap.getWidth() - 4.0f, 1.5f);

    if (roomstyle::shouldDrawFocusRing(*this)) {
        g.setColour(console::blue);
        g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
    }
}

void CueVerticalMeterFader::mouseDown(const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    if (e.getNumberOfClicks() >= 2)
        return;
    dragging = true;
    setDbFromY(e.position.y);
}

void CueVerticalMeterFader::mouseDrag(const juce::MouseEvent& e)
{
    if (!dragging)
        return;
    setDbFromY(e.position.y);
}

void CueVerticalMeterFader::mouseUp(const juce::MouseEvent&)
{
    dragging = false;
}

void CueVerticalMeterFader::mouseDoubleClick(const juce::MouseEvent&)
{
    dragging = false;
    setDbInternal(0.0f, true);
}

void CueVerticalMeterFader::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    const float step = std::round(wheel.deltaY * 8.0f) * 0.5f;
    if (step != 0.0f)
        setDbInternal(dbValue + step, true);
}

bool CueVerticalMeterFader::keyPressed(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown())
        return false;
    const float step = mods.isShiftDown() ? 0.5f : 1.0f;
    if (key == juce::KeyPress::upKey) {
        setDbInternal(dbValue + step, true);
        return true;
    }
    if (key == juce::KeyPress::downKey) {
        setDbInternal(dbValue - step, true);
        return true;
    }
    if (key == juce::KeyPress::homeKey) {
        setDbInternal(0.0f, true);
        return true;
    }
    return false;
}

PeerStrip::PeerStrip(SonobusAudioProcessor& p, const PeerStrip::Peer& peer,
                     std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn)
    : StripBase(juce::Colour(0xffd8be4e), width), processor(p), target(peer.insert), insertKey(target.lock().get()),
      openInsertsFn(std::move(openInsertsFnIn)), insertRack(peer.insert, peer.name)
{
    insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
    insertHeaderLabel.setVisible(false);
    sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
    bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
    // power glyph is lit while any insert is active; clicking it when lit
    // bypasses everything, clicking it when dark re-engages the chain.
    // State is derived from the chain in InsertRack::refresh().
    bypassAll.setClickingTogglesState(false);
    bypassAll.onClick = [this] {
        const bool makeBypassed = bypassAll.getToggleState(); // lit means active: bypass all
        auto insert = target.lock();
        if (!insert)
            return;
        auto before = roomeffectpresets::captureInsert(*insert, {}).slots;
        for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
            if (insert->getPlugin(i))
                insert->setBypassed(i, makeBypassed);
        insertRack.refresh(processor.getSampleRate());
        auto after = roomeffectpresets::captureInsert(*insert, {}).slots;
        auto safe = juce::Component::SafePointer<PeerStrip>(this);
        detail::recordInsertChainUndo(processor.getUndoManager(), TRANS("Bypass All Inserts"), target,
                                      std::move(before), std::move(after), [safe] {
                                          if (safe)
                                              safe->insertRack.refresh(safe->processor.getSampleRate());
                                      });
    };
    addAndMakeVisible(bypassAll);
    detail::styleVcaBadge(vcaBadge, currentVcaGroup);
    vcaBadge.onClick = [this] {
        juce::Component::SafePointer<PeerStrip> safe(this);
        detail::showVcaMenu(vcaBadge, currentVcaGroup, [safe](int g) {
            if (!safe)
                return;
            safe->currentVcaGroup = g;
            detail::styleVcaBadge(safe->vcaBadge, g);
            safe->change(Control::vcaGroup, (double)g);
        });
    };
    addAndMakeVisible(vcaBadge);
    detail::configureInsertRackHeader(*this, processor, target, footerName, bypassAll, presetButton, addButton,
                                      abButton, insertRack, [this] { openInsertWindow(); });
    // read-only status indicator: lit while shared reverb is active in the
    // room. Per-peer sends into the shared reverb are not a mixer control.
    sendPower.setClickingTogglesState(false);
    sendPower.setInterceptsMouseClicks(false, false);
    sendPower.setTooltip(TRANS("Shared reverb active in the room"));
    addAndMakeVisible(sendPower);
    sendStatus.setFont(console::stripFont(9.0f));
    sendStatus.setColour(juce::Label::textColourId, console::textDim);
    sendStatus.setJustificationType(juce::Justification::centredLeft);
    addChildComponent(sendStatus);
    preFaderButton.setButtonText(TRANS("Pre-Fader"));
    preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
    detail::bindUndoToggleButton(this, processor, preFaderButton, TRANS("Pre-Fader Send"),
                                 [targetKey = target](SonobusAudioProcessor& proc, bool v) {
                                     proc.setMixerPeerControl(targetKey, Control::reverbPreFader, v ? 1.0 : 0.0);
                                 });
    addChildComponent(preFaderButton);

    aux2SendBar.onValueChange = [this](float g) { change(Control::sharedAux2Send, g); };
    detail::bindCommittedAuxSendUndo(this, processor, aux2SendBar, TRANS("Aux 2 Send"),
                                     [targetKey = target](SonobusAudioProcessor& proc, float v) {
                                         proc.setMixerPeerControl(targetKey, Control::sharedAux2Send, v);
                                     });
    addAndMakeVisible(aux2SendBar);

    mute.setButtonText("M");
    mute.setIcon(StudioButton::Icon::mute);
    mute.setTooltip(TRANS("Mute"));
    detail::bindUndoToggleButton(this, processor, mute, TRANS("Mute"),
                                 [targetKey = target](SonobusAudioProcessor& proc, bool v) {
                                     proc.setMixerPeerControl(targetKey, Control::mute, v ? 1.0 : 0.0);
                                 });
    solo.setButtonText("S");
    solo.setTooltip(TRANS("Solo"));
    detail::bindUndoToggleButton(this, processor, solo, TRANS("Solo"),
                                 [targetKey = target](SonobusAudioProcessor& proc, bool v) {
                                     proc.setMixerPeerControl(targetKey, Control::solo, v ? 1.0 : 0.0);
                                 });
    for (auto* b : {&mute, &solo})
        addAndMakeVisible(b);

    fader.setRange(0.0, 2.0);
    fader.setSkewFactor(0.4);
    fader.setDoubleClickReturnValue(true, 1.0);
    fader.setTitle(TRANS("Level"));
    fader.onValueChange = [this] { change(Control::gain, fader.getValue()); };
    detail::bindCommittedFaderUndo(this, processor, fader, dbPlate, TRANS("Channel Level"),
                                   [targetKey = target](SonobusAudioProcessor& proc, double v) {
                                       proc.setMixerPeerControl(targetKey, Control::gain, v);
                                   });
    panBar.onValueChange = [this] { change(Control::pan, panBar.getValue()); };
    detail::bindCommittedPanUndo(this, processor, panBar, panPlate, TRANS("Channel Pan"),
                                 [targetKey = target](SonobusAudioProcessor& proc, double v) {
                                     proc.setMixerPeerControl(targetKey, Control::pan, v);
                                 });
    meter.setRawPeakMode();
    lufsPlate.onResetLufs = [this] { processor.resetMixerPeerLoudness(target); };
    refresh(peer, 0);
}

PeerStrip::~PeerStrip()
{
    insertWindow.reset();
}

bool PeerStrip::matches(const PeerStrip::Peer& peer) const
{
    return matchesInsert(peer.insert);
}

bool PeerStrip::matchesInsert(const std::weak_ptr<roompeerreceive::Insert>& insert) const
{
    return !target.owner_before(insert) && !insert.owner_before(target);
}

void PeerStrip::pushPeerPeak(float peakL, float peakR, int numChannels)
{
    if (numChannels >= 2) {
        meter.setRawPeakMode(2);
        meter.pushRawPeak(peakL, peakR);
    } else {
        meter.setRawPeakMode(1);
        meter.pushRawPeak(peakL);
    }
}

void PeerStrip::refresh(const PeerStrip::Peer& peer, int index)
{
    footerTag = "CH " + juce::String(index + 1);
    footerName = peer.name;
    panBar.setEnabled(peer.canPan);
    if (!panBar.isMouseButtonDown(true))
        panBar.setValue(peer.pan, juce::dontSendNotification);
    if (!fader.isMouseButtonDown(true) && !fader.isGhostGliding())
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
    lufsPlate.setIntegratedLufs(peer.integratedLufs);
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
    aux2SendBar.setLabel(processor.getSharedAux2Name());
    if (!aux2SendBar.isMouseButtonDown(true))
        aux2SendBar.setValue(peer.sharedAux2SendGain);
    insertRack.setChannelName(peer.name);
    insertRack.refresh(processor.getSampleRate());
    detail::syncAbButton(abButton, insertRack);
    if (currentVcaGroup != peer.vcaGroup) {
        currentVcaGroup = peer.vcaGroup;
        detail::styleVcaBadge(vcaBadge, currentVcaGroup);
    }
    updateFxLatencyBadge();
}

void PeerStrip::layoutContent()
{
    bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
    abButton.setBounds(insertHeaderRect.getRight() - 72, insertHeaderRect.getY() + 4, 19, 18);
    presetButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
    addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);
    insertRack.setBounds(insertWellRect.withTrimmedTop(2));
    // sends header: power icon + label, matching the bus strips
    sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
    sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                               juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
    // sends well content: Aux 1 (REV) top, Aux 2 send bar bottom
    if (sendStatus.isVisible() && preFaderButton.isVisible()) {
        auto topRow = sendsWellRect.reduced(6, 0).withTrimmedTop(4).withHeight(22);
        preFaderButton.setBounds(topRow.removeFromRight(28).reduced(0, 1));
        sendStatus.setBounds(topRow.withTrimmedRight(2));
    } else if (sendStatus.isVisible()) {
        sendStatus.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(4).withHeight(22));
    } else if (preFaderButton.isVisible()) {
        preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(4).withHeight(22));
    }
    aux2SendBar.setBounds(sendsWellRect.reduced(6, 0).withTrimmedTop(30).withHeight(24));
    // buttons: compact M | S | VCA badge row inside 30px band
    auto buttonsArea = buttonsRect.reduced(4, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    const auto vcaArea = row1.removeFromRight(22).reduced(1, 1);
    vcaBadge.setBounds(vcaArea);
    mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
    solo.setBounds(row1.reduced(1, 0));
}

void PeerStrip::paintOverChildren(juce::Graphics& g)
{
    // blue send indicator bar in the sends well when shared reverb is active
    if (sendStatus.isVisible()) {
        auto row = sendStatus.getBounds();
        g.setColour(console::blue);
        g.fillRect(row.getX() - 5, row.getY() + 2, 3, row.getHeight() - 4);
    }
}

void PeerStrip::openInsertWindow()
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

void PeerStrip::change(PeerStrip::Control control, double value)
{
    processor.setMixerPeerControl(target, control, value);
}

void PeerStrip::refreshLocalizedText()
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
    fader.setTitle(TRANS("Level"));
    sendStatus.setText(TRANS("Shared Reverb"), juce::dontSendNotification);
    preFaderButton.setButtonText(TRANS("Pre-Fader"));
    preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
    insertRack.refreshLocalizedText();
    repaint();
}

void PeerStrip::updateFxLatencyBadge() {}

SelfStreamStrip::SelfStreamStrip(
    SonobusAudioProcessor& p,
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn)
    : StripBase(juce::Colour(0xff34d399), width), processor(p), openInsertsFn(std::move(openInsertsFnIn)),
      insertRack(p.getSelfStreamInsert(), TRANS("You (Stream)"))
{
    insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
    insertHeaderLabel.setVisible(false);
    sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
    footerTag = "YOU";
    footerName = TRANS("You (Stream)");

    bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
    bypassAll.setClickingTogglesState(false);
    bypassAll.onClick = [this] {
        const bool makeBypassed = bypassAll.getToggleState();
        auto insert = processor.getSelfStreamInsert().lock();
        if (!insert)
            return;
        auto before = roomeffectpresets::captureInsert(*insert, {}).slots;
        for (int i = 0; i < roompeerreceive::Insert::capacity; ++i)
            if (insert->getPlugin(i))
                insert->setBypassed(i, makeBypassed);
        insertRack.refresh(processor.getSampleRate());
        auto after = roomeffectpresets::captureInsert(*insert, {}).slots;
        auto safe = juce::Component::SafePointer<SelfStreamStrip>(this);
        detail::recordInsertChainUndo(processor.getUndoManager(), TRANS("Bypass All Inserts"),
                                      processor.getSelfStreamInsert(), std::move(before), std::move(after), [safe] {
                                          if (safe)
                                              safe->insertRack.refresh(safe->processor.getSampleRate());
                                      });
    };
    addAndMakeVisible(bypassAll);
    currentVcaGroup = processor.getSelfStreamVcaGroup();
    detail::styleVcaBadge(vcaBadge, currentVcaGroup);
    vcaBadge.onClick = [this] {
        juce::Component::SafePointer<SelfStreamStrip> safe(this);
        detail::showVcaMenu(vcaBadge, currentVcaGroup, [safe](int g) {
            if (!safe)
                return;
            safe->currentVcaGroup = g;
            safe->processor.setSelfStreamVcaGroup(g);
            detail::styleVcaBadge(safe->vcaBadge, g);
        });
    };
    addAndMakeVisible(vcaBadge);
    detail::configureInsertRackHeader(*this, processor, processor.getSelfStreamInsert(), footerName, bypassAll,
                                      presetButton, addButton, abButton, insertRack, [this] { openInsertWindow(); });

    // Clickable Stream Output toggle + power icon synced with selfStreamMuted.
    auto toggleSelfStreamMuted = [this](bool makeMuted, const juce::String& actionName) {
        detail::performOwnedValueChange(
            this, processor, actionName, !makeMuted, makeMuted,
            [](SonobusAudioProcessor& proc, bool v) { proc.setSelfStreamMuted(v); },
            [](SelfStreamStrip& strip, bool v) { strip.syncStreamOutputState(v); });
    };

    streamToggle.setButtonText(TRANS("Stream Output"));
    streamToggle.setTooltip(TRANS("Toggle your voice in stream output"));
    streamToggle.setClickingTogglesState(false);
    streamToggle.onClick = [this, toggleSelfStreamMuted] {
        toggleSelfStreamMuted(!processor.getSelfStreamMuted(), TRANS("Stream Output"));
    };
    addAndMakeVisible(streamToggle);

    aux2SendBar.onValueChange = [this](float g) { processor.setSelfSharedAux2SendGain(g); };
    detail::bindCommittedAuxSendUndo(this, processor, aux2SendBar, TRANS("Aux 2 Send"),
                                     [](SonobusAudioProcessor& proc, float v) { proc.setSelfSharedAux2SendGain(v); });
    addAndMakeVisible(aux2SendBar);

    sendPower.setClickingTogglesState(false);
    sendPower.setToggleState(!processor.getSelfStreamMuted(), juce::dontSendNotification);
    sendPower.setTooltip(TRANS("Toggle your voice in stream output"));
    sendPower.onClick = [this, toggleSelfStreamMuted] {
        toggleSelfStreamMuted(!processor.getSelfStreamMuted(), TRANS("Stream Output"));
    };
    addAndMakeVisible(sendPower);

    mute.setButtonText("M");
    mute.setIcon(StudioButton::Icon::mute);
    mute.setTooltip(TRANS("Mute in stream"));
    mute.onClick = [this, toggleSelfStreamMuted] {
        toggleSelfStreamMuted(mute.getToggleState(), TRANS("Mute in stream"));
    };
    audition.setButtonText("S");
    audition.setTooltip(TRANS("Audition your stream effects locally"));
    detail::bindUndoToggleButton(this, processor, audition, TRANS("Audition your stream effects locally"),
                                 [](SonobusAudioProcessor& proc, bool v) { proc.setSelfStreamAudition(v); });
    for (auto* b : {&mute, &audition})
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
    detail::bindCommittedFaderUndo(this, processor, fader, dbPlate, TRANS("Stream Level"),
                                   [](SonobusAudioProcessor& proc, double v) { proc.setSelfStreamGain((float)v); });
    panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
    panBar.onValueChange = [this] {
        processor.setSelfStreamPan((float)panBar.getValue());
        panPlate.setText(panText(panBar.getValue()));
    };
    detail::bindCommittedPanUndo(this, processor, panBar, panPlate, TRANS("Stream Pan"),
                                 [](SonobusAudioProcessor& proc, double v) { proc.setSelfStreamPan((float)v); });
    meter.setRawPeakMode(2);
    lufsPlate.onResetLufs = [this] { processor.resetSelfStreamLoudness(); };
    setChannelMode(2);
    refresh();
}

SelfStreamStrip::~SelfStreamStrip()
{
    insertWindow.reset();
}

void SelfStreamStrip::layoutContent()
{
    bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
    abButton.setBounds(insertHeaderRect.getRight() - 72, insertHeaderRect.getY() + 4, 19, 18);
    presetButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
    addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);
    insertRack.setBounds(insertWellRect.withTrimmedTop(2));
    sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
    sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                               juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
    streamToggle.setBounds(sendsWellRect.reduced(6, 0).withTrimmedTop(4).withHeight(22));
    aux2SendBar.setBounds(sendsWellRect.reduced(6, 0).withTrimmedTop(30).withHeight(24));
    auto buttonsArea = buttonsRect.reduced(4, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    const auto vcaArea = row1.removeFromRight(22).reduced(1, 1);
    vcaBadge.setBounds(vcaArea);
    mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
    audition.setBounds(row1.reduced(1, 0));
}

void SelfStreamStrip::paintOverChildren(juce::Graphics& g)
{
    juce::ignoreUnused(g);
}

void SelfStreamStrip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
    footerName = TRANS("You (Stream)");
    bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
    presetButton.setTooltip(TRANS("Channel effect presets..."));
    addButton.setTooltip(TRANS("Add insert plugin"));
    streamToggle.setButtonText(TRANS("Stream Output"));
    streamToggle.setTooltip(TRANS("Toggle your voice in stream output"));
    sendPower.setTooltip(TRANS("Toggle your voice in stream output"));
    mute.setTooltip(TRANS("Mute in stream"));
    audition.setTooltip(TRANS("Audition your stream effects locally"));
    fader.setTitle(TRANS("Level"));
    insertRack.setChannelName(TRANS("You (Stream)"));
    insertRack.refreshLocalizedText();
    repaint();
}

void SelfStreamStrip::syncStreamOutputState(bool muted)
{
    const bool active = !muted;
    sendPower.setToggleState(active, juce::dontSendNotification);
    streamToggle.setToggleState(active, juce::dontSendNotification);
    mute.setToggleState(muted, juce::dontSendNotification);
}

void SelfStreamStrip::openInsertWindow()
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

void SelfStreamStrip::pollPeak()
{
    float left = 0.0f, right = 0.0f;
    processor.getSelfStreamPeaks(left, right);
    meter.pushRawPeak(left, right);
}

void SelfStreamStrip::refresh()
{
    lufsPlate.setIntegratedLufs(processor.getSelfStreamIntegratedLufs());
    if (!fader.isMouseButtonDown(true) && !fader.isGhostGliding()) {
        const float gain = processor.getSelfStreamGain();
        if (std::abs((float)fader.getValue() - gain) > 0.001f)
            fader.setValue(gain, juce::dontSendNotification);
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(gain), 1));
    }
    if (!panBar.isMouseButtonDown(true))
        panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
    panPlate.setText(panText(panBar.getValue()));
    syncStreamOutputState(processor.getSelfStreamMuted());
    audition.setToggleState(processor.getSelfStreamAudition(), juce::dontSendNotification);
    aux2SendBar.setLabel(processor.getSharedAux2Name());
    if (!aux2SendBar.isMouseButtonDown(true))
        aux2SendBar.setValue(processor.getSelfSharedAux2SendGain());
    insertRack.refresh(processor.getSampleRate());
    detail::syncAbButton(abButton, insertRack);
    const int vca = processor.getSelfStreamVcaGroup();
    if (currentVcaGroup != vca) {
        currentVcaGroup = vca;
        detail::styleVcaBadge(vcaBadge, currentVcaGroup);
    }
}

MetronomeStrip::MetronomeStrip(SonobusAudioProcessor& p) : StripBase(juce::Colour(0xffe08b3e), width), processor(p)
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

    beatLedRow.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(beatLedRow);

    // Hidden proxy slider: the SliderAttachment needs a real Slider, but
    // the UI shows the prominent direct-numeric BpmEntry instead of a
    // rotary dial. BpmEntry reads/writes through this slider.
    bpm.setSliderStyle(juce::Slider::LinearHorizontal);
    bpm.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    bpm.setTitle(TRANS("Tempo"));
    bpmAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetTempo, bpm);
    addChildComponent(bpm); // never visible
    bpmEntry.onChange = [this](double v) {
        processor.getUndoManager().beginNewTransaction(TRANS("Tempo"));
        bpm.setValue(v, juce::sendNotificationSync);
    };
    bpmEntry.getValue = [this] { return bpm.getValue(); };
    bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
    addAndMakeVisible(bpmEntry);

    tapButton.setClickingTogglesState(false);
    tapButton.setButtonText(TRANS("Tap"));
    tapButton.setTitle(TRANS("Tap Tempo"));
    tapButton.setTooltip(TRANS("Tap Tempo (T)"));
    tapButton.onClick = [this] {
        if (processor.tapMetronomeTempo().has_value())
            bpmEntry.refreshDisplay();
    };
    addAndMakeVisible(tapButton);

    auto styleCombo = [](juce::ComboBox& box) {
        box.setJustificationType(juce::Justification::centred);
        box.setColour(juce::ComboBox::backgroundColourId, console::well.brighter(0.03f));
        box.setColour(juce::ComboBox::outlineColourId, console::border);
        box.setColour(juce::ComboBox::textColourId, console::textBright);
        box.setColour(juce::ComboBox::arrowColourId, console::textDim);
    };

    {
        const auto& presets = SonoAudio::Metronome::getTimeSignaturePresets();
        for (int i = 0; i < (int)presets.size(); ++i)
            timeSigBox.addItem(i == 0 ? TRANS("No Accent") : juce::String(presets[(size_t)i].label), i + 1);
    }
    styleCombo(timeSigBox);
    timeSigBox.setTitle(TRANS("Time Signature"));
    timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
    timeSigAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetTimeSig, timeSigBox);
    addAndMakeVisible(timeSigBox);

    subdivBox.addItem("1x", 1);
    subdivBox.addItem("2x", 2);
    subdivBox.addItem("3x", 3);
    subdivBox.addItem("4x", 4);
    styleCombo(subdivBox);
    subdivBox.setTitle(TRANS("Subdivision"));
    subdivBox.setTooltip(TRANS("Metronome Subdivision"));
    subdivAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetSubdivision, subdivBox);
    addAndMakeVisible(subdivBox);

    soundBox.addItem(TRANS("Classic Click"), 1);
    soundBox.addItem(TRANS("Woodblock"), 2);
    soundBox.addItem(TRANS("Rimshot"), 3);
    soundBox.addItem(TRANS("Digital Beep"), 4);
    styleCombo(soundBox);
    soundBox.setTitle(TRANS("Sound"));
    soundBox.setTooltip(TRANS("Metronome Sound"));
    soundAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetSound, soundBox);
    addAndMakeVisible(soundBox);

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
    muteButton.setIcon(StudioButton::Icon::mute);
    muteButton.setTooltip(TRANS("Mute Metronome"));
    muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetMuted, muteButton);
    streamButton.setButtonText("STR");
    streamButton.setTooltip(TRANS("Send Metronome to Stream"));
    streamBtnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMetSendToStream, streamButton);
    for (auto* b : {&muteButton, &streamButton})
        addAndMakeVisible(b);

    // Every attachment writes through the processor UndoManager; a fresh
    // transaction per gesture keeps unrelated control changes separate.
    auto beginTx = [proc = &processor](const juce::String& name) { proc->getUndoManager().beginNewTransaction(name); };
    power.onClick = [beginTx] { beginTx(TRANS("Metronome Enabled")); };
    syncHost.onClick = [beginTx] { beginTx(TRANS("Sync Host")); };
    record.onClick = [beginTx] { beginTx(TRANS("Record Metronome to File")); };
    sendsPower.onClick = [beginTx] { beginTx(TRANS("Send Metronome Audio")); };
    sendRow.onClick = [beginTx] { beginTx(TRANS("Send Metronome Audio")); };
    streamRow.onClick = [beginTx] { beginTx(TRANS("Send Metronome to Stream")); };
    muteButton.onClick = [beginTx] { beginTx(TRANS("Mute Metronome")); };
    streamButton.onClick = [beginTx] { beginTx(TRANS("Send Metronome to Stream")); };
    bpm.onDragStart = [beginTx] { beginTx(TRANS("Tempo")); };
    fader.onDragStart = [beginTx] { beginTx(TRANS("Metronome Gain")); };
    timeSigBox.onChange = [beginTx] { beginTx(TRANS("Time Signature")); };
    subdivBox.onChange = [beginTx] { beginTx(TRANS("Metronome Subdivision")); };
    soundBox.onChange = [beginTx] { beginTx(TRANS("Metronome Sound")); };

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
    detail::bindCommittedPanUndo(this, processor, panBar, panPlate, TRANS("Metronome Pan"),
                                 [](SonobusAudioProcessor& proc, double v) { proc.setMetronomePan((float)v); });
    meter.setMeterSource(&processor.getMetronomeMeterSource(), 1);
    lufsPlate.onResetLufs = [this] { processor.resetMetronomeLoudness(); };
    setChannelMode(1);
    refresh();
}

void MetronomeStrip::layoutContent()
{
    power.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
    insertHeaderLabel.setBounds(insertHeaderRect.getX() + 29, insertHeaderRect.getY(),
                                juce::jmax(0, insertHeaderRect.getWidth() - 32), bands::insertHeader);
    auto well = insertWellRect.reduced(6, 4);
    bpm.setBounds(0, 0, 0, 0);

    const int ledH = beatLedRow.preferredHeight();
    if (well.getHeight() >= ledH + 34) {
        beatLedRow.setBounds(well.removeFromTop(ledH));
        well.removeFromTop(3);
    } else {
        beatLedRow.setBounds(0, 0, 0, 0);
    }

    const int bpmH = juce::jlimit(32, 38, well.getHeight() - 78);
    bpmEntry.setBounds(well.removeFromTop(juce::jmin(bpmH, well.getHeight())));
    well.removeFromTop(3);

    if (well.getHeight() >= 20) {
        tapButton.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())));
        well.removeFromTop(3);
    } else {
        tapButton.setBounds(0, 0, 0, 0);
    }

    if (well.getHeight() >= 20) {
        auto sigRow = well.removeFromTop(juce::jmin(21, well.getHeight()));
        const int subdivW = 36;
        subdivBox.setBounds(sigRow.removeFromRight(subdivW));
        sigRow.removeFromRight(3);
        timeSigBox.setBounds(sigRow);
        well.removeFromTop(3);
    } else {
        timeSigBox.setBounds(0, 0, 0, 0);
        subdivBox.setBounds(0, 0, 0, 0);
    }

    if (well.getHeight() >= 20) {
        soundBox.setBounds(well.removeFromTop(juce::jmin(21, well.getHeight())));
        well.removeFromTop(3);
    } else {
        soundBox.setBounds(0, 0, 0, 0);
    }

    if (syncHost.isVisible() && well.getHeight() >= 22) {
        syncHost.setBounds(well.removeFromTop(20).reduced(0, 1));
        well.removeFromTop(2);
    } else {
        syncHost.setBounds(0, 0, 0, 0);
    }

    if (well.getHeight() >= 18) {
        record.setBounds(well.removeFromTop(juce::jmin(20, well.getHeight())).reduced(0, 1));
    } else {
        record.setBounds(0, 0, 0, 0);
    }

    sendsPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
    sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                               juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
    auto sendsWell = sendsWellRect.reduced(8, 0).withTrimmedTop(4);
    sendRow.setBounds(sendsWell.removeFromTop(24));
    sendsWell.removeFromTop(4);
    streamRow.setBounds(sendsWell.removeFromTop(juce::jmin(24, sendsWell.getHeight())));
    auto buttonsArea = buttonsRect.reduced(6, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    muteButton.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
    streamButton.setBounds(row1.reduced(1, 0));
}

void MetronomeStrip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Metronome"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Sends"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Click"), juce::dontSendNotification);
    footerName = TRANS("Metronome");
    power.setTooltip(TRANS("Metronome Enabled"));
    bpm.setTitle(TRANS("Tempo"));
    bpmEntry.setTooltip(TRANS("Tempo in BPM (click to type, +/- to nudge)"));
    tapButton.setButtonText(TRANS("Tap"));
    tapButton.setTitle(TRANS("Tap Tempo"));
    tapButton.setTooltip(TRANS("Tap Tempo (T)"));
    timeSigBox.changeItemText(1, TRANS("No Accent"));
    timeSigBox.setTitle(TRANS("Time Signature"));
    timeSigBox.setTooltip(TRANS("Metronome Time Signature"));
    subdivBox.setTitle(TRANS("Subdivision"));
    subdivBox.setTooltip(TRANS("Metronome Subdivision"));
    soundBox.changeItemText(1, TRANS("Classic Click"));
    soundBox.changeItemText(2, TRANS("Woodblock"));
    soundBox.changeItemText(3, TRANS("Rimshot"));
    soundBox.changeItemText(4, TRANS("Digital Beep"));
    soundBox.setTitle(TRANS("Sound"));
    soundBox.setTooltip(TRANS("Metronome Sound"));
    syncHost.setButtonText(TRANS("Sync Host"));
    record.setButtonText(TRANS("Record"));
    record.setTooltip(TRANS("Record Metronome to File"));
    sendRow.setButtonText(TRANS("Send to All"));
    sendRow.setTooltip(TRANS("Send Metronome Audio"));
    streamRow.setButtonText(TRANS("Stream Output"));
    streamRow.setTooltip(TRANS("Send Metronome to Stream"));
    muteButton.setTooltip(TRANS("Mute Metronome"));
    streamButton.setTooltip(TRANS("Send Metronome to Stream"));
    fader.setTitle(TRANS("Metronome Gain"));
    repaint();
}

void MetronomeStrip::tickBeatIndicator()
{
    const auto beatState = processor.getMetronomeBeatVisualState();
    const bool needsRelayout = (beatState.beatsPerBar > 6) != (lastLedBeatsPerBar > 6) && lastLedBeatsPerBar > 0;
    lastLedBeatsPerBar = beatState.beatsPerBar;
    beatLedRow.updateState(beatState);
    if (needsRelayout)
        layoutContent();
}

void MetronomeStrip::refresh()
{
    if (!panBar.isMouseButtonDown(true))
        panBar.setValue(processor.getMetronomePan(), juce::dontSendNotification);
    panPlate.setText(panText(panBar.getValue()));
    dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
    bpmEntry.refreshDisplay();
    tickBeatIndicator();
    lufsPlate.setIntegratedLufs(processor.getMetronomeIntegratedLufs());
}

// ===========================================================================
// BackingTrackStrip
// ===========================================================================
BackingTrackStrip::BackingTrackStrip(SonobusAudioProcessor& p)
    : StripBase(juce::Colour(0xff34b3c8), width), processor(p)
{
    insertHeaderLabel.setText(TRANS("Backing"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Broadcast"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Track"), juce::dontSendNotification);
    footerTag = "TRK";
    footerName = TRANS("Backing");

    loadIcon.setTooltip(TRANS("Load Backing Track"));
    loadIcon.onClick = [this] { openFileChooser(); };
    addAndMakeVisible(loadIcon);

    loadButton.setClickingTogglesState(false);
    loadButton.setButtonText(TRANS("Load Track"));
    loadButton.setTooltip(TRANS("Load audio file (WAV, FLAC, OGG, AIFF, MP3, M4A) or drop here"));
    loadButton.onClick = [this] { openFileChooser(); };
    addAndMakeVisible(loadButton);

    trackNameLabel.setJustificationType(juce::Justification::centredLeft);
    trackNameLabel.setFont(console::stripFont(10.5f));
    trackNameLabel.setColour(juce::Label::textColourId, console::textDim);
    trackNameLabel.setColour(juce::Label::backgroundColourId, console::well.brighter(0.03f));
    trackNameLabel.setColour(juce::Label::outlineColourId, console::border);
    trackNameLabel.setMinimumHorizontalScale(0.75f);
    trackNameLabel.setText(TRANS("No Track"), juce::dontSendNotification);
    addAndMakeVisible(trackNameLabel);

    playPauseButton.setClickingTogglesState(false);
    playPauseButton.setButtonText(juce::String::fromUTF8("\xe2\x96\xb6"));
    playPauseButton.setTooltip(TRANS("Play / Pause Backing Track"));
    playPauseButton.onClick = [this] {
        processor.toggleBackingTrackPlayPause();
        refresh();
    };
    addAndMakeVisible(playPauseButton);

    stopButton.setClickingTogglesState(false);
    stopButton.setButtonText(juce::String::fromUTF8("\xe2\x96\xa0"));
    stopButton.setTooltip(TRANS("Stop Backing Track"));
    stopButton.onClick = [this] {
        processor.stopBackingTrack();
        refresh();
    };
    addAndMakeVisible(stopButton);

    loopButton.setClickingTogglesState(true);
    loopButton.setButtonText(juce::String::fromUTF8("\xe2\x86\xbb"));
    loopButton.setTooltip(TRANS("Loop Backing Track"));
    loopButton.onClick = [this] {
        processor.setBackingTrackLooping(loopButton.getToggleState());
        refresh();
    };
    addAndMakeVisible(loopButton);

    seekSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    seekSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    seekSlider.setRange(0.0, 1.0, 0.0005);
    seekSlider.setColour(juce::Slider::trackColourId, juce::Colour(0xff34b3c8));
    seekSlider.setColour(juce::Slider::backgroundColourId, console::well.brighter(0.06f));
    seekSlider.setColour(juce::Slider::thumbColourId, console::textBright);
    seekSlider.setTooltip(TRANS("Seek Backing Track Position"));
    seekSlider.onDragStart = [this] { userSeeking = true; };
    seekSlider.onDragEnd = [this] {
        userSeeking = false;
        processor.seekBackingTrackNormalized(seekSlider.getValue());
        refresh();
    };
    seekSlider.onValueChange = [this] {
        if (userSeeking) {
            const double dur = processor.getBackingTrackDurationSeconds();
            timeLabel.setText(formatTime(seekSlider.getValue() * dur) + " / " + formatTime(dur),
                              juce::dontSendNotification);
        }
    };
    addAndMakeVisible(seekSlider);

    timeLabel.setJustificationType(juce::Justification::centred);
    timeLabel.setFont(console::stripFont(9.5f));
    timeLabel.setColour(juce::Label::textColourId, console::textDim);
    timeLabel.setText("00:00 / 00:00", juce::dontSendNotification);
    addAndMakeVisible(timeLabel);

    sendsPower.setTooltip(TRANS("Send Backing Track to Room"));
    sendsPowerAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackSendToRoom, sendsPower);
    addAndMakeVisible(sendsPower);

    sendRoomRow.setButtonText(TRANS("Send to Room"));
    sendRoomRow.setTooltip(TRANS("Broadcast backing track to all room members"));
    sendRoomAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackSendToRoom, sendRoomRow);
    addAndMakeVisible(sendRoomRow);

    sendGainSlider.setSliderStyle(juce::Slider::LinearBar);
    sendGainSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    sendGainSlider.setRange(0.0, 1.0, 0.001);
    sendGainSlider.setSkewFactor(0.5);
    sendGainSlider.setDoubleClickReturnValue(true, 0.8);
    sendGainSlider.setColour(juce::Slider::trackColourId, juce::Colour(0xff34b3c8).withAlpha(0.75f));
    sendGainSlider.setColour(juce::Slider::backgroundColourId, juce::Colour(0xff14171c));
    sendGainSlider.setColour(juce::Slider::textBoxOutlineColourId, console::border);
    sendGainSlider.setTooltip(TRANS("Backing Track Room Send Gain"));
    sendGainAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackSendGain, sendGainSlider);
    addAndMakeVisible(sendGainSlider);

    muteButton.setButtonText("M");
    muteButton.setIcon(StudioButton::Icon::mute);
    muteButton.setTooltip(TRANS("Mute Backing Track"));
    muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackMuted, muteButton);
    streamButton.setButtonText("STR");
    streamButton.setTooltip(TRANS("Send Backing Track to Stream"));
    streamBtnAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackSendToStream, streamButton);
    for (auto* b : {&muteButton, &streamButton})
        addAndMakeVisible(b);

    auto beginTx = [proc = &processor](const juce::String& name) { proc->getUndoManager().beginNewTransaction(name); };
    sendsPower.onClick = [beginTx] { beginTx(TRANS("Send Backing Track to Room")); };
    sendRoomRow.onClick = [beginTx] { beginTx(TRANS("Send Backing Track to Room")); };
    sendGainSlider.onDragStart = [beginTx] { beginTx(TRANS("Backing Track Send Gain")); };
    muteButton.onClick = [beginTx] { beginTx(TRANS("Mute Backing Track")); };
    streamButton.onClick = [beginTx] { beginTx(TRANS("Send Backing Track to Stream")); };
    fader.onDragStart = [beginTx] { beginTx(TRANS("Backing Track Gain")); };

    fader.setRange(0.0, 1.0);
    fader.setSkewFactor(0.5);
    fader.setDoubleClickReturnValue(true, 0.8);
    fader.setTitle(TRANS("Backing Track Gain"));
    gainAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramBackingTrackGain, fader);

    panBar.setEnabled(false);
    panBar.setVisible(false);
    panPlate.setText(TRANS("ST"));
    lufsPlate.setVisible(false);

    setChannelMode(2);
    refresh();
}

void BackingTrackStrip::layoutContent()
{
    loadIcon.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
    insertHeaderLabel.setBounds(insertHeaderRect.getX() + 29, insertHeaderRect.getY(),
                                juce::jmax(0, insertHeaderRect.getWidth() - 32), bands::insertHeader);

    auto well = insertWellRect.reduced(6, 5);
    const bool compact = well.getHeight() < 112;
    const int gap = compact ? 2 : 4;

    loadButton.setBounds(well.removeFromTop(compact ? 19 : 22));
    well.removeFromTop(gap);

    trackNameLabel.setBounds(well.removeFromTop(compact ? 18 : 20));
    well.removeFromTop(gap);

    auto transportRow = well.removeFromTop(compact ? 21 : 24);
    const int btnW = transportRow.getWidth() / 3;
    playPauseButton.setBounds(transportRow.removeFromLeft(btnW).reduced(1, 0));
    stopButton.setBounds(transportRow.removeFromLeft(btnW).reduced(1, 0));
    loopButton.setBounds(transportRow.reduced(1, 0));
    well.removeFromTop(gap);

    if (well.getHeight() >= 24) {
        seekSlider.setBounds(well.removeFromTop(compact ? 14 : 16));
        well.removeFromTop(1);
        timeLabel.setBounds(well.removeFromTop(juce::jmin(14, well.getHeight())));
    } else {
        seekSlider.setBounds(well.removeFromTop(juce::jmax(0, well.getHeight())));
        timeLabel.setBounds(0, 0, 0, 0);
    }

    sendsPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
    sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                               juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);

    auto sendsWell = sendsWellRect.reduced(6, 0).withTrimmedTop(4);
    sendRoomRow.setBounds(sendsWell.removeFromTop(22));
    sendsWell.removeFromTop(4);
    sendGainSlider.setBounds(sendsWell.removeFromTop(juce::jmin(20, sendsWell.getHeight())));

    auto buttonsArea = buttonsRect.reduced(6, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    muteButton.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
    streamButton.setBounds(row1.reduced(1, 0));
}

void BackingTrackStrip::paintOverChildren(juce::Graphics& g)
{
    if (fileDragHover) {
        g.setColour(juce::Colour(0xff34b3c8).withAlpha(0.18f));
        g.fillRoundedRectangle(insertWellRect.toFloat().reduced(2.0f), 4.0f);
        g.setColour(juce::Colour(0xff34b3c8));
        g.drawRoundedRectangle(insertWellRect.toFloat().reduced(2.0f), 4.0f, 1.5f);
    }
}

void BackingTrackStrip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Backing"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Broadcast"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Track"), juce::dontSendNotification);
    footerName = TRANS("Backing");
    loadIcon.setTooltip(TRANS("Load Backing Track"));
    loadButton.setButtonText(TRANS("Load Track"));
    loadButton.setTooltip(TRANS("Load audio file (WAV, FLAC, OGG, AIFF, MP3, M4A) or drop here"));
    playPauseButton.setTooltip(TRANS("Play / Pause Backing Track"));
    stopButton.setTooltip(TRANS("Stop Backing Track"));
    loopButton.setTooltip(TRANS("Loop Backing Track"));
    seekSlider.setTooltip(TRANS("Seek Backing Track Position"));
    sendsPower.setTooltip(TRANS("Send Backing Track to Room"));
    sendRoomRow.setButtonText(TRANS("Send to Room"));
    sendRoomRow.setTooltip(TRANS("Broadcast backing track to all room members"));
    sendGainSlider.setTooltip(TRANS("Backing Track Room Send Gain"));
    muteButton.setTooltip(TRANS("Mute Backing Track"));
    streamButton.setTooltip(TRANS("Send Backing Track to Stream"));
    fader.setTitle(TRANS("Backing Track Gain"));
    panPlate.setText(TRANS("ST"));
    refresh();
    repaint();
}

void BackingTrackStrip::pollPeak()
{
    float left = 0.0f, right = 0.0f;
    processor.getBackingTrackPeaks(left, right);
    meter.pushRawPeak(left, right);
}

void BackingTrackStrip::refresh()
{
    const bool hasTrack = processor.hasBackingTrack();
    const bool trackPlaying = processor.isBackingTrackPlaying();
    const bool looping = processor.isBackingTrackLooping();
    const auto err = processor.getBackingTrackErrorMessage();
    const auto name = processor.getBackingTrackName();

    if (err.isNotEmpty()) {
        trackNameLabel.setText(err, juce::dontSendNotification);
        trackNameLabel.setColour(juce::Label::textColourId, console::redMute.brighter(0.25f));
        trackNameLabel.setTooltip(err);
    } else if (hasTrack && name.isNotEmpty()) {
        trackNameLabel.setText(name, juce::dontSendNotification);
        trackNameLabel.setColour(juce::Label::textColourId, console::textBright);
        trackNameLabel.setTooltip(name);
    } else {
        trackNameLabel.setText(TRANS("No Track"), juce::dontSendNotification);
        trackNameLabel.setColour(juce::Label::textColourId, console::textDim);
        trackNameLabel.setTooltip(TRANS("Drop an audio file here or click Load Track"));
    }

    playPauseButton.setEnabled(hasTrack);
    stopButton.setEnabled(hasTrack);
    loopButton.setEnabled(hasTrack);
    seekSlider.setEnabled(hasTrack);
    playPauseButton.setToggleState(trackPlaying, juce::dontSendNotification);
    playPauseButton.setButtonText(trackPlaying ? juce::String::fromUTF8("\xe2\x9d\x9a\xe2\x9d\x9a")
                                               : juce::String::fromUTF8("\xe2\x96\xb6"));
    loopButton.setToggleState(looping, juce::dontSendNotification);

    const double curSec = hasTrack ? processor.getBackingTrackCurrentSeconds() : 0.0;
    const double durSec = hasTrack ? processor.getBackingTrackDurationSeconds() : 0.0;
    if (!userSeeking) {
        const double prog = hasTrack ? processor.getBackingTrackProgressNormalized() : 0.0;
        if (std::abs(seekSlider.getValue() - prog) > 0.001)
            seekSlider.setValue(prog, juce::dontSendNotification);
        timeLabel.setText(formatTime(curSec) + " / " + formatTime(durSec), juce::dontSendNotification);
    }

    dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
}

bool BackingTrackStrip::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (const auto& f : files) {
        if (roombacking::RoomBackingTrackPlayer::isSupportedAudioFileExtension(f))
            return true;
    }
    return false;
}

void BackingTrackStrip::fileDragEnter(const juce::StringArray&, int, int)
{
    fileDragHover = true;
    repaint();
}

void BackingTrackStrip::fileDragExit(const juce::StringArray&)
{
    fileDragHover = false;
    repaint();
}

void BackingTrackStrip::filesDropped(const juce::StringArray& files, int, int)
{
    fileDragHover = false;
    repaint();
    if (!files.isEmpty())
        loadDroppedOrChosenFile(juce::File(files[0]));
}

void BackingTrackStrip::openFileChooser()
{
    auto wildcards = processor.getBackingTrackWildcardFilters();
    if (wildcards.isEmpty())
        wildcards = "*.wav;*.flac;*.ogg;*.aiff;*.aif;*.mp3;*.m4a;*.aac";
    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Select Backing Track"), juce::File{}, wildcards);
    juce::Component::SafePointer<BackingTrackStrip> safe(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe](const juce::FileChooser& chooser) {
                                 if (!safe)
                                     return;
                                 const auto result = chooser.getResult();
                                 if (result.existsAsFile())
                                     safe->loadDroppedOrChosenFile(result);
                             });
}

void BackingTrackStrip::loadDroppedOrChosenFile(const juce::File& file)
{
    processor.loadBackingTrackFile(file);
    refresh();
}

juce::String BackingTrackStrip::formatTime(double seconds)
{
    const int totalSec = juce::jmax(0, static_cast<int>(std::floor(seconds)));
    const int mins = totalSec / 60;
    const int secs = totalSec % 60;
    return juce::String::formatted("%02d:%02d", mins, secs);
}

void MetronomeStrip::BeatLedRow::updateState(const SonoAudio::MetronomeBeatState& nextState)
{
    const float nextIntensity =
        nextState.active ? std::pow(juce::jlimit(0.0f, 1.0f, nextState.beatRemainRatio), 2.4f) : 0.0f;
    const bool changed = (state.active != nextState.active) || (state.beatsPerBar != nextState.beatsPerBar) ||
                         (state.beatIndex != nextState.beatIndex) || (state.beatCounter != nextState.beatCounter) ||
                         (std::abs(displayedIntensity - nextIntensity) > 0.02f);
    state = nextState;
    displayedIntensity = nextIntensity;
    if (changed)
        repaint();
}

int MetronomeStrip::BeatLedRow::preferredHeight() const noexcept
{
    return state.beatsPerBar > 6 ? 20 : 12;
}

void MetronomeStrip::BeatLedRow::paint(juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat().reduced(1.0f, 0.5f);
    if (area.getWidth() < 8.0f || area.getHeight() < 6.0f)
        return;

    const int count = juce::jlimit(1, 12, state.beatsPerBar);
    const int rows = count > 6 ? 2 : 1;
    const int topCount = rows == 2 ? (count + 1) / 2 : count;
    const int botCount = count - topCount;

    const float rowH = area.getHeight() / (float)rows;
    const float maxCols = (float)juce::jmax(topCount, botCount);
    const float cellW = area.getWidth() / juce::jmax(1.0f, maxCols);
    const float diameter = juce::jlimit(4.5f, rows == 2 ? 6.5f : 7.5f, juce::jmin(cellW - 2.5f, rowH - 2.0f));

    const juce::Colour accentCol(0xffffb347);
    const juce::Colour beatCol(0xff4fc3ff);
    const juce::Colour offFill = console::well.brighter(0.08f);
    const juce::Colour offRing = console::border.brighter(0.18f);

    for (int i = 0; i < count; ++i) {
        const int row = (rows == 2 && i >= topCount) ? 1 : 0;
        const int col = row == 0 ? i : (i - topCount);
        const int colsInRow = row == 0 ? topCount : botCount;
        const float rowW = colsInRow * cellW;
        const float startX = area.getCentreX() - rowW * 0.5f;
        const float cx = startX + ((float)col + 0.5f) * cellW;
        const float cy = area.getY() + ((float)row + 0.5f) * rowH;

        const bool isCurrent = state.active && (i == state.beatIndex);
        const bool isAccent = (i == 0 && count > 1);
        const juce::Colour litCol = isAccent ? accentCol : beatCol;

        if (isCurrent) {
            const float level = 0.28f + 0.72f * displayedIntensity;
            if (displayedIntensity > 0.12f) {
                g.setColour(litCol.withAlpha(0.28f * displayedIntensity));
                g.fillEllipse(cx - diameter * 0.85f, cy - diameter * 0.85f, diameter * 1.7f, diameter * 1.7f);
            }
            g.setColour(offFill.interpolatedWith(litCol, level));
            g.fillEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter);
            g.setColour(litCol.withAlpha(0.85f));
            g.drawEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter, 0.9f);
        } else {
            g.setColour(isAccent ? offFill.interpolatedWith(accentCol, 0.12f) : offFill);
            g.fillEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter);
            g.setColour(isAccent ? accentCol.withAlpha(0.35f) : offRing);
            g.drawEllipse(cx - diameter * 0.5f, cy - diameter * 0.5f, diameter, diameter, 0.8f);
        }
    }
}

MetronomeStrip::BpmEntry::BpmEntry()
{
    value.setJustificationType(juce::Justification::centred);
    value.setFont(console::stripFont(15.5f, juce::Font::bold));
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

void MetronomeStrip::BpmEntry::refreshDisplay()
{
    if (value.isBeingEdited() || !getValue)
        return;
    const int shown = juce::roundToInt(getValue());
    if (value.getText().getIntValue() != shown)
        value.setText(juce::String(shown), juce::dontSendNotification);
}

void MetronomeStrip::BpmEntry::paint(juce::Graphics& g)
{
    const bool editing = value.isBeingEdited();
    const bool hovered = isMouseOver(true);
    auto box = value.getBounds().toFloat().reduced(0.5f);
    g.setColour(console::well);
    g.fillRoundedRectangle(box, 4.0f);
    g.setColour(editing ? console::blue : hovered ? console::blue.withAlpha(0.5f) : console::border);
    g.drawRoundedRectangle(box, 4.0f, 1.0f);
    // subtle caption below the value
    g.setColour(console::textFaint);
    g.setFont(console::stripFont(8.5f, juce::Font::bold));
    g.drawText("BPM", captionRect, juce::Justification::centred, false);
}

void MetronomeStrip::BpmEntry::resized()
{
    auto area = getLocalBounds();
    const int nudgeW = juce::jmin(16, area.getWidth() / 4);
    // 'BPM' caption sits in a fixed strip at the bottom; the '-' / value
    // / '+' row above it shares identical top Y, height and bottom Y.
    captionRect = area.removeFromBottom(11);
    area.removeFromBottom(1);
    auto row = area;
    minus.setBounds(row.removeFromLeft(nudgeW).reduced(1, 0));
    plus.setBounds(row.removeFromRight(nudgeW).reduced(1, 0));
    value.setBounds(row);
}

double MetronomeStrip::BpmEntry::clampBpm(double v) const
{
    return juce::jlimit(minBpm, maxBpm, v);
}

void MetronomeStrip::BpmEntry::commitText()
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

void MetronomeStrip::BpmEntry::nudge(double delta)
{
    if (getValue && onChange) {
        const double bpm = clampBpm(juce::roundToInt(getValue()) + delta);
        onChange(bpm);
    }
    refreshDisplay();
}

MetronomeStrip::BpmEntry::NudgeButton::NudgeButton(const juce::String& n) : juce::Button(n) {}

void MetronomeStrip::BpmEntry::NudgeButton::paintButton(juce::Graphics& g, bool hovered, bool pressed)
{
    auto b = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(console::sectionHeader.brighter(pressed ? -0.1f : hovered ? 0.14f : 0.05f));
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(hovered ? console::blue : console::border);
    g.drawRoundedRectangle(b, 4.0f, 1.0f);
    g.setColour(hovered || pressed ? console::textBright : console::textDim);
    g.setFont(console::stripFont(11.5f, juce::Font::bold));
    g.drawText(getName(), b.toNearestInt(), juce::Justification::centred, false);
}

SharedReverbStrip::SharedReverbStrip(SonobusAudioProcessor& p, std::function<void()> openSharedReverbIn)
    : StripBase(juce::Colour(0xff39b5b0), width), processor(p), openSharedReverb(std::move(openSharedReverbIn))
{
    insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Status"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
    footerTag = "FX";
    footerName = TRANS("Shared Reverb");

    meterPreButton.setTooltip(TRANS("Pre-fader meter (show 100% wet send to room instead of local return)"));
    meterPreButton.onClick = [this] { syncMeterSource(); };
    addChildComponent(meterPreButton);
    syncMeterSource();
    setChannelMode(2);

    setupButton.setTooltip(TRANS("Open shared reverb setup"));
    setupButton.setTitle(TRANS("Open shared reverb setup"));
    setupButton.onClick = [this] {
        if (openSharedReverb)
            openSharedReverb();
    };
    addAndMakeVisible(setupButton);

    addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
    addButton.setTitle(TRANS("Select or replace shared reverb plugin"));
    addButton.onClick = [this] { openReverbPicker(addButton); };
    addAndMakeVisible(addButton);

    reverbSlot.slot = 0;
    reverbSlot.dragEnabled = false;
    reverbSlot.emptyHint = TRANS("+ Select reverb...");
    reverbSlot.updateTooltip();
    reverbSlot.onAdd = [this](int, juce::Component& anchor) { openReverbPicker(anchor); };
    reverbSlot.onOpenEditor = [this](int) { openSharedReverbPluginEditor(); };
    reverbSlot.onToggleBypass = [this](int, bool state) {
        const bool oldState = processor.isSharedReverbBypassed();
        if (oldState == state) {
            refresh();
            return;
        }
        detail::performOwnedValueChange(
            this, processor, TRANS("Bypass Shared Reverb"), oldState, state,
            [](SonobusAudioProcessor& proc, bool v) { proc.setSharedReverbBypassed(v); },
            [](SharedReverbStrip& strip, bool) { strip.refresh(); });
    };
    reverbSlot.onContextMenu = [this](int, juce::Point<int> screenPos) { showReverbContextMenu(screenPos); };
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
    detail::bindUndoToggleButton(this, processor, sendMuteButton, TRANS("Mute Send"),
                                 [](SonobusAudioProcessor& proc, bool v) { proc.setSharedReverbSendMuted(v); });
    addChildComponent(sendMuteButton);

    preFaderButton.setButtonText(TRANS("Pre-Fader"));
    preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
    detail::bindUndoToggleButton(this, processor, preFaderButton, TRANS("Pre-Fader Send"),
                                 [](SonobusAudioProcessor& proc, bool v) { proc.setSharedReverbPreFader(v); });
    addChildComponent(preFaderButton);

    listenerStatus.setFont(console::stripFont(10.0f));
    listenerStatus.setColour(juce::Label::textColourId, console::textDim);
    listenerStatus.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(listenerStatus);

    // Buttons section aligned with PeerStrip / SelfStreamStrip
    mute.setButtonText("M");
    mute.setIcon(StudioButton::Icon::mute);
    mute.setTooltip(TRANS("Mute local shared reverb return"));
    detail::bindUndoToggleButton(
        this, processor, mute, TRANS("Mute Shared Reverb Return"),
        [](SonobusAudioProcessor& proc, bool hearEnabled) { proc.setSharedReverbHearEnabled(hearEnabled); }, true);
    addAndMakeVisible(mute);

    panBar.setEnabled(false);
    fader.setRange(0.0, 1.0);
    fader.setSkewFactor(0.4);
    fader.setDoubleClickReturnValue(true, 0.5);
    fader.setTitle(TRANS("Shared reverb wet level"));
    fader.onValueChange = [this] {
        processor.sharedReverbLevel = (float)fader.getValue();
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
    };
    detail::bindCommittedFaderUndo(this, processor, fader, dbPlate, TRANS("Shared Reverb Wet"),
                                   [](SonobusAudioProcessor& proc, double v) { proc.sharedReverbLevel = (float)v; });
    lufsPlate.onResetLufs = [this] {
        processor.resetSharedReverbLoudness(processor.isSharedReverbHosting() && meterPreButton.getToggleState());
    };
    refresh();
}

void SharedReverbStrip::layoutContent()
{
    insertHeaderLabel.setBounds(insertHeaderRect.getX() + 6, insertHeaderRect.getY(),
                                juce::jmax(0, insertHeaderRect.getWidth() - 58), bands::insertHeader);
    setupButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
    addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);

    auto well = insertWellRect.withTrimmedTop(2);
    const int slotH = juce::jmin(24, well.getHeight());
    reverbSlot.setBounds(well.removeFromTop(slotH));
    well.removeFromTop(2);
    auto details = well.reduced(4, 0);
    if (well.getHeight() < 90) {
        status.setBounds(details.removeFromTop(juce::jmin(16, details.getHeight())));
        details.removeFromTop(2);
        hostButton.setBounds(details.removeFromTop(juce::jmin(24, details.getHeight())).reduced(2, 0));
    } else {
        details.removeFromTop(3);
        status.setBounds(details.removeFromTop(juce::jmin(24, details.getHeight())));
        details.removeFromTop(5);
        hostButton.setBounds(details.removeFromTop(juce::jmin(24, details.getHeight())).reduced(2, 0));
    }

    sendsHeaderLabel.setBounds(sendsHeaderRect);
    sendMuteButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(4).withHeight(24));
    preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(30).withHeight(24));
    listenerStatus.setBounds(sendsWellRect.reduced(6, 4));

    auto buttonsArea = buttonsRect.reduced(6, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    if (meterPreButton.isVisible()) {
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        meterPreButton.setBounds(row1.reduced(1, 0));
    } else {
        mute.setBounds(row1.reduced(1, 0));
        meterPreButton.setBounds(0, 0, 0, 0);
    }
}

void SharedReverbStrip::paintOverChildren(juce::Graphics& g)
{
    juce::ignoreUnused(g);
}

void SharedReverbStrip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
    footerName = TRANS("Shared Reverb");
    setupButton.setTooltip(TRANS("Open shared reverb setup"));
    setupButton.setTitle(TRANS("Open shared reverb setup"));
    addButton.setTooltip(TRANS("Select or replace shared reverb plugin"));
    reverbSlot.emptyHint = TRANS("+ Select reverb...");
    reverbSlot.updateTooltip();
    hostButton.setTooltip(TRANS("Start or stop hosting the shared reverb"));
    sendMuteButton.setButtonText(TRANS("Mute Send"));
    sendMuteButton.setTooltip(TRANS("Mute shared reverb send to the room"));
    preFaderButton.setButtonText(TRANS("Pre-Fader"));
    preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
    mute.setTooltip(TRANS("Mute local shared reverb return"));
    meterPreButton.setTooltip(TRANS("Pre-fader meter (show 100% wet send to room instead of local return)"));
    fader.setTitle(TRANS("Shared reverb wet level"));
    refresh();
    repaint();
}

SharedReverbStrip::ReverbEditorWindow::ReverbEditorWindow(const juce::String& title, std::function<void()> onClosedIn)
    : juce::DocumentWindow(title, roomstyle::inkBg, closeButton), onClosed(std::move(onClosedIn))
{
    setUsingNativeTitleBar(true);
    setAlwaysOnTop(true);
}

SharedReverbStrip::ReverbEditorWindow::~ReverbEditorWindow()
{
    clearContentComponent();
}

void SharedReverbStrip::ReverbEditorWindow::closeButtonPressed()
{
    setVisible(false);
    if (onClosed)
        onClosed();
}

void SharedReverbStrip::openSharedReverbPluginEditor()
{
    auto* proc = &processor;
    processor.showSharedReverbPluginEditor([proc](auto& plugin) {
        auto* content = plugin.getActiveEditor();
        if (content == nullptr && plugin.hasEditor())
            content = plugin.createEditorAndMakeActive();
        if (!content)
            content = new juce::GenericAudioProcessorEditor(plugin);
        auto editor =
            std::make_unique<ReverbEditorWindow>(plugin.getName(), [proc] { proc->notifyPluginStateChanged(); });
        editor->setResizable(content->isResizable(), false);
        editor->setContentOwned(content, true);
        editor->centreWithSize(editor->getWidth(), editor->getHeight());
        return editor;
    });
}

void SharedReverbStrip::openReverbPicker(juce::Component& anchor)
{
    const auto currentId = processor.getSharedReverbPluginIdentifier();
    const auto actionText = processor.hasSharedReverbPlugin() ? TRANS("Replace") : TRANS("Load");
    juce::Component::SafePointer<SharedReverbStrip> safe(this);
    roomplugins::InlinePickerPopover::show(
        anchor, TRANS("Shared Reverb Plugin"), true, currentId,
        [safe](const juce::PluginDescription& desc, std::shared_ptr<juce::AudioPluginFormatManager> formats,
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
                juce::addDefaultFormatsToManager(*formats);
            }
            formats->createPluginInstanceAsync(
                desc, sampleRate, blockSize,
                [safe, formats, desc, done = std::move(done)](std::unique_ptr<juce::AudioPluginInstance> plugin,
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
                    const auto beforeSnap = detail::captureSharedReverbSnapshot(safe->processor);
                    if (!safe->processor.setSharedReverbPlugin(std::move(plugin))) {
                        if (done)
                            done(TRANS("The reverb plugin must support stereo input and output."));
                        return;
                    }
                    const auto afterSnap = detail::captureSharedReverbSnapshot(safe->processor);
                    if (oldId != newId) {
                        safe->processor.setSharedReverbWetOnlyConfirmed(false);
                        safe->processor.setSharedReverbBypassed(false);
                    }
                    auto* proc = &safe->processor;
                    auto& um = proc->getUndoManager();
                    um.beginNewTransaction(beforeSnap ? TRANS("Replace Shared Reverb Plugin")
                                                      : TRANS("Load Shared Reverb Plugin"));
                    um.perform(new roomundo::SharedReverbPluginUndoAction(
                        beforeSnap, afterSnap,
                        [proc](const std::optional<roomeffectpresets::SlotSnapshot>& snap) {
                            proc->restoreSharedReverbSnapshotAsync(snap);
                        },
                        true));
                    safe->refresh();
                    if (done)
                        done({});
                });
        },
        actionText);
}

void SharedReverbStrip::handleHostButton()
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
        hostButton, processor.getSharedReverbPluginName(),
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

void SharedReverbStrip::showReverbContextMenu(juce::Point<int> screenPos)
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
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({screenPos.x, screenPos.y, 1, 1}),
                       [safe, wasBypassed](int result) {
                           if (!safe || result == 0)
                               return;
                           switch (result) {
                           case 1:
                               safe->openSharedReverbPluginEditor();
                               break;
                           case 2:
                               detail::performOwnedValueChange(
                                   safe.getComponent(), safe->processor, TRANS("Bypass Shared Reverb"), wasBypassed,
                                   !wasBypassed,
                                   [](SonobusAudioProcessor& proc, bool v) { proc.setSharedReverbBypassed(v); },
                                   [](SharedReverbStrip& strip, bool) { strip.refresh(); });
                               break;
                           case 3:
                               safe->openReverbPicker(safe->reverbSlot);
                               break;
                           case 4: {
                               const auto beforeSnap = detail::captureSharedReverbSnapshot(safe->processor);
                               safe->processor.clearSharedReverbPlugin();
                               auto* proc = &safe->processor;
                               auto& um = proc->getUndoManager();
                               um.beginNewTransaction(TRANS("Remove Shared Reverb Plugin"));
                               um.perform(new roomundo::SharedReverbPluginUndoAction(
                                   beforeSnap, std::nullopt,
                                   [proc](const std::optional<roomeffectpresets::SlotSnapshot>& snap) {
                                       proc->restoreSharedReverbSnapshotAsync(snap);
                                   },
                                   true));
                               safe->refresh();
                               break;
                           }
                           case 5:
                               if (safe->openSharedReverb)
                                   safe->openSharedReverb();
                               break;
                           default:
                               break;
                           }
                       });
}

void SharedReverbStrip::refresh()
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

    const int latencySamples = hasPlugin ? processor.getSharedReverbLatencySamples() : 0;
    const double sampleRate = processor.getSampleRate();
    if (reverbSlot.occupied != hasPlugin || reverbSlot.bypassed != bypassed || reverbSlot.pluginName != pluginName ||
        reverbSlot.editorOpen != editorOpen || reverbSlot.latencySamples != latencySamples ||
        reverbSlot.sampleRate != sampleRate) {
        reverbSlot.occupied = hasPlugin;
        reverbSlot.bypassed = bypassed;
        reverbSlot.pluginName = pluginName;
        reverbSlot.editorOpen = editorOpen;
        reverbSlot.latencySamples = latencySamples;
        reverbSlot.sampleRate = sampleRate;
        reverbSlot.updateTooltip();
        reverbSlot.repaint();
    }
    updateFxLatencyBadge((hasPlugin && !bypassed) ? latencySamples : 0, sampleRate, true);

    juce::String statusText;
    if (hosting) {
        statusText =
            bypassed ? TRANS("Hosting") + juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed") : TRANS("Hosting");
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
    sendsHeaderLabel.setText(hosting ? TRANS("Host Send") : TRANS("Status"), juce::dontSendNotification);
    sendMuteButton.setVisible(hosting);
    preFaderButton.setVisible(hosting);
    listenerStatus.setVisible(!hosting);
    if (hosting) {
        sendMuteButton.setToggleState(processor.isSharedReverbSendMuted(), juce::dontSendNotification);
        preFaderButton.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
    } else {
        listenerStatus.setText(hostName.isNotEmpty() ? TRANS("Receiving")
                                                     : (available ? TRANS("Room Idle") : TRANS("Offline")),
                               juce::dontSendNotification);
    }

    if (meterPreButton.isVisible() != hosting) {
        meterPreButton.setVisible(hosting);
        layoutContent();
    }
    syncMeterSource();

    mute.setToggleState(!processor.isSharedReverbHearEnabled(), juce::dontSendNotification);
    if (!fader.isMouseButtonDown(true) && !fader.isGhostGliding()) {
        const float level = processor.sharedReverbLevel.get();
        if (std::abs((float)fader.getValue() - level) > 0.001f)
            fader.setValue(level, juce::dontSendNotification);
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(level), 1));
    }
    panPlate.setText("ST");
    lufsPlate.setIntegratedLufs(processor.getSharedReverbIntegratedLufs(hosting && meterPreButton.getToggleState()));
}

void SharedReverbStrip::syncMeterSource()
{
    const bool usePreFaderMeter = processor.isSharedReverbHosting() && meterPreButton.getToggleState();
    if (meterSourceBound && usePreFaderMeter == preFaderMeterActive)
        return;
    preFaderMeterActive = usePreFaderMeter;
    meterSourceBound = true;
    meter.setMeterSource(usePreFaderMeter ? &processor.getSharedReverbSendMeterSource()
                                          : &processor.getSharedReverbReturnMeterSource(),
                         2);
}

void SharedReverbStrip::updateFxLatencyBadge(int, double, bool) {}

// -----------------------------------------------------------------------
// SharedAux2Strip: Aux 2 (Shared Delay / Glue Bus)
// -----------------------------------------------------------------------
SharedAux2Strip::SharedAux2Strip(
    SonobusAudioProcessor& p,
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn)
    : StripBase(juce::Colour(0xff9b6bff), width), processor(p), openInsertsFn(std::move(openInsertsFnIn)),
      insertRack(p.getSharedAux2Insert(), p.getSharedAux2Name())
{
    insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Route"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Aux Bus"), juce::dontSendNotification);
    footerTag = "AUX 2";
    footerName = processor.getSharedAux2Name();

    bypassAll.setTooltip(TRANS("Bypass Aux 2 bus"));
    bypassAll.setToggleState(!processor.isSharedAux2Bypassed(), juce::dontSendNotification);
    detail::bindUndoToggleButton(
        this, processor, bypassAll, TRANS("Bypass Aux 2"),
        [](SonobusAudioProcessor& proc, bool bp) { proc.setSharedAux2Bypassed(bp); }, true);
    addAndMakeVisible(bypassAll);

    abButton.setClickingTogglesState(false);
    abButton.setTooltip(TRANS("Toggle A/B insert comparison snapshot"));
    abButton.onClick = [this] { insertRack.toggleAB(); };
    addChildComponent(abButton);

    presetButton.setTooltip(TRANS("Open Aux 2 inserts / FX chain presets"));
    presetButton.onClick = [this] {
        juce::PopupMenu menu;
        juce::Component::SafePointer<SharedAux2Strip> safe(this);
        roomplugins::populatePresetMenu(
            menu, processor.getSharedAux2Insert(), footerName, this,
            [safe] {
                if (safe)
                    safe->insertRack.refresh(safe->processor.getSampleRate());
            },
            [safe] {
                if (safe)
                    safe->openInsertWindow();
            });
        menu.addSeparator();
        menu.addItem(9001, TRANS("Reset Bus Label"));
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton), [safe](int res) {
            if (safe && res == 9001) {
                safe->processor.setSharedAux2Name(roomsharedaux::kDefaultAux2Label);
                safe->refresh();
            }
        });
    };
    addAndMakeVisible(presetButton);

    addButton.setTooltip(TRANS("Add insert plugin to Aux 2"));
    addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
    addAndMakeVisible(addButton);

    insertRack.onOpenPanel = [this] { openInsertWindow(); };
    insertRack.onStateChanged = [this](int occupied, bool) {
        addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        detail::syncAbButton(abButton, insertRack);
        processor.notifyPluginStateChanged();
    };
    insertRack.onPluginEditorClosed = [this] { processor.notifyPluginStateChanged(); };
    insertRack.onABStateChanged = [this] { detail::syncAbButton(abButton, insertRack); };
    detail::wireInsertRackUndo(insertRack, processor, processor.getSharedAux2Insert());
    addAndMakeVisible(insertRack);

    busNameLabel.setJustificationType(juce::Justification::centred);
    busNameLabel.setFont(console::stripFont(10.0f, juce::Font::bold));
    busNameLabel.setColour(juce::Label::backgroundColourId, juce::Colour(0xff14171c));
    busNameLabel.setColour(juce::Label::outlineColourId, console::border);
    busNameLabel.setColour(juce::Label::textColourId, console::textBright);
    busNameLabel.setEditable(false, true, false);
    busNameLabel.setTooltip(TRANS("Double-click to rename Aux 2 bus (clear to reset)"));
    busNameLabel.setText(processor.getSharedAux2Name(), juce::dontSendNotification);
    busNameLabel.onTextChange = [this] {
        processor.setSharedAux2Name(busNameLabel.getText());
        const auto clean = processor.getSharedAux2Name();
        busNameLabel.setText(clean, juce::dontSendNotification);
        footerName = clean;
        insertRack.setChannelName(clean);
        repaint();
    };
    addAndMakeVisible(busNameLabel);

    monButton.setTooltip(TRANS("Route Aux 2 return to local monitor"));
    monButton.setToggleState(processor.isSharedAux2ToMonitor(), juce::dontSendNotification);
    monButton.onClick = [this] { processor.setSharedAux2ToMonitor(monButton.getToggleState()); };
    addAndMakeVisible(monButton);

    strButton.setTooltip(TRANS("Route Aux 2 return to OBS stream mix"));
    strButton.setToggleState(processor.isSharedAux2ToStream(), juce::dontSendNotification);
    strButton.onClick = [this] { processor.setSharedAux2ToStream(strButton.getToggleState()); };
    addAndMakeVisible(strButton);

    mute.setButtonText("M");
    mute.setIcon(StudioButton::Icon::mute);
    mute.setTooltip(TRANS("Mute Aux 2 bus"));
    mute.setToggleState(processor.isSharedAux2Muted(), juce::dontSendNotification);
    detail::bindUndoToggleButton(this, processor, mute, TRANS("Mute Aux 2"),
                                 [](SonobusAudioProcessor& proc, bool v) { proc.setSharedAux2Muted(v); });
    addAndMakeVisible(mute);

    solo.setButtonText("S");
    solo.setTooltip(TRANS("Solo Aux 2 return"));
    solo.setToggleState(processor.isSharedAux2Soloed(), juce::dontSendNotification);
    detail::bindUndoToggleButton(this, processor, solo, TRANS("Solo Aux 2"),
                                 [](SonobusAudioProcessor& proc, bool v) { proc.setSharedAux2Soloed(v); });
    addAndMakeVisible(solo);

    fader.setRange(0.0, 2.0);
    fader.setSkewFactor(0.4);
    fader.setDoubleClickReturnValue(true, 1.0);
    fader.setTitle(TRANS("Aux 2 Return"));
    fader.setValue(processor.getSharedAux2ReturnGain(), juce::dontSendNotification);
    fader.onValueChange = [this] {
        const float g = static_cast<float>(fader.getValue());
        processor.setSharedAux2ReturnGain(g);
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(g), 1));
    };
    detail::bindCommittedFaderUndo(
        this, processor, fader, dbPlate, TRANS("Aux 2 Return"),
        [](SonobusAudioProcessor& proc, double v) { proc.setSharedAux2ReturnGain(static_cast<float>(v)); });
    meter.setRawPeakMode(2);
    lufsPlate.onResetLufs = [this] { processor.resetSharedAux2Loudness(); };
    setChannelMode(2);
    refresh();
}

SharedAux2Strip::~SharedAux2Strip()
{
    insertWindow.reset();
}

void SharedAux2Strip::openInsertWindow()
{
    const auto title = processor.getSharedAux2Name();
    if (openInsertsFn) {
        openInsertsFn(processor.getSharedAux2Insert(), title);
        return;
    }
    if (!insertWindow) {
        insertWindow = std::make_unique<roompeerreceive::Window>(title + " - " + TRANS("Inserts"));
        insertWindow->setContentOwned(new roompeerreceive::View(processor.getSharedAux2Insert()), true);
        insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
    }
    insertWindow->setVisible(true);
    insertWindow->toFront(true);
}

void SharedAux2Strip::layoutContent()
{
    bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
    abButton.setBounds(insertHeaderRect.getRight() - 72, insertHeaderRect.getY() + 4, 19, 18);
    presetButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
    addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);
    insertRack.setBounds(insertWellRect.withTrimmedTop(2));

    sendsHeaderLabel.setBounds(sendsHeaderRect.reduced(6, 0));
    busNameLabel.setBounds(sendsWellRect.reduced(6, 0).withTrimmedTop(4).withHeight(22));
    auto routeRow = sendsWellRect.reduced(6, 0).withTrimmedTop(31).withHeight(22);
    monButton.setBounds(routeRow.removeFromLeft(routeRow.getWidth() / 2).reduced(1, 0));
    strButton.setBounds(routeRow.reduced(1, 0));

    auto buttonsArea = buttonsRect.reduced(4, 3);
    auto row1 = buttonsArea.removeFromTop(24);
    mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
    solo.setBounds(row1.reduced(1, 0));
}

void SharedAux2Strip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Route"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Aux Bus"), juce::dontSendNotification);
    bypassAll.setTooltip(TRANS("Bypass Aux 2 bus"));
    monButton.setTooltip(TRANS("Route Aux 2 return to local monitor"));
    strButton.setTooltip(TRANS("Route Aux 2 return to OBS stream mix"));
    mute.setTooltip(TRANS("Mute Aux 2 bus"));
    solo.setTooltip(TRANS("Solo Aux 2 return"));
}

void SharedAux2Strip::pollPeak()
{
    float left = 0.0f, right = 0.0f;
    processor.getSharedAux2Peaks(left, right);
    meter.pushRawPeak(left, right);
}

void SharedAux2Strip::refresh()
{
    const auto name = processor.getSharedAux2Name();
    if (!busNameLabel.isBeingEdited() && busNameLabel.getText() != name)
        busNameLabel.setText(name, juce::dontSendNotification);
    if (footerName != name) {
        footerName = name;
        insertRack.setChannelName(name);
        repaint(footerRect);
    }
    bypassAll.setToggleState(!processor.isSharedAux2Bypassed(), juce::dontSendNotification);
    monButton.setToggleState(processor.isSharedAux2ToMonitor(), juce::dontSendNotification);
    strButton.setToggleState(processor.isSharedAux2ToStream(), juce::dontSendNotification);
    mute.setToggleState(processor.isSharedAux2Muted(), juce::dontSendNotification);
    solo.setToggleState(processor.isSharedAux2Soloed(), juce::dontSendNotification);
    if (!fader.isMouseButtonDown(true) && !fader.isGhostGliding()) {
        const float g = processor.getSharedAux2ReturnGain();
        if (std::abs(static_cast<float>(fader.getValue()) - g) > 0.001f)
            fader.setValue(g, juce::dontSendNotification);
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(g), 1));
    }
    lufsPlate.setIntegratedLufs(processor.getSharedAux2IntegratedLufs());
    insertRack.refresh(processor.getSampleRate());
    detail::syncAbButton(abButton, insertRack);
}

MasterLimiterPanel::MasterLimiterPanel(SonobusAudioProcessor& p) : processor(p)
{
    title.setText(TRANS("Soft Limiter"), juce::dontSendNotification);
    title.setFont(console::stripFont(13.0f, juce::Font::bold));
    title.setColour(juce::Label::textColourId, console::textBright);
    addAndMakeVisible(title);

    enableButton.setButtonText(TRANS("Enabled"));
    enableButton.setTooltip(TRANS("Enable Soft Limiter"));
    enableButton.setClickingTogglesState(true);
    enableButton.onClick = [this] {
        const bool newState = enableButton.getToggleState();
        detail::performOwnedValueChange(
            this, processor, TRANS("Soft Limiter"), !newState, newState,
            [](SonobusAudioProcessor& proc, bool v) { proc.setMasterLimiterEnabled(v); },
            [](MasterLimiterPanel& panel, bool v) {
                if (panel.enableButton.getToggleState() != v)
                    panel.enableButton.setToggleState(v, juce::dontSendNotification);
                if (panel.onChanged)
                    panel.onChanged();
            });
    };
    addAndMakeVisible(enableButton);

    thresholdLabel.setText(TRANS("Threshold"), juce::dontSendNotification);
    thresholdLabel.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(thresholdLabel);
    threshold.setSliderStyle(juce::Slider::LinearHorizontal);
    threshold.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 22);
    threshold.setRange(-12.0, -0.1, 0.1);
    threshold.setDoubleClickReturnValue(true, -1.0);
    threshold.setTitle(TRANS("Limiter Threshold"));
    threshold.setTooltip(TRANS("Limiter Threshold"));
    wireSliderUndo(
        threshold, thresholdDragStart, thresholdCommitted, TRANS("Limiter Threshold"),
        [](SonobusAudioProcessor& proc, float v) { proc.setMasterLimiterThresholdDb(v); },
        [](const SonobusAudioProcessor& proc) { return proc.getMasterLimiterThresholdDb(); });
    addAndMakeVisible(threshold);

    ceilingLabel.setText(TRANS("Ceiling"), juce::dontSendNotification);
    ceilingLabel.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(ceilingLabel);
    ceiling.setSliderStyle(juce::Slider::LinearHorizontal);
    ceiling.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 22);
    ceiling.setRange(-6.0, 0.0, 0.1);
    ceiling.setDoubleClickReturnValue(true, -0.2);
    ceiling.setTitle(TRANS("Limiter Ceiling"));
    ceiling.setTooltip(TRANS("Limiter Ceiling"));
    wireSliderUndo(
        ceiling, ceilingDragStart, ceilingCommitted, TRANS("Limiter Ceiling"),
        [](SonobusAudioProcessor& proc, float v) { proc.setMasterLimiterCeilingDb(v); },
        [](const SonobusAudioProcessor& proc) { return proc.getMasterLimiterCeilingDb(); });
    addAndMakeVisible(ceiling);

    prePeakLabel.setFont(console::stripFont(11.0f));
    prePeakLabel.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(prePeakLabel);
    grLabel.setFont(console::stripFont(11.0f));
    grLabel.setColour(juce::Label::textColourId, console::textDim);
    grLabel.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(grLabel);

    resetButton.setButtonText(TRANS("Reset Defaults"));
    resetButton.setTooltip(TRANS("Reset Limiter Defaults"));
    resetButton.onClick = [this] {
        const std::pair<float, float> oldValues{processor.getMasterLimiterThresholdDb(),
                                                processor.getMasterLimiterCeilingDb()};
        detail::performOwnedValueChange(
            this, processor, TRANS("Reset Limiter Defaults"), oldValues, std::pair<float, float>{-1.0f, -0.2f},
            [](SonobusAudioProcessor& proc, const std::pair<float, float>& values) {
                proc.setMasterLimiterThresholdDb(values.first);
                proc.setMasterLimiterCeilingDb(values.second);
            },
            [](MasterLimiterPanel& panel, const std::pair<float, float>&) {
                panel.syncFromProcessor();
                if (panel.onChanged)
                    panel.onChanged();
            });
    };
    addAndMakeVisible(resetButton);

    setSize(320, 204);
    syncFromProcessor();
    if (isVisible())
        startTimerHz(10);
}

void MasterLimiterPanel::wireSliderUndo(juce::Slider& slider, std::optional<double>& dragStart, double& committedValue,
                                        const juce::String& actionName,
                                        std::function<void(SonobusAudioProcessor&, float)> setter,
                                        std::function<float(const SonobusAudioProcessor&)> getter)
{
    auto commitChange = [this, &slider, &committedValue, actionName, setter, getter](double oldValue, double newValue) {
        detail::performOwnedValueChange(
            this, processor, actionName, oldValue, newValue,
            [setter](SonobusAudioProcessor& proc, double target) { setter(proc, static_cast<float>(target)); },
            [&slider, &committedValue, getter](MasterLimiterPanel& panel, double) {
                const double actual = getter(panel.processor);
                panel.syncing = true;
                slider.setValue(actual, juce::dontSendNotification);
                panel.syncing = false;
                committedValue = actual;
                if (panel.onChanged)
                    panel.onChanged();
            });
    };

    slider.onDragStart = [&slider, &dragStart] { dragStart = slider.getValue(); };
    slider.onValueChange = [this, &slider, &dragStart, &committedValue, setter, commitChange] {
        if (syncing)
            return;
        const double v = slider.getValue();
        setter(processor, static_cast<float>(v));
        if (onChanged)
            onChanged();
        if (dragStart.has_value())
            return;
        if (std::abs(v - committedValue) > 0.001)
            commitChange(committedValue, v);
    };
    slider.onDragEnd = [&slider, &dragStart, commitChange] {
        if (!dragStart.has_value())
            return;
        const double start = *dragStart;
        dragStart.reset();
        const double end = slider.getValue();
        if (std::abs(end - start) <= 0.001)
            return;
        commitChange(start, end);
    };
}

MasterLimiterPanel::~MasterLimiterPanel()
{
    stopTimer();
}

void MasterLimiterPanel::visibilityChanged()
{
    if (isVisible()) {
        syncFromProcessor();
        if (!isTimerRunning())
            startTimerHz(10);
    } else {
        stopTimer();
    }
}

void MasterLimiterPanel::paint(juce::Graphics& g)
{
    g.fillAll(console::stripSurface);
    g.setColour(console::border);
    g.drawRect(getLocalBounds());
}

void MasterLimiterPanel::resized()
{
    auto area = getLocalBounds().reduced(12);
    title.setBounds(area.removeFromTop(24));
    area.removeFromTop(8);
    enableButton.setBounds(area.removeFromTop(24).withWidth(120));
    area.removeFromTop(6);
    auto thresholdRow = area.removeFromTop(24);
    thresholdLabel.setBounds(thresholdRow.removeFromLeft(84));
    threshold.setBounds(thresholdRow);
    area.removeFromTop(4);
    auto ceilingRow = area.removeFromTop(24);
    ceilingLabel.setBounds(ceilingRow.removeFromLeft(84));
    ceiling.setBounds(ceilingRow);
    area.removeFromTop(6);
    auto readoutRow = area.removeFromTop(22);
    prePeakLabel.setBounds(readoutRow.removeFromLeft(readoutRow.getWidth() / 2));
    grLabel.setBounds(readoutRow);
    area.removeFromTop(6);
    resetButton.setBounds(area.removeFromTop(24).withWidth(140));
}

void MasterLimiterPanel::timerCallback()
{
    if (!isShowing())
        return;
    syncFromProcessor();
}

void MasterLimiterPanel::syncFromProcessor()
{
    const bool enabled = processor.isMasterLimiterEnabled();
    if (enableButton.getToggleState() != enabled)
        enableButton.setToggleState(enabled, juce::dontSendNotification);

    syncing = true;
    if (!threshold.isMouseButtonDown(true)) {
        const double t = processor.getMasterLimiterThresholdDb();
        if (std::abs(threshold.getValue() - t) > 0.001)
            threshold.setValue(t, juce::dontSendNotification);
        if (!thresholdDragStart.has_value())
            thresholdCommitted = t;
    }
    if (!ceiling.isMouseButtonDown(true)) {
        const double c = processor.getMasterLimiterCeilingDb();
        if (std::abs(ceiling.getValue() - c) > 0.001)
            ceiling.setValue(c, juce::dontSendNotification);
        if (!ceilingDragStart.has_value())
            ceilingCommitted = c;
    }
    syncing = false;

    const float pre = processor.getMasterPrePeakDb();
    const float gr = processor.getMasterGainReductionDb();
    const juce::String preText =
        TRANS("Pre-Peak") + ": " + (pre <= -90.0f ? juce::String("-inf") : juce::String(pre, 1)) + " dB";
    if (preText != lastPrePeakText) {
        lastPrePeakText = preText;
        prePeakLabel.setText(preText, juce::dontSendNotification);
    }
    const juce::String grText = "GR: " + juce::String(gr, 1) + " dB";
    if (grText != lastGrText) {
        lastGrText = grText;
        grLabel.setText(grText, juce::dontSendNotification);
    }
}

namespace
{
uint32 effectiveRecordingOptions(uint32 opts)
{
    if (opts == SonobusAudioProcessor::RecordDefaultOptions) {
        return SonobusAudioProcessor::RecordMix | SonobusAudioProcessor::RecordSelf |
               SonobusAudioProcessor::RecordIndividualUsers | SonobusAudioProcessor::RecordSharedAux1 |
               SonobusAudioProcessor::RecordSharedAux2;
    }
    return opts;
}

juce::File configuredRecordingDir(const SonobusAudioProcessor& p)
{
    const auto url = p.getDefaultRecordingDirectory();
    return url.isLocalFile() ? url.getLocalFile() : juce::File();
}

juce::File fallbackRecordingDir()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory)
        .getChildFile("SonoRoom")
        .getChildFile("Recordings");
}
} // namespace

RecordingSettingsPanel::RecordingSettingsPanel(SonobusAudioProcessor& p) : processor(p)
{
    title.setText(TRANS("Multitrack Recording"), juce::dontSendNotification);
    title.setFont(console::stripFont(13.0f, juce::Font::bold));
    title.setColour(juce::Label::textColourId, console::textBright);
    addAndMakeVisible(title);

    liveTakeNote.setText(TRANS("Changes apply to next take"), juce::dontSendNotification);
    liveTakeNote.setFont(console::stripFont(10.0f, juce::Font::italic));
    liveTakeNote.setColour(juce::Label::textColourId, console::amberSolo);
    liveTakeNote.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(liveTakeNote);

    folderHeader.setText(TRANS("Output Folder"), juce::dontSendNotification);
    folderHeader.setFont(console::stripFont(10.5f, juce::Font::bold));
    folderHeader.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(folderHeader);

    folderPath.setFont(console::stripFont(11.0f));
    folderPath.setColour(juce::Label::backgroundColourId, console::well);
    folderPath.setColour(juce::Label::outlineColourId, console::border);
    folderPath.setColour(juce::Label::textColourId, console::textBright);
    folderPath.setBorderSize(juce::BorderSize<int>(2, 6, 2, 6));
    folderPath.setMinimumHorizontalScale(0.75f);
    addAndMakeVisible(folderPath);

    chooseButton.setButtonText(TRANS("Choose..."));
    chooseButton.setTooltip(TRANS("Choose default recording folder"));
    chooseButton.onClick = [this] { chooseFolder(); };
    addAndMakeVisible(chooseButton);

    openButton.setButtonText(TRANS("Open"));
    openButton.setTooltip(TRANS("Open recording folder"));
    openButton.onClick = [this] { openFolder(); };
    addAndMakeVisible(openButton);

    stemsHeader.setText(TRANS("Stems"), juce::dontSendNotification);
    stemsHeader.setFont(console::stripFont(10.5f, juce::Font::bold));
    stemsHeader.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(stemsHeader);

    auto configureStem = [this](StudioButton& btn, const juce::String& text, uint32 bit) {
        btn.setButtonText(text);
        btn.setTooltip(text);
        btn.onClick = [this, bit, &btn] { toggleStemOption(bit, btn); };
        addAndMakeVisible(btn);
    };
    configureStem(stemMix, TRANS("Master Mix"), SonobusAudioProcessor::RecordMix);
    configureStem(stemSelf, TRANS("Self"), SonobusAudioProcessor::RecordSelf);
    configureStem(stemPeers, TRANS("Remote Peers"), SonobusAudioProcessor::RecordIndividualUsers);
    configureStem(stemAux1, TRANS("Shared Aux 1"), SonobusAudioProcessor::RecordSharedAux1);
    configureStem(stemAux2, TRANS("Shared Aux 2"), SonobusAudioProcessor::RecordSharedAux2);
    configureStem(stemMixMinus, TRANS("Mix-Minus Self"), SonobusAudioProcessor::RecordMixMinusSelf);

    formatLabel.setText(TRANS("Format"), juce::dontSendNotification);
    formatLabel.setFont(console::stripFont(11.0f));
    formatLabel.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(formatLabel);

    formatBox.addItem(TRANS("WAV 24-bit (Lossless)"), 1);
    formatBox.addItem(TRANS("WAV 16-bit (Lossless)"), 2);
    formatBox.addItem(TRANS("FLAC 24-bit (Lossless)"), 3);
    formatBox.addItem(TRANS("FLAC 16-bit (Lossless)"), 4);
    formatBox.setTitle(TRANS("Recording Format"));
    formatBox.setTooltip(TRANS("Recording Format"));
    formatBox.onChange = [this] {
        const int id = formatBox.getSelectedId();
        if (id == 1) {
            processor.setDefaultRecordingFormat(SonobusAudioProcessor::FileFormatWAV);
            processor.setDefaultRecordingBitsPerSample(24);
        } else if (id == 2) {
            processor.setDefaultRecordingFormat(SonobusAudioProcessor::FileFormatWAV);
            processor.setDefaultRecordingBitsPerSample(16);
        } else if (id == 3) {
            processor.setDefaultRecordingFormat(SonobusAudioProcessor::FileFormatFLAC);
            processor.setDefaultRecordingBitsPerSample(24);
        } else if (id == 4) {
            processor.setDefaultRecordingFormat(SonobusAudioProcessor::FileFormatFLAC);
            processor.setDefaultRecordingBitsPerSample(16);
        }
        if (onSettingsChanged)
            onSettingsChanged();
    };
    addAndMakeVisible(formatBox);

    behaviorHeader.setText(TRANS("Behavior"), juce::dontSendNotification);
    behaviorHeader.setFont(console::stripFont(10.5f, juce::Font::bold));
    behaviorHeader.setColour(juce::Label::textColourId, console::textDim);
    addAndMakeVisible(behaviorHeader);

    selfPreFxButton.setButtonText(TRANS("Self Pre-FX"));
    selfPreFxButton.setTooltip(TRANS("Record your dry input before inserts"));
    selfPreFxButton.onClick = [this] {
        processor.setSelfRecordingPreFX(selfPreFxButton.getToggleState());
        if (onSettingsChanged)
            onSettingsChanged();
    };
    addAndMakeVisible(selfPreFxButton);

    selfMuteSilenceButton.setButtonText(TRANS("Mute Self -> Silence"));
    selfMuteSilenceButton.setTooltip(TRANS("Write silence to Self stem while muted"));
    selfMuteSilenceButton.onClick = [this] {
        processor.setSelfRecordingSilenceWhenMuted(selfMuteSilenceButton.getToggleState());
        if (onSettingsChanged)
            onSettingsChanged();
    };
    addAndMakeVisible(selfMuteSilenceButton);

    openOnStopButton.setButtonText(TRANS("Open folder on stop"));
    openOnStopButton.setTooltip(TRANS("Reveal the take folder when recording stops"));
    openOnStopButton.onClick = [this] {
        processor.setRecordFinishOpens(openOnStopButton.getToggleState());
        if (onSettingsChanged)
            onSettingsChanged();
    };
    addAndMakeVisible(openOnStopButton);

    setSize(348, 326);
    syncFromProcessor();
}

void RecordingSettingsPanel::paint(juce::Graphics& g)
{
    g.fillAll(console::stripSurface);
    g.setColour(console::border);
    g.drawRect(getLocalBounds());
}

void RecordingSettingsPanel::resized()
{
    auto area = getLocalBounds().reduced(12);
    auto headerRow = area.removeFromTop(24);
    liveTakeNote.setBounds(headerRow.removeFromRight(156));
    title.setBounds(headerRow);
    area.removeFromTop(8);

    folderHeader.setBounds(area.removeFromTop(16));
    area.removeFromTop(2);
    auto folderRow = area.removeFromTop(24);
    openButton.setBounds(folderRow.removeFromRight(50));
    folderRow.removeFromRight(4);
    chooseButton.setBounds(folderRow.removeFromRight(76));
    folderRow.removeFromRight(6);
    folderPath.setBounds(folderRow);
    area.removeFromTop(10);

    stemsHeader.setBounds(area.removeFromTop(16));
    area.removeFromTop(4);
    const int colGap = 6;
    const int colW = (area.getWidth() - colGap) / 2;
    auto layoutPair = [&](StudioButton& left, StudioButton& right) {
        auto row = area.removeFromTop(24);
        left.setBounds(row.removeFromLeft(colW));
        row.removeFromLeft(colGap);
        right.setBounds(row);
        area.removeFromTop(4);
    };
    layoutPair(stemMix, stemSelf);
    layoutPair(stemPeers, stemAux1);
    layoutPair(stemAux2, stemMixMinus);
    area.removeFromTop(6);

    auto fmtRow = area.removeFromTop(24);
    formatLabel.setBounds(fmtRow.removeFromLeft(62));
    formatBox.setBounds(fmtRow);
    area.removeFromTop(10);

    behaviorHeader.setBounds(area.removeFromTop(16));
    area.removeFromTop(4);
    auto behRow1 = area.removeFromTop(24);
    selfPreFxButton.setBounds(behRow1.removeFromLeft(colW));
    behRow1.removeFromLeft(colGap);
    selfMuteSilenceButton.setBounds(behRow1);
    area.removeFromTop(4);
    openOnStopButton.setBounds(area.removeFromTop(24));
}

void RecordingSettingsPanel::syncFromProcessor()
{
    liveTakeNote.setVisible(processor.isRecordingToFile());
    updateFolderDisplay();

    const uint32 opts = effectiveRecordingOptions(processor.getDefaultRecordingOptions());
    stemMix.setToggleState((opts & SonobusAudioProcessor::RecordMix) != 0, juce::dontSendNotification);
    stemSelf.setToggleState((opts & SonobusAudioProcessor::RecordSelf) != 0, juce::dontSendNotification);
    stemPeers.setToggleState((opts & SonobusAudioProcessor::RecordIndividualUsers) != 0, juce::dontSendNotification);
    stemAux1.setToggleState((opts & SonobusAudioProcessor::RecordSharedAux1) != 0, juce::dontSendNotification);
    stemAux2.setToggleState((opts & SonobusAudioProcessor::RecordSharedAux2) != 0, juce::dontSendNotification);
    stemMixMinus.setToggleState((opts & SonobusAudioProcessor::RecordMixMinusSelf) != 0, juce::dontSendNotification);

    const auto fmt = processor.getDefaultRecordingFormat();
    const int bits = processor.getDefaultRecordingBitsPerSample();
    int id = 1;
    if (fmt == SonobusAudioProcessor::FileFormatFLAC)
        id = (bits <= 16) ? 4 : 3;
    else
        id = (bits <= 16) ? 2 : 1;
    formatBox.setSelectedId(id, juce::dontSendNotification);

    selfPreFxButton.setToggleState(processor.getSelfRecordingPreFX(), juce::dontSendNotification);
    selfMuteSilenceButton.setToggleState(processor.getSelfRecordingSilenceWhenMuted(), juce::dontSendNotification);
    openOnStopButton.setToggleState(processor.getRecordFinishOpens(), juce::dontSendNotification);
}

void RecordingSettingsPanel::updateFolderDisplay()
{
    const auto dir = configuredRecordingDir(processor);
    if (dir != juce::File()) {
        const auto full = dir.getFullPathName();
        folderPath.setText(full, juce::dontSendNotification);
        folderPath.setTooltip(full);
        openButton.setEnabled(dir.exists() || processor.getLastRecordingDirectory().exists());
    } else {
        const auto fb = fallbackRecordingDir();
        folderPath.setText(fb.getFullPathName(), juce::dontSendNotification);
        folderPath.setTooltip(fb.getFullPathName());
        openButton.setEnabled(fb.exists() || processor.getLastRecordingDirectory().exists());
    }
}

void RecordingSettingsPanel::toggleStemOption(uint32 bit, StudioButton& button)
{
    const uint32 current = effectiveRecordingOptions(processor.getDefaultRecordingOptions());
    const uint32 next = button.getToggleState() ? (current | bit) : (current & ~bit);
    if (next == 0) {
        button.setToggleState(true, juce::dontSendNotification);
        return;
    }
    processor.setDefaultRecordingOptions(next);
    if (onSettingsChanged)
        onSettingsChanged();
}

void RecordingSettingsPanel::chooseFolder()
{
    auto initialDir = configuredRecordingDir(processor);
    if (initialDir == juce::File() || !initialDir.exists()) {
        const auto fb = fallbackRecordingDir();
        initialDir = fb.exists() ? fb : juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    }
    fileChooser = std::make_unique<juce::FileChooser>(TRANS("Select Recording Folder"), initialDir, juce::String());
    auto safe = juce::Component::SafePointer<RecordingSettingsPanel>(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                             [safe](const juce::FileChooser& fc) {
                                 if (!safe)
                                     return;
                                 const auto result = fc.getResult();
                                 if (result != juce::File() && result.isDirectory()) {
                                     safe->processor.setDefaultRecordingDirectory(juce::URL(result));
                                     safe->updateFolderDisplay();
                                     if (safe->onSettingsChanged)
                                         safe->onSettingsChanged();
                                 }
                             });
}

void RecordingSettingsPanel::openFolder()
{
    const auto lastDir = processor.getLastRecordingDirectory();
    const auto defDir = configuredRecordingDir(processor);
    if (defDir.exists())
        defDir.revealToUser();
    else if (lastDir.exists())
        lastDir.revealToUser();
    else {
        const auto fb = fallbackRecordingDir();
        if (fb.exists())
            fb.revealToUser();
    }
}

MasterStrip::MasterStrip(
    SonobusAudioProcessor& p,
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn)
    : StripBase(juce::Colour(0xffb83c45), width), processor(p), openInsertsFn(std::move(openInsertsFnIn)),
      preRack(p.getMasterPreInsert(), "Master Pre"), postRack(p.getMasterPostInsert(), "Master Post")
{
    insertHeaderLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Soft Limiter"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
    footerTag = "M";
    footerName = TRANS("Master");

    preLabel.setText("PRE", juce::dontSendNotification);
    postLabel.setText("POST", juce::dontSendNotification);
    preLabel.setFont(console::stripFont(9.5f, juce::Font::bold));
    postLabel.setFont(console::stripFont(9.5f, juce::Font::bold));
    preLabel.setColour(juce::Label::textColourId, console::textDim);
    postLabel.setColour(juce::Label::textColourId, console::textDim);
    preLabel.setJustificationType(juce::Justification::centredLeft);
    postLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(preLabel);
    addAndMakeVisible(postLabel);

    panelMenuButton.setTooltip(TRANS("Channel presets & insert chain"));
    panelMenuButton.setTitle(TRANS("Channel presets & insert chain"));
    panelMenuButton.onClick = [this] { openInsertWindow(); };
    addAndMakeVisible(panelMenuButton);

    preAddButton.setTooltip(TRANS("Add insert plugin"));
    preAddButton.setTitle(TRANS("Add insert plugin"));
    preAddButton.onClick = [this] { preRack.openAddPicker(preAddButton); };
    addAndMakeVisible(preAddButton);
    postAddButton.setTooltip(TRANS("Add insert plugin"));
    postAddButton.setTitle(TRANS("Add insert plugin"));
    postAddButton.onClick = [this] { postRack.openAddPicker(postAddButton); };
    addAndMakeVisible(postAddButton);

    auto preTarget = processor.getMasterPreInsert();
    auto postTarget = processor.getMasterPostInsert();
    preRack.onOpenPanel = [this] { openInsertWindow(); };
    postRack.onOpenPanel = [this] { openInsertWindow(); };
    preRack.onStateChanged = [this](int occupied, bool) {
        preAddButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        processor.notifyMasterInsertStateChanged();
    };
    postRack.onStateChanged = [this](int occupied, bool) {
        postAddButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        processor.notifyMasterInsertStateChanged();
    };
    preRack.onPluginEditorClosed = [this] { processor.notifyPluginStateChanged(); };
    postRack.onPluginEditorClosed = [this] { processor.notifyPluginStateChanged(); };
    detail::wireInsertRackUndo(preRack, processor, preTarget, [safe = juce::Component::SafePointer<MasterStrip>(this)] {
        if (safe) {
            safe->processor.notifyMasterInsertStateChanged();
            safe->preRack.refresh(safe->processor.getSampleRate());
            safe->updateRackHeaderLabels();
            safe->updateFxLatencyBadge();
        }
    });
    detail::wireInsertRackUndo(postRack, processor, postTarget,
                               [safe = juce::Component::SafePointer<MasterStrip>(this)] {
                                   if (safe) {
                                       safe->processor.notifyMasterInsertStateChanged();
                                       safe->postRack.refresh(safe->processor.getSampleRate());
                                       safe->updateRackHeaderLabels();
                                       safe->updateFxLatencyBadge();
                                   }
                               });
    addAndMakeVisible(preRack);
    addAndMakeVisible(postRack);

    limiterPower.setTooltip(TRANS("Enable Soft Limiter"));
    limiterPower.setClickingTogglesState(false);
    limiterPower.onClick = [this] {
        const bool newState = !processor.isMasterLimiterEnabled();
        detail::performOwnedValueChange(
            this, processor, TRANS("Soft Limiter"), !newState, newState,
            [](SonobusAudioProcessor& proc, bool v) { proc.setMasterLimiterEnabled(v); },
            [](MasterStrip& strip, bool v) {
                if (strip.limiterPower.getToggleState() != v)
                    strip.limiterPower.setToggleState(v, juce::dontSendNotification);
                strip.updateLimiterSummary();
                strip.repaint();
            });
    };
    addAndMakeVisible(limiterPower);

    limiterSummary.setButtonText("-1.0 / -0.2 dB");
    limiterSummary.setTooltip(TRANS("Limiter Threshold / Ceiling"));
    limiterSummary.onClick = [this] { openLimiterPanel(); };
    addAndMakeVisible(limiterSummary);

    targetButton.setButtonText(TRANS("Stream"));
    targetButton.setTooltip(TRANS("Master Insert Target"));
    targetButton.onClick = [this] {
        const bool newStream = targetButton.getToggleState();
        if (newStream == (processor.getMasterInsertTarget() == SonobusAudioProcessor::MasterInsertTarget::StreamMix)) {
            syncMasterControls();
            return;
        }
        detail::performOwnedValueChange(
            this, processor, TRANS("Master Insert Target"), !newStream, newStream,
            [](SonobusAudioProcessor& proc, bool stream) {
                proc.setMasterInsertTarget(stream ? SonobusAudioProcessor::MasterInsertTarget::StreamMix
                                                  : SonobusAudioProcessor::MasterInsertTarget::LocalOutput);
            },
            [](MasterStrip& strip, bool) { strip.syncMasterControls(); });
    };
    addAndMakeVisible(targetButton);

    monButton.setButtonText("MON");
    monButton.setTooltip(TRANS("Monitor Stream Master"));
    monButton.onClick = [this] {
        const bool newState = monButton.getToggleState();
        detail::performOwnedValueChange(
            this, processor, TRANS("Monitor Stream Master"), !newState, newState,
            [](SonobusAudioProcessor& proc, bool v) { proc.setMasterMonitorStreamMixEnabled(v); },
            [](MasterStrip& strip, bool) { strip.syncMasterControls(); });
    };
    addAndMakeVisible(monButton);

    mute.setButtonText("M");
    mute.setIcon(StudioButton::Icon::mute);
    mute.setTooltip(TRANS("Main Receive Mute"));
    muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramMainRecvMute, mute);
    mute.onClick = [this] { processor.getUndoManager().beginNewTransaction(TRANS("Main Receive Mute")); };
    addAndMakeVisible(mute);

    cueButton.setButtonText("CUE");
    cueButton.setClickingTogglesState(true);
    cueButton.setToggleState(processor.isCueMixModeEnabled(), juce::dontSendNotification);
    cueButton.setTooltip(TRANS("Headphone Cue Trim (local monitor only, does not affect OBS stream)"));
    cueButton.onClick = [this] {
        processor.setCueMixModeEnabled(cueButton.getToggleState());
        const int nextWidth = getEffectiveWidth();
        const bool widthChanged = (stripWidth != nextWidth);
        stripWidth = nextWidth;
        if (widthChanged && onWidthChanged) {
            lastMonVisible = processor.isMasterMonitorStreamMixEnabled();
            lastCueLayoutActive = lastMonVisible && cueButton.getToggleState();
            onWidthChanged();
        } else {
            layoutContent();
            repaint();
        }
    };
    addChildComponent(cueButton);

    const float initialCueDb = roomvca::gainToDb(processor.getCueMasterOffsetGain());
    cueDbPlate.setText(CueVerticalMeterFader::formatPlateText(initialCueDb));
    cueDbPlate.setTooltip(TRANS("Headphone Cue Trim (local monitor only, does not affect OBS stream)"));
    cueDbPlate.onDoubleClick = [this] {
        processor.setCueMasterOffsetGain(1.0f);
        cueMeterFader.setDb(0.0f);
        cueDbPlate.setText(CueVerticalMeterFader::formatPlateText(0.0f));
    };
    addChildComponent(cueDbPlate);

    cueMeterFader.setDb(initialCueDb);
    cueMeterFader.setTooltip(TRANS("Headphone Cue Trim (local monitor only, does not affect OBS stream)"));
    cueMeterFader.onDbChange = [this](float db) {
        processor.setCueMasterOffsetGain(roomvca::dbToGain(db));
        cueDbPlate.setText(CueVerticalMeterFader::formatPlateText(db));
    };
    addChildComponent(cueMeterFader);

    panBar.setEnabled(false);
    fader.setRange(0.0, 2.0);
    fader.setSkewFactor(0.4);
    fader.setDoubleClickReturnValue(true, 1.0);
    fader.setTitle(TRANS("Output Level"));
    fader.onDragStart = [this] { processor.getUndoManager().beginNewTransaction(TRANS("Output Level")); };
    fader.onValueChange = [this] {
        dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
    };
    wetAttach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        p.getValueTreeState(), SonobusAudioProcessor::paramWet, fader);
    panPlate.setText("ST");
    meter.setMeterSource(&processor.getOutputMeterSource(), 2);
    meter.setShowGainReduction(true);
    meter.onResetClip = [this] { processor.resetMasterClipLatched(); };
    lufsPlate.onResetLufs = [this] { processor.resetOutputLoudness(); };
    setChannelMode(2);
    refresh();
}

MasterStrip::~MasterStrip()
{
    insertWindow.reset();
}

int MasterStrip::getEffectiveWidth() const noexcept
{
    const bool cueOn = processor.isMasterMonitorStreamMixEnabled() && processor.isCueMixModeEnabled();
    return cueOn ? (width + cueExtraWidth) : width;
}

void MasterStrip::layoutContent()
{
    insertHeaderLabel.setBounds(insertHeaderRect.getX() + 8, insertHeaderRect.getY(),
                                juce::jmax(0, insertHeaderRect.getWidth() - 36), bands::insertHeader);
    panelMenuButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);

    // Full-width DAW racks: flush edge-to-edge with the insert header.
    auto well = insertWellRect.withTrimmedTop(2);
    const int sectionHeight = juce::jmax(24, (well.getHeight() - 2) / 2);
    auto preSection = well.removeFromTop(sectionHeight);
    well.removeFromTop(2);
    auto postSection = well;
    if (preSection.getHeight() > 24) {
        auto preHeader = preSection.removeFromTop(24);
        preLabel.setBounds(preHeader.removeFromLeft(juce::jmax(0, preHeader.getWidth() - 24)).reduced(4, 0));
        preAddButton.setBounds(preHeader.removeFromRight(24));
        preRack.setBounds(preSection);
    } else {
        preLabel.setBounds(0, 0, 0, 0);
        preAddButton.setBounds(0, 0, 0, 0);
        preRack.setBounds(preSection);
    }
    if (postSection.getHeight() > 24) {
        auto postHeader = postSection.removeFromTop(24);
        postLabel.setBounds(postHeader.removeFromLeft(juce::jmax(0, postHeader.getWidth() - 24)).reduced(4, 0));
        postAddButton.setBounds(postHeader.removeFromRight(24));
        postRack.setBounds(postSection);
    } else {
        postLabel.setBounds(0, 0, 0, 0);
        postAddButton.setBounds(0, 0, 0, 0);
        postRack.setBounds(postSection);
    }

    sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 4, sendsHeaderRect.getY(),
                               juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
    limiterPower.setBounds(sendsHeaderRect.getRight() - 27, sendsHeaderRect.getCentreY() - 12, 24, 24);

    auto sw = sendsWellRect.reduced(4, 4);
    limiterSummary.setBounds(sw.removeFromTop(24));
    sw.removeFromTop(4);
    auto row2 = sw.removeFromTop(24);
    const int half = juce::jmax(0, (row2.getWidth() - 4) / 2);
    targetButton.setBounds(row2.removeFromLeft(half));
    row2.removeFromLeft(4);
    monButton.setBounds(row2);

    auto buttonsArea = buttonsRect.reduced(4, 3);
    mute.setBounds(buttonsArea.removeFromLeft(30));
    buttonsArea.removeFromLeft(4);
    cueButton.setBounds(buttonsArea);

    const bool monOn = processor.isMasterMonitorStreamMixEnabled();
    const bool cueOn = monOn && processor.isCueMixModeEnabled();
    lastMonVisible = monOn;
    lastCueLayoutActive = cueOn;
    cueButton.setVisible(monOn);
    cueDbPlate.setVisible(cueOn);
    cueMeterFader.setVisible(cueOn);

    // Layout pan plates + faderRect cleanly for Cue OFF (default StripBase) vs Cue ON (dual-column).
    auto panArea = panRect.reduced(4, 0);
    panArea.removeFromTop(15 + 2 + 17 + 2);
    auto plates = panArea.removeFromTop(20);

    auto faderArea = faderRect.reduced(4, 4);
    const int lufsH =
        meter.isVisible() ? (faderArea.getHeight() >= 120 ? 34 : (faderArea.getHeight() >= 80 ? 24 : 0)) : 0;
    if (lufsH > 0) {
        lufsPlate.setVisible(true);
        lufsPlate.setBounds(faderArea.removeFromBottom(lufsH));
        faderArea.removeFromBottom(4);
    } else {
        lufsPlate.setVisible(false);
    }

    if (!cueOn) {
        dbPlate.setBounds(plates.removeFromLeft(plates.getWidth() / 2).reduced(1, 0));
        panPlate.setBounds(plates.reduced(1, 0));
        auto meterArea = faderArea.removeFromRight(56);
        meter.setBounds(meterArea.reduced(0, 2));
        faderArea.removeFromRight(2);
        fader.setBounds(faderArea);
    } else {
        // Keep panRect balanced by letting panPlate span the full plates row.
        panPlate.setBounds(plates.reduced(1, 0));

        // Match standard PeakMeter bar column width (StripBase 56px total - 34px scale gutter = 22px).
        constexpr int kPeakMeterTotalWidth = 56;
        constexpr int kPeakMeterBarWidth = 22;
        constexpr int colGap = 4;
        constexpr int cueColW = 36;
        auto rightCol = faderArea.removeFromRight(cueColW);
        faderArea.removeFromRight(colGap);
        auto leftCol = faderArea;

        constexpr int plateH = 18;
        constexpr int plateGap = 3;
        dbPlate.setBounds(leftCol.removeFromTop(plateH));
        leftCol.removeFromTop(plateGap);
        auto meterArea = leftCol.removeFromRight(juce::jmin(kPeakMeterTotalWidth, leftCol.getWidth()));
        leftCol.removeFromRight(2);
        meter.setBounds(meterArea.reduced(0, 2));
        fader.setBounds(leftCol);

        cueDbPlate.setBounds(rightCol.removeFromTop(plateH));
        rightCol.removeFromTop(plateGap);
        auto cueMeterArea = rightCol.reduced(0, 2);
        cueMeterFader.setBounds(cueMeterArea.withSizeKeepingCentre(
            juce::jmin(kPeakMeterBarWidth, cueMeterArea.getWidth()), cueMeterArea.getHeight()));
    }
}

void MasterStrip::paintOverChildren(juce::Graphics& g)
{
    juce::ignoreUnused(g);
}

void MasterStrip::refreshLocalizedText()
{
    StripBase::refreshLocalizedText();
    insertHeaderLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
    sendsHeaderLabel.setText(TRANS("Soft Limiter"), juce::dontSendNotification);
    routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
    footerName = TRANS("Master");
    preLabel.setText("PRE", juce::dontSendNotification);
    postLabel.setText("POST", juce::dontSendNotification);
    panelMenuButton.setTooltip(TRANS("Channel presets & insert chain"));
    panelMenuButton.setTitle(TRANS("Channel presets & insert chain"));
    preAddButton.setTooltip(TRANS("Add insert plugin"));
    postAddButton.setTooltip(TRANS("Add insert plugin"));
    limiterPower.setTooltip(TRANS("Enable Soft Limiter"));
    limiterSummary.setTooltip(TRANS("Limiter Threshold / Ceiling"));
    targetButton.setTooltip(TRANS("Master Insert Target"));
    monButton.setTooltip(TRANS("Monitor Stream Master"));
    mute.setTooltip(TRANS("Main Receive Mute"));
    const auto cueTip = TRANS("Headphone Cue Trim (local monitor only, does not affect OBS stream)");
    cueButton.setTooltip(cueTip);
    cueDbPlate.setTooltip(cueTip);
    cueMeterFader.setTooltip(cueTip);
    fader.setTitle(TRANS("Output Level"));
    preRack.refreshLocalizedText();
    postRack.refreshLocalizedText();
    syncMasterControls();
    updateRackHeaderLabels();
    if (insertWindow) {
        insertWindow->setName(TRANS("Master") + " - " + TRANS("Inserts"));
        if (auto* view = dynamic_cast<roompeerreceive::View*>(insertWindow->getContentComponent()))
            view->refreshLocalizedText();
    }
    repaint();
}

void MasterStrip::updateLimiterSummary()
{
    const float t = processor.getMasterLimiterThresholdDb();
    const float c = processor.getMasterLimiterCeilingDb();
    limiterSummary.setButtonText(juce::String(t, 1) + " / " + juce::String(c, 1) + " dB");
}

void MasterStrip::syncMasterControls()
{
    const bool enabled = processor.isMasterLimiterEnabled();
    if (limiterPower.getToggleState() != enabled)
        limiterPower.setToggleState(enabled, juce::dontSendNotification);
    updateLimiterSummary();
    const bool stream = processor.getMasterInsertTarget() == SonobusAudioProcessor::MasterInsertTarget::StreamMix;
    if (targetButton.getToggleState() != stream)
        targetButton.setToggleState(stream, juce::dontSendNotification);
    const auto targetText = stream ? TRANS("Stream") : TRANS("Local");
    if (targetButton.getButtonText() != targetText)
        targetButton.setButtonText(targetText);
    monButton.setEnabled(stream);
    const bool mon = processor.isMasterMonitorStreamMixEnabled();
    if (monButton.getToggleState() != mon)
        monButton.setToggleState(mon, juce::dontSendNotification);
    const bool cueMode = processor.isCueMixModeEnabled();
    if (cueButton.getToggleState() != cueMode)
        cueButton.setToggleState(cueMode, juce::dontSendNotification);
    if (!cueMeterFader.isDragging()) {
        const float cueDb = roomvca::gainToDb(processor.getCueMasterOffsetGain());
        cueMeterFader.setDb(cueDb);
        cueDbPlate.setText(CueVerticalMeterFader::formatPlateText(cueDb));
    }
    const bool cueActive = mon && cueMode;
    const int nextWidth = cueActive ? (width + cueExtraWidth) : width;
    const bool widthChanged = (stripWidth != nextWidth);
    stripWidth = nextWidth;
    if (widthChanged && onWidthChanged) {
        lastMonVisible = mon;
        lastCueLayoutActive = cueActive;
        onWidthChanged();
    } else if (mon != lastMonVisible || cueActive != lastCueLayoutActive) {
        layoutContent();
        repaint();
    }
}

void MasterStrip::updateRackHeaderLabels()
{
    auto apply = [](juce::Label& label, const juce::String& base, const detail::LatencyBadgeInfo& info) {
        if (!info.warn && !info.high) {
            label.setText(base, juce::dontSendNotification);
            label.setColour(juce::Label::textColourId, console::textDim);
            label.setTooltip(base);
            return;
        }
        const double ms = (double)info.samples * 1000.0 / info.sampleRate;
        label.setText(base + " " + juce::String(ms, 1) + "ms", juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, info.high ? console::latencyHigh : console::latencyWarn);
        label.setTooltip(TRANS("Latency") + ": " + juce::String(ms, 2) + " ms (" + juce::String(info.samples) + " " +
                         TRANS("samples") + ")");
    };
    const auto preInfo = detail::latencyBadgeFor(preRack.getMaxActiveLatencySamples(), preRack.getLastSampleRate());
    const auto postInfo = detail::latencyBadgeFor(postRack.getMaxActiveLatencySamples(), postRack.getLastSampleRate());
    apply(preLabel, "PRE", preInfo);
    apply(postLabel, "POST", postInfo);
}

void MasterStrip::updateFxLatencyBadge() {}

void MasterStrip::openLimiterPanel()
{
    auto panel = std::make_unique<MasterLimiterPanel>(processor);
    juce::Component::SafePointer<MasterStrip> safe(this);
    panel->onChanged = [safe] {
        if (safe) {
            safe->updateLimiterSummary();
            safe->repaint();
        }
    };
    juce::CallOutBox::launchAsynchronously(std::move(panel), limiterSummary.getScreenBounds(), nullptr);
}

void MasterStrip::openInsertWindow()
{
    if (openInsertsFn) {
        openInsertsFn(processor.getMasterInsert(), TRANS("Master"));
        return;
    }
    if (!insertWindow) {
        insertWindow = std::make_unique<roompeerreceive::Window>(TRANS("Master") + " - " + TRANS("Inserts"));
        insertWindow->setContentOwned(new roompeerreceive::View(processor.getMasterInsert(), TRANS("Master"),
                                                                roompeerreceive::View::masterScopeKey()),
                                      true);
        insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
    }
    insertWindow->setVisible(true);
    insertWindow->toFront(true);
}

void MasterStrip::pollMeterState(double nowSec)
{
    meter.setGainReductionDb(processor.getMasterGainReductionDb());
    meter.setClipLatched(processor.getMasterClipLatched());
    if (cueMeterFader.isVisible()) {
        auto& outSrc = processor.getOutputMeterSource();
        const float cueGain = processor.getCueMasterOffsetGain();
        const float peakL = outSrc.getNumChannels() > 0 ? outSrc.getRecentPeak(0) * cueGain : 0.0f;
        const float peakR = outSrc.getNumChannels() > 1 ? outSrc.getRecentPeak(1) * cueGain : peakL;
        cueMeterFader.pushStereoLevels(peakL, peakR, nowSec);
    }
}

void MasterStrip::refresh()
{
    ++refreshCount;
    lufsPlate.setIntegratedLufs(processor.getOutputIntegratedLufs());
    const double sr = processor.getSampleRate();
    preRack.refresh(sr);
    postRack.refresh(sr);
    const float gr = processor.getMasterGainReductionDb();
    const bool clip = processor.getMasterClipLatched();
    meter.setGainReductionDb(gr);
    meter.setClipLatched(clip);
    if (clip) {
        panPlate.setText("OVER");
        panPlate.setTooltip(juce::String(processor.getMasterPrePeakDb(), 1) + " dB");
    } else if (gr > 0.1f) {
        panPlate.setText(juce::String(-gr, 1) + " GR");
        panPlate.setTooltip(TRANS("Gain Reduction"));
    } else {
        panPlate.setText("ST");
        panPlate.setTooltip({});
    }
    syncMasterControls();
    updateRackHeaderLabels();
    updateFxLatencyBadge();
}

InputBayResizer::InputBayResizer()
{
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    setCollapsed(false);
}

void InputBayResizer::setCollapsed(bool c)
{
    collapsed = c;
    const auto tip = collapsed ? TRANS("Expand Input Meters") : TRANS("Resize or collapse Input Meters");
    setTooltip(tip);
    setTitle(tip);
    setMouseCursor(collapsed ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::LeftRightResizeCursor);
    repaint();
}

bool InputBayResizer::isCollapsed() const
{
    return collapsed;
}

void InputBayResizer::mouseEnter(const juce::MouseEvent&)
{
    hovered = true;
    repaint();
}

void InputBayResizer::mouseExit(const juce::MouseEvent&)
{
    hovered = false;
    repaint();
}

void InputBayResizer::mouseDown(const juce::MouseEvent&)
{
    dragged = false;
    if (onDragStart)
        onDragStart();
}

void InputBayResizer::mouseDrag(const juce::MouseEvent& e)
{
    if (std::abs(e.getDistanceFromDragStartX()) >= 4)
        dragged = true;
    if (onDragDelta)
        onDragDelta(e.getDistanceFromDragStartX());
}

void InputBayResizer::mouseUp(const juce::MouseEvent&)
{
    if (!dragged && collapsed && onClickToggle)
        onClickToggle();
}

void InputBayResizer::mouseDoubleClick(const juce::MouseEvent&)
{
    if (onReset)
        onReset();
}

bool InputBayResizer::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::leftKey) {
        if (onStep)
            onStep(-1);
        return true;
    }
    if (key == juce::KeyPress::rightKey) {
        if (onStep)
            onStep(1);
        return true;
    }
    if (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
        if (onClickToggle)
            onClickToggle();
        return true;
    }
    return false;
}

void InputBayResizer::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const float cx = bounds.getCentreX();
    const bool keyboardFocused = roomstyle::shouldDrawFocusRing(*this);
    if (collapsed) {
        g.fillAll(hovered ? console::sectionHeader.brighter(0.12f) : console::sectionHeader);
        g.setColour(console::border);
        g.fillRect(getWidth() - 1, 0, 1, getHeight());
        const auto col = (hovered || keyboardFocused) ? console::blue : console::textBright;
        // right-pointing chevron near the top
        const float chevronY = juce::jmax(14.0f, bounds.getHeight() * 0.28f);
        const float s = 3.0f;
        juce::Path chevron;
        chevron.startNewSubPath(cx - s, chevronY - s);
        chevron.lineTo(cx + s * 0.6f, chevronY);
        chevron.lineTo(cx - s, chevronY + s);
        g.setColour(col);
        g.strokePath(chevron, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        // subtle vertical grip dots
        g.setColour(col.withAlpha(hovered || keyboardFocused ? 0.85f : 0.5f));
        const float dotsY = bounds.getHeight() * 0.60f;
        for (int i = -1; i <= 1; ++i)
            g.fillEllipse(cx - 1.2f, dotsY + i * 6.0f - 1.2f, 2.4f, 2.4f);
        if (keyboardFocused) {
            g.setColour(console::blue);
            g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
        }
        return;
    }
    g.fillAll(console::bg);
    const auto col = (hovered || keyboardFocused) ? console::blue : console::textFaint;
    g.setColour(col.withAlpha(0.65f));
    g.fillRect(cx - 0.5f, 6.0f, 1.0f, bounds.getHeight() - 12.0f);
    g.setColour(col);
    for (int i = -1; i <= 1; ++i)
        g.fillEllipse(cx - 1.5f, bounds.getCentreY() + i * 6.0f - 1.5f, 3.0f, 3.0f);
    if (keyboardFocused) {
        g.setColour(console::blue);
        g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
    }
}

HorizontalInsertDivider::HorizontalInsertDivider()
{
    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(false);
    setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    setTitle(TRANS("Resize Inserts Height"));
    setTooltip(TRANS("Resize Inserts Height"));
}

void HorizontalInsertDivider::mouseEnter(const juce::MouseEvent&)
{
    hovered = true;
    repaint();
}

void HorizontalInsertDivider::mouseExit(const juce::MouseEvent&)
{
    hovered = false;
    repaint();
}

void HorizontalInsertDivider::mouseDown(const juce::MouseEvent&)
{
    if (onDragStart)
        onDragStart();
}

void HorizontalInsertDivider::mouseDrag(const juce::MouseEvent& e)
{
    if (onDragDelta)
        onDragDelta(e.getDistanceFromDragStartY());
}

void HorizontalInsertDivider::mouseDoubleClick(const juce::MouseEvent&)
{
    if (onReset)
        onReset();
}

bool HorizontalInsertDivider::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::upKey) {
        if (onStep)
            onStep(-1);
        return true;
    }
    if (key == juce::KeyPress::downKey) {
        if (onStep)
            onStep(1);
        return true;
    }
    return false;
}

void HorizontalInsertDivider::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colours::transparentBlack);
    const auto bounds = getLocalBounds().toFloat();
    const float cy = bounds.getCentreY();
    const bool keyboardFocused = roomstyle::shouldDrawFocusRing(*this);
    const bool active = hovered || keyboardFocused;
    const auto col = active ? console::blue : console::textFaint;
    g.setColour(col.withAlpha(active ? 0.85f : 0.4f));
    g.fillRect(8.0f, cy - 0.5f, bounds.getWidth() - 16.0f, 1.0f);
    g.setColour(col);
    const float cx = bounds.getCentreX();
    for (int i = -1; i <= 1; ++i)
        g.fillEllipse(cx + i * 6.0f - 1.5f, cy - 1.5f, 3.0f, 3.0f);
    if (keyboardFocused) {
        g.setColour(console::blue);
        g.drawRect(getLocalBounds().toFloat().reduced(1.0f), 2.0f);
    }
}

View::View(SonobusAudioProcessor& p, std::function<void()> openSharedReverbFn,
           std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn,
           std::function<juce::StringArray()> getInputChannelNamesFnIn)
    : processor(p), openInsertsFn(std::move(openInsertsFnIn)),
      getInputChannelNamesFn(std::move(getInputChannelNamesFnIn))
{
    setLookAndFeel(&lookAndFeel);
    setWantsKeyboardFocus(true);
    empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
    empty.setFont(console::stripFont(13.0f));
    empty.setColour(juce::Label::textColourId, console::textFaint);
    empty.setJustificationType(juce::Justification::centred);
    // the empty-state label belongs to the View (not the scrollable desk)
    // so it stays centred over the peer bay at any desk size
    addAndMakeVisible(empty);
    empty.setVisible(false);

    inputsStrip = std::make_unique<LocalInputsStrip>(processor, getInputChannelNamesFn);
    inputsStrip->onCollapsedChanged = [this](bool) { resized(); };
    addChildComponent(*inputsStrip);
    inputsStrip->setVisible(false);

    addChildComponent(inputBayResizer);
    inputBayResizer.onClickToggle = [this] {
        if (!inputsStrip)
            return;
        const bool next = !inputsStrip->isCollapsed();
        processor.setMixerInputBayCollapsed(next);
        inputsStrip->setCollapsed(next, true);
    };
    inputBayResizer.onDragStart = [this] {
        inputResizeStartCollapsed = inputsStrip && inputsStrip->isCollapsed();
        inputResizeStartWidth = inputResizeStartCollapsed
                                    ? 0
                                    : (inputsStrip && inputsStrip->getWidth() > 0 ? inputsStrip->getWidth()
                                                                                  : processor.getMixerInputBayWidth());
    };
    inputBayResizer.onDragDelta = [this](int dx) {
        if (!inputsStrip)
            return;
        const int targetW = inputResizeStartWidth + dx;
        if (targetW < 44) {
            if (!inputsStrip->isCollapsed()) {
                processor.setMixerInputBayCollapsed(true);
                inputsStrip->setCollapsed(true, true);
            }
        } else {
            if (inputsStrip->isCollapsed()) {
                processor.setMixerInputBayCollapsed(false);
                inputsStrip->setCollapsed(false, false);
            }
            const int w = juce::jlimit(68, juce::jmax(68, maxInputBayWidth()), targetW);
            processor.setMixerInputBayWidth(w);
            resized();
        }
    };
    inputBayResizer.onStep = [this](int dir) {
        if (!inputsStrip)
            return;
        if (inputsStrip->isCollapsed()) {
            if (dir > 0) {
                processor.setMixerInputBayCollapsed(false);
                inputsStrip->setCollapsed(false, true);
            }
            return;
        }
        if (processor.getMixerInputBayWidth() + dir * 12 < 52) {
            processor.setMixerInputBayCollapsed(true);
            inputsStrip->setCollapsed(true, true);
            return;
        }
        const int maxW = maxInputBayWidth();
        const int w = juce::jlimit(68, juce::jmax(68, maxW), processor.getMixerInputBayWidth() + dir * 12);
        processor.setMixerInputBayWidth(w);
        resized();
    };
    inputBayResizer.onReset = [this] {
        processor.setMixerInputBayWidth(inputsStrip ? inputsStrip->getPreferredWidth() : defaultInputBayWidth);
        resized();
    };

    viewport.setViewedComponent(&desk, false);
    viewport.setScrollBarsShown(false, true, false, false);
    viewport.setScrollBarThickness(10);
    addAndMakeVisible(viewport);
    selfStrip = std::make_unique<SelfStreamStrip>(processor, openInsertsFn);
    desk.addAndMakeVisible(*selfStrip);
    metStrip = std::make_unique<MetronomeStrip>(processor);
    backingTrackStrip = std::make_unique<BackingTrackStrip>(processor);
    reverbStrip = std::make_unique<SharedReverbStrip>(processor, std::move(openSharedReverbFn));
    aux2Strip = std::make_unique<SharedAux2Strip>(processor, openInsertsFn);
    masterStrip = std::make_unique<MasterStrip>(processor, openInsertsFn);
    masterStrip->onWidthChanged = [this] {
        resized();
        repaint();
    };
    for (auto* strip : {(StripBase*)metStrip.get(), (StripBase*)backingTrackStrip.get(), (StripBase*)reverbStrip.get(),
                        (StripBase*)aux2Strip.get(), (StripBase*)masterStrip.get()})
        busBay.addAndMakeVisible(*strip);
    applyModuleVisibility(true, false);
    addAndMakeVisible(busBay);

    addAndMakeVisible(insertDivider);
    insertDivider.onDragStart = [this] {
        dividerDragStartHeight = selfStrip ? selfStrip->getInsertWellHeight() : processor.getMixerInsertWellHeight();
    };
    insertDivider.onDragDelta = [this](int dy) { setInsertWellHeight(dividerDragStartHeight + dy); };
    insertDivider.onStep = [this](int dir) { setInsertWellHeight(currentInsertWellHeight() + dir * 12); };
    insertDivider.onReset = [this] { setInsertWellHeight(bands::insertWell); };

    liveSmoothButton.setButtonText(TRANS("Live Smooth"));
    liveSmoothButton.setTooltip(TRANS("Live Smooth glides fader changes to prevent accidental jumps"));
    liveSmoothButton.setToggleState(processor.isMixerLiveSmoothEnabled(), juce::dontSendNotification);
    liveSmoothButton.onClick = [this] {
        processor.setMixerLiveSmoothEnabled(liveSmoothButton.getToggleState());
        applyLiveSmoothSettings();
    };
    addAndMakeVisible(liveSmoothButton);

    smoothDurationBox.setTitle(TRANS("Smooth Time"));
    smoothDurationBox.setTooltip(TRANS("Smooth Time"));
    smoothDurationBox.addItem("0.5s", 1);
    smoothDurationBox.addItem("1.5s", 2);
    smoothDurationBox.addItem("3.0s", 3);
    smoothDurationBox.onChange = [this] {
        const int id = smoothDurationBox.getSelectedId();
        const int ms = id == 1 ? 500 : id == 3 ? 3000 : 1500;
        processor.setMixerLiveSmoothDurationMs(ms);
        applyLiveSmoothSettings();
    };
    addAndMakeVisible(smoothDurationBox);

    undoButton.setTitle(TRANS("Undo"));
    undoButton.setTooltip(TRANS("Undo"));
    undoButton.onClick = [this] {
        processor.getUndoManager().undo();
        syncAllStrips();
    };
    addAndMakeVisible(undoButton);
    redoButton.setTitle(TRANS("Redo"));
    redoButton.setTooltip(TRANS("Redo"));
    redoButton.onClick = [this] {
        processor.getUndoManager().redo();
        syncAllStrips();
    };
    addAndMakeVisible(redoButton);

    insertHeightDown.setTooltip(TRANS("Decrease Inserts Height"));
    insertHeightDown.setTitle(TRANS("Decrease Inserts Height"));
    insertHeightDown.onClick = [this] { setInsertWellHeight(currentInsertWellHeight() - 12); };
    addAndMakeVisible(insertHeightDown);
    insertHeightUp.setTooltip(TRANS("Increase Inserts Height"));
    insertHeightUp.setTitle(TRANS("Increase Inserts Height"));
    insertHeightUp.onClick = [this] { setInsertWellHeight(currentInsertWellHeight() + 12); };
    addAndMakeVisible(insertHeightUp);

    // P4-1: VCA Group Faders toggle
    vcaToggleButton.setButtonText("VCA");
    vcaToggleButton.setTooltip(TRANS("Show / Hide VCA group faders (A / B / C / D)"));
    vcaToggleButton.onClick = [this] {
        vcaBayVisible = vcaToggleButton.getToggleState();
        vcaBay.setVisible(vcaBayVisible);
        resized();
    };
    addAndMakeVisible(vcaToggleButton);

    // P3-1: Member Mix Ratio Snapshots menu button
    snapshotsButton.setButtonText(TRANS("Snaps"));
    snapshotsButton.setTitle(TRANS("Mix Snapshots"));
    snapshotsButton.setTooltip(TRANS("Save or recall member mix ratio snapshots"));
    snapshotsButton.setClickingTogglesState(false);
    snapshotsButton.onClick = [this] { showMixSnapshotsMenu(); };
    addAndMakeVisible(snapshotsButton);

    recButton.setButtonText(TRANS("REC"));
    recButton.setTitle(TRANS("Record"));
    recButton.setTooltip(TRANS("Start one-click multitrack recording"));
    recButton.onClick = [this] { handleRecordButtonClick(); };
    addAndMakeVisible(recButton);

    recFolderButton.setTitle(TRANS("Open Recording Folder"));
    recFolderButton.setTooltip(TRANS("Open recording folder"));
    recFolderButton.onClick = [this] { handleRecordFolderClick(); };
    addAndMakeVisible(recFolderButton);

    recSettingsButton.setTitle(TRANS("Recording Settings"));
    recSettingsButton.setTooltip(TRANS("Multitrack recording settings"));
    recSettingsButton.onClick = [this] { openRecordingSettingsPanel(); };
    addAndMakeVisible(recSettingsButton);

    for (int g = 0; g < roomvca::kNumGroups; ++g) {
        auto& vs = vcaStrips[(size_t)g];
        vs.groupIndex = g;
        const auto col = juce::Colour(roomvca::groupColorArgb(g));
        vs.title.setText(roomvca::kGroupMetas[(size_t)g].label, juce::dontSendNotification);
        vs.title.setFont(console::stripFont(10.0f, juce::Font::bold));
        vs.title.setJustificationType(juce::Justification::centred);
        vs.title.setColour(juce::Label::backgroundColourId, col.withAlpha(0.28f));
        vs.title.setColour(juce::Label::textColourId, col.brighter(0.35f));
        vcaBay.addAndMakeVisible(vs.title);

        vs.mute.setButtonText("M");
        vs.mute.setTooltip(TRANS("Mute VCA group"));
        vs.mute.onClick = [this, g] { processor.setVcaGroupMuted(g, vcaStrips[(size_t)g].mute.getToggleState()); };
        vcaBay.addAndMakeVisible(vs.mute);

        vs.fader.setRange(0.0, 2.0, 0.001);
        vs.fader.setSkewFactorFromMidPoint(0.75);
        vs.fader.setDoubleClickReturnValue(true, 1.0);
        vs.fader.setValue(processor.getVcaGroupGain(g), juce::dontSendNotification);
        vs.fader.onValueChange = [this, g] {
            const float val = (float)vcaStrips[(size_t)g].fader.getValue();
            processor.setVcaGroupGain(g, val);
            vcaStrips[(size_t)g].dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(val), 1));
        };
        vcaBay.addAndMakeVisible(vs.fader);

        vs.dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(processor.getVcaGroupGain(g)), 1));
        vcaBay.addAndMakeVisible(vs.dbPlate);
    }
    vcaBay.setVisible(false);
    addChildComponent(vcaBay);

    applyInsertWellHeight(juce::jlimit(bands::insertWellMin, 420, processor.getMixerInsertWellHeight()));
    applyLiveSmoothSettings();
    refresh();
    // No fixed size is forced here: when embedded in a parent Component the
    // parent assigns the bounds and resized() lays everything out inside them.
    if (getWidth() == 0 || getHeight() == 0)
        setSize(820, 610);
    rebuildAncestorListeners();
    updatePollingState();
}

View::~View()
{
    stopPollingTimers();
    detachAncestorListeners();
    // peer strip insert windows close with their owning strips
    strips.clear();
    setLookAndFeel(nullptr);
}

void View::refreshLocalizedText()
{
    empty.setText(TRANS("Join a room to see participant strips."), juce::dontSendNotification);
    if (inputsStrip)
        inputsStrip->refreshLocalizedText();
    selfStrip->refreshLocalizedText();
    for (const auto& strip : strips)
        strip->refreshLocalizedText();
    for (auto* strip : {(StripBase*)metStrip.get(), (StripBase*)backingTrackStrip.get(), (StripBase*)reverbStrip.get(),
                        (StripBase*)aux2Strip.get(), (StripBase*)masterStrip.get()})
        strip->refreshLocalizedText();
    liveSmoothButton.setButtonText(TRANS("Live Smooth"));
    liveSmoothButton.setTooltip(TRANS("Live Smooth glides fader changes to prevent accidental jumps"));
    smoothDurationBox.setTitle(TRANS("Smooth Time"));
    smoothDurationBox.setTooltip(TRANS("Smooth Time"));
    undoButton.setTitle(TRANS("Undo"));
    redoButton.setTitle(TRANS("Redo"));
    insertHeightDown.setTooltip(TRANS("Decrease Inserts Height"));
    insertHeightDown.setTitle(TRANS("Decrease Inserts Height"));
    insertHeightUp.setTooltip(TRANS("Increase Inserts Height"));
    insertHeightUp.setTitle(TRANS("Increase Inserts Height"));
    insertDivider.setTooltip(TRANS("Resize Inserts Height"));
    insertDivider.setTitle(TRANS("Resize Inserts Height"));
    vcaToggleButton.setTooltip(TRANS("Show / Hide VCA group faders (A / B / C / D)"));
    snapshotsButton.setButtonText(TRANS("Snaps"));
    snapshotsButton.setTitle(TRANS("Mix Snapshots"));
    snapshotsButton.setTooltip(TRANS("Save or recall member mix ratio snapshots"));
    recButton.setButtonText(TRANS("REC"));
    recButton.setTitle(TRANS("Record"));
    recFolderButton.setTitle(TRANS("Open Recording Folder"));
    recSettingsButton.setTitle(TRANS("Recording Settings"));
    recSettingsButton.setTooltip(TRANS("Multitrack recording settings"));
    inputBayResizer.setCollapsed(inputsStrip && inputsStrip->isCollapsed());
    syncToolbarFromProcessor();
    repaint();
}

bool View::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) {
        if (!isAnyGhostGliding())
            return false;
        cancelAllGhostGlides();
        return true;
    }
    if (!key.getModifiers().isCommandDown() && !key.getModifiers().isCtrlDown() && !key.getModifiers().isAltDown() &&
        (key.getTextCharacter() == 't' || key.getTextCharacter() == 'T') &&
        dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) == nullptr) {
        if (processor.tapMetronomeTempo().has_value() && metStrip)
            metStrip->refresh();
        return true;
    }
    return false;
}

void View::paint(juce::Graphics& g)
{
    g.fillAll(console::bg);
    auto tb = getLocalBounds().removeFromTop(toolbarHeight);
    g.setColour(console::sectionHeader);
    g.fillRect(tb);
    g.setColour(console::border);
    g.fillRect(0, toolbarHeight - 1, getWidth(), 1);
    // 4px dark vertical divider between the peer bay and the bus bay
    g.setColour(console::border);
    g.fillRect(dividerX, toolbarHeight, 4, getHeight() - toolbarHeight);
    g.setColour(juce::Colour(0x0dffffff));
    g.fillRect(dividerX + 3, toolbarHeight, 1, getHeight() - toolbarHeight);
}

void View::resized()
{
    auto area = getLocalBounds();
    layoutToolbar(area.removeFromTop(toolbarHeight));

    const bool collapsed = inputsStrip && inputsStrip->isCollapsed();
    if (hasActiveInputs) {
        if (collapsed) {
            inputsStrip->setVisible(false);
            inputsStrip->setBounds(0, 0, 0, 0);
            inputBayResizer.setVisible(true);
            inputBayResizer.setCollapsed(true);
            inputBayResizer.setBounds(area.removeFromLeft(12));
        } else {
            inputsStrip->setVisible(true);
            const int effectiveW = juce::jmin(processor.getMixerInputBayWidth(), maxInputBayWidth());
            inputsStrip->setBounds(area.removeFromLeft(effectiveW));
            inputBayResizer.setVisible(true);
            inputBayResizer.setCollapsed(false);
            inputBayResizer.setBounds(area.removeFromLeft(6));
        }
    } else {
        inputsStrip->setVisible(false);
        inputBayResizer.setVisible(false);
    }

    auto busArea = area.removeFromRight(getBusBayWidth());
    if (vcaBayVisible) {
        constexpr int vcaBayWidth = 4 * 46 + 10;
        vcaBay.setBounds(area.removeFromRight(vcaBayWidth));
        layoutVcaBay();
    }
    dividerX = area.getRight() - 4;
    area.removeFromRight(4);
    viewport.setBounds(area);
    busBay.setBounds(busArea);
    // empty-state label centred over the peer bay
    empty.setBounds(area);
    layoutDesk();
    layoutBusBay();
    layoutInsertDivider();
}

void View::visibilityChanged()
{
    updatePollingState();
}

void View::parentHierarchyChanged()
{
    rebuildAncestorListeners();
    updatePollingState();
}

uint64_t View::getTotalPeakMeterTickCount() const noexcept
{
    uint64_t total = 0;
    if (selfStrip)
        total += selfStrip->meter.getTickCount();
    for (const auto& strip : strips)
        if (strip)
            total += strip->meter.getTickCount();
    if (metStrip)
        total += metStrip->meter.getTickCount();
    if (backingTrackStrip)
        total += backingTrackStrip->meter.getTickCount();
    if (reverbStrip)
        total += reverbStrip->meter.getTickCount();
    if (aux2Strip)
        total += aux2Strip->meter.getTickCount();
    if (masterStrip)
        total += masterStrip->meter.getTickCount();
    return total;
}

int View::getBusBayWidth() const noexcept
{
    const int masterW = masterStrip ? masterStrip->getEffectiveWidth() : MasterStrip::width;
    int width = 12;
    if (isModuleVisible(MixerModule::metronome))
        width += MetronomeStrip::width + 5;
    if (isModuleVisible(MixerModule::backing))
        width += BackingTrackStrip::width + 5;
    if (isModuleVisible(MixerModule::sharedReverb))
        width += SharedReverbStrip::width + 5;
    if (isModuleVisible(MixerModule::aux2))
        width += SharedAux2Strip::width + 5;
    return width + masterW;
}

bool View::isModuleVisible(MixerModule module) const noexcept
{
    switch (module) {
    case MixerModule::metronome:
        return processor.isMixerMetronomeModuleVisible();
    case MixerModule::backing:
        return processor.isMixerBackingModuleVisible();
    case MixerModule::sharedReverb:
        return processor.isMixerSharedReverbModuleVisible();
    case MixerModule::aux2:
        return processor.isMixerAux2ModuleVisible();
    }
    return false;
}

bool View::isModuleActive(MixerModule module) const
{
    switch (module) {
    case MixerModule::metronome:
        return processor.isMetronomeActiveForUser() || processor.hasRemoteMetronome();
    case MixerModule::backing:
        return processor.hasBackingTrack() || processor.isBackingTrackPlaying();
    case MixerModule::sharedReverb:
        return processor.isSharedReverbActive();
    case MixerModule::aux2: {
        if (processor.getSelfSharedAux2SendGain() > 0.0001f)
            return true;
        const auto rack = processor.getSharedAux2Insert();
        if (auto locked = rack.lock())
            return locked->hasAnySlot();
        return false;
    }
    }
    return false;
}

int View::getVisibleModuleCount() const noexcept
{
    int count = 0;
    for (const auto module :
         {MixerModule::metronome, MixerModule::backing, MixerModule::sharedReverb, MixerModule::aux2})
        if (isModuleVisible(module))
            ++count;
    return count;
}

void View::setModuleVisible(MixerModule module, bool visible)
{
    const bool wasVisible = isModuleVisible(module);
    switch (module) {
    case MixerModule::metronome:
        processor.setMixerMetronomeModuleVisible(visible);
        break;
    case MixerModule::backing:
        processor.setMixerBackingModuleVisible(visible);
        break;
    case MixerModule::sharedReverb:
        processor.setMixerSharedReverbModuleVisible(visible);
        break;
    case MixerModule::aux2:
        processor.setMixerAux2ModuleVisible(visible);
        break;
    }
    if (applyModuleVisibility() && wasVisible != visible)
        syncAllStrips();
}

bool View::applyModuleVisibility(bool force, bool triggerLayout)
{
    bool changed = false;
    auto apply = [this, force, &changed](MixerModule module, StripBase* strip) {
        if (!strip)
            return;
        const int index = module == MixerModule::metronome      ? 0
                          : module == MixerModule::backing      ? 1
                          : module == MixerModule::sharedReverb ? 2
                                                                : 3;
        const bool visible = isModuleVisible(module);
        if (!force && lastModuleVisible[index] == visible && strip->isVisible() == visible)
            return;
        if (strip->isVisible() != visible) {
            strip->setVisible(visible);
            if (!force)
                changed = true;
        }
        lastModuleVisible[index] = visible;
    };
    apply(MixerModule::metronome, metStrip.get());
    apply(MixerModule::backing, backingTrackStrip.get());
    apply(MixerModule::sharedReverb, reverbStrip.get());
    apply(MixerModule::aux2, aux2Strip.get());
    if (changed && triggerLayout)
        resized();
    return changed;
}

int View::maxInputBayWidth() const
{
    const int resizerW = (inputsStrip && !inputsStrip->isCollapsed()) ? 6 : 0;
    // collapsed input bay leaves the 12px drawer tab on the far left
    const int reserved = getBusBayWidth() + 4 + resizerW + (SelfStreamStrip::width + 16);
    return juce::jmin(280, juce::jmax(68, getWidth() - reserved));
}

bool View::isAnyGhostGliding() const
{
    auto gliding = [](const StripBase* strip) { return strip && strip->fader.isGhostGliding(); };
    if (gliding(selfStrip.get()))
        return true;
    for (const auto& strip : strips)
        if (gliding(strip.get()))
            return true;
    return gliding(metStrip.get()) || gliding(backingTrackStrip.get()) || gliding(reverbStrip.get()) ||
           gliding(aux2Strip.get()) || gliding(masterStrip.get());
}

void View::detachAncestorListeners()
{
    for (auto& ancestor : observedAncestors) {
        if (ancestor != nullptr)
            ancestor->removeComponentListener(&ancestorListener);
    }
    observedAncestors.clear();
}

void View::rebuildAncestorListeners()
{
    detachAncestorListeners();
    for (auto* parent = getParentComponent(); parent != nullptr; parent = parent->getParentComponent()) {
        parent->addComponentListener(&ancestorListener);
        observedAncestors.emplace_back(parent);
    }
}

void View::onObservedAncestorDeleted(juce::Component& component)
{
    component.removeComponentListener(&ancestorListener);
    observedAncestors.erase(std::remove_if(observedAncestors.begin(), observedAncestors.end(),
                                           [&component](const juce::Component::SafePointer<juce::Component>& ptr) {
                                               return ptr == nullptr || ptr.getComponent() == &component;
                                           }),
                            observedAncestors.end());
}

void View::updatePollingState()
{
    const bool showing = isShowing();
    if (showing == pollingActive)
        return;
    if (showing) {
        pollingActive = true;
        tickControls();
        tickMeters();
        if (pollingActive && isShowing()) {
            startTimer(kMeterTimerId, 1000 / kMeterTimerHz);
            startTimer(kControlTimerId, 1000 / kControlTimerHz);
        }
    } else {
        stopPollingTimers();
    }
}

void View::stopPollingTimers()
{
    stopTimer(kMeterTimerId);
    stopTimer(kControlTimerId);
    pollingActive = false;
    if (inputsStrip)
        inputsStrip->resetMeterTimestamp();
    if (selfStrip)
        selfStrip->meter.resetPendingPeaks();
    for (auto& strip : strips)
        if (strip)
            strip->meter.resetPendingPeaks();
    if (metStrip)
        metStrip->meter.resetPendingPeaks();
    if (reverbStrip)
        reverbStrip->meter.resetPendingPeaks();
    if (aux2Strip)
        aux2Strip->meter.resetPendingPeaks();
    if (masterStrip)
        masterStrip->meter.resetPendingPeaks();
}

void View::timerCallback(int timerID)
{
    if (!isShowing()) {
        stopPollingTimers();
        return;
    }
    if (timerID == kMeterTimerId)
        tickMeters();
    else if (timerID == kControlTimerId)
        tickControls();
}

void View::rebuildPeerStripLookup()
{
    peerStripLookup.clear();
    if (strips.empty())
        return;
    if (peerStripLookup.bucket_count() < strips.size())
        peerStripLookup.reserve(strips.size());
    for (const auto& strip : strips) {
        if (strip) {
            if (const auto* key = strip->getInsertKey())
                peerStripLookup.emplace(key, strip.get());
        }
    }
}

void View::tickMeters()
{
    ++pollingStats.meterTicks;
    const double nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
    if (inputsStrip && inputsStrip->isVisible())
        inputsStrip->tickMeters(nowSec);
    if (selfStrip) {
        selfStrip->pollPeak();
        selfStrip->meter.tick(nowSec);
        ++pollingStats.peakMeterTicks;
    }
    if (!strips.empty()) {
        size_t cursor = 0;
        processor.forEachMixerPeerPeak([this, &cursor](const std::weak_ptr<roompeerreceive::Insert>& insert,
                                                       float peakL, float peakR, int numChannels) {
            if (cursor < strips.size() && strips[cursor] && strips[cursor]->matchesInsert(insert)) {
                strips[cursor]->pushPeerPeak(peakL, peakR, numChannels);
                ++cursor;
                return;
            }
            if (auto locked = insert.lock()) {
                const auto it = peerStripLookup.find(locked.get());
                if (it != peerStripLookup.end() && it->second && it->second->matchesInsert(insert)) {
                    it->second->pushPeerPeak(peakL, peakR, numChannels);
                    return;
                }
            }
        });
        for (auto& strip : strips) {
            if (strip) {
                strip->meter.tick(nowSec);
                ++pollingStats.peakMeterTicks;
            }
        }
    }
    if (metStrip && metStrip->isVisible()) {
        metStrip->meter.tick(nowSec);
        metStrip->tickBeatIndicator();
        ++pollingStats.peakMeterTicks;
    }
    if (backingTrackStrip && backingTrackStrip->isVisible()) {
        backingTrackStrip->pollPeak();
        backingTrackStrip->meter.tick(nowSec);
        ++pollingStats.peakMeterTicks;
    }
    if (reverbStrip && reverbStrip->isVisible()) {
        reverbStrip->meter.tick(nowSec);
        ++pollingStats.peakMeterTicks;
    }
    if (aux2Strip && aux2Strip->isVisible()) {
        aux2Strip->pollPeak();
        aux2Strip->meter.tick(nowSec);
        ++pollingStats.peakMeterTicks;
    }
    if (masterStrip) {
        masterStrip->pollMeterState(nowSec);
        masterStrip->meter.tick(nowSec);
        ++pollingStats.peakMeterTicks;
    }
}

void View::syncAllStrips()
{
    refresh();
    if (inputsStrip && inputsStrip->isVisible()) {
        inputsStrip->refreshNow();
        ++pollingStats.inputsStripRefreshes;
    }
    if (selfStrip) {
        selfStrip->refresh();
        ++pollingStats.selfStripRefreshes;
    }
    if (metStrip && metStrip->isVisible()) {
        metStrip->refresh();
        ++pollingStats.metStripRefreshes;
    }
    if (backingTrackStrip && backingTrackStrip->isVisible())
        backingTrackStrip->refresh();
    if (reverbStrip && reverbStrip->isVisible()) {
        reverbStrip->refresh();
        ++pollingStats.reverbStripRefreshes;
    }
    if (aux2Strip && aux2Strip->isVisible())
        aux2Strip->refresh();
    if (masterStrip) {
        masterStrip->refresh();
        ++pollingStats.masterStripRefreshes;
    }
}

void View::tickControls()
{
    ++pollingStats.controlTicks;
    syncAllStrips();
}

void View::refresh()
{
    const int inputCount = processor.getMixerInputChannelCount();
    const bool showInputs = inputCount >= 1;
    if (inputCount != lastInputCount || showInputs != hasActiveInputs) {
        lastInputCount = inputCount;
        hasActiveInputs = showInputs;
        inputsStrip->syncChannelCount(inputCount);
        resized();
    }
    applyModuleVisibility();
    const auto peers = processor.getMixerPeers();
    if (peers.size() == strips.size() &&
        std::equal(peers.begin(), peers.end(), strips.begin(),
                   [](const auto& peer, const auto& strip) { return strip->matches(peer); })) {
        for (size_t i = 0; i < peers.size(); ++i)
            strips[i]->refresh(peers[i], (int)i);
    } else {
        orderedStripsScratch.clear();
        orderedStripsScratch.reserve(peers.size());
        for (size_t i = 0; i < peers.size(); ++i) {
            const auto& peer = peers[i];
            auto existing = std::find_if(strips.begin(), strips.end(),
                                         [&](const auto& strip) { return strip && strip->matches(peer); });
            if (existing != strips.end()) {
                orderedStripsScratch.push_back(std::move(*existing));
            } else {
                auto newStrip = std::make_unique<PeerStrip>(processor, peer, openInsertsFn);
                newStrip->setCustomInsertWellHeight(processor.getMixerInsertWellHeight());
                newStrip->fader.setLiveSmoothEnabled(processor.isMixerLiveSmoothEnabled());
                newStrip->fader.setLiveSmoothDurationMs(processor.getMixerLiveSmoothDurationMs());
                newStrip->fader.setSnapToMousePreference(processor.getSlidersSnapToMousePosition());
                desk.addAndMakeVisible(*newStrip);
                orderedStripsScratch.push_back(std::move(newStrip));
            }
            orderedStripsScratch.back()->refresh(peer, (int)i);
        }
        strips.swap(orderedStripsScratch);
        orderedStripsScratch.clear();
        rebuildPeerStripLookup();
        layoutDesk();
    }
    applyLiveSmoothSettings();
    syncToolbarFromProcessor();
}

void View::layoutToolbar(juce::Rectangle<int> toolbarArea)
{
    int x = 8;
    const int y = toolbarArea.getY() + 4;
    const int h = 24;
    liveSmoothButton.setBounds(x, y, 106, h);
    x += 110;
    smoothDurationBox.setBounds(x, y, 74, h);
    x += 82;
    undoButton.setBounds(x, y, 28, h);
    x += 32;
    redoButton.setBounds(x, y, 28, h);
    x += 38;
    insertHeightDown.setBounds(x, y, 26, h);
    x += 30;
    insertHeightUp.setBounds(x, y, 26, h);
    x += 36;
    vcaToggleButton.setBounds(x, y, 42, h);
    x += 42 + 6;
    constexpr int snapsW = 60;
    snapshotsButton.setBounds(x, y, snapsW, h);

    // Right-aligned P3-3 multitrack recording cluster (total ~156px).
    constexpr int iconW = 26;
    constexpr int iconH = 22;
    const int iconY = toolbarArea.getY() + (toolbarArea.getHeight() - iconH) / 2;
    const int recW = 86;
    int rx = toolbarArea.getRight() - 8;
    rx -= iconW;
    recSettingsButton.setBounds(rx, iconY, iconW, iconH);
    rx -= 4 + iconW;
    recFolderButton.setBounds(rx, iconY, iconW, iconH);
    rx -= 6 + recW;
    const int minRx = x + snapsW + 8;
    recButton.setBounds(juce::jmax(minRx, rx), y, recW, h);
}

void View::layoutVcaBay()
{
    auto area = vcaBay.getLocalBounds().reduced(3, 4);
    const int stripW = juce::jmax(36, (area.getWidth() - 6) / roomvca::kNumGroups);
    for (int g = 0; g < roomvca::kNumGroups; ++g) {
        auto col = area.removeFromLeft(stripW);
        area.removeFromLeft(2);
        auto& vs = vcaStrips[(size_t)g];
        vs.title.setBounds(col.removeFromTop(24));
        col.removeFromTop(4);
        vs.mute.setBounds(col.removeFromTop(22).reduced(2, 0));
        col.removeFromTop(4);
        vs.dbPlate.setBounds(col.removeFromBottom(20).reduced(1, 0));
        col.removeFromBottom(4);
        vs.fader.setBounds(col.reduced(2, 0));
    }
}

void View::syncVcaFromProcessor()
{
    for (int g = 0; g < roomvca::kNumGroups; ++g) {
        auto& vs = vcaStrips[(size_t)g];
        vs.mute.setToggleState(processor.isVcaGroupMuted(g), juce::dontSendNotification);
        if (!vs.fader.isMouseButtonDown(true)) {
            const float gain = processor.getVcaGroupGain(g);
            vs.fader.setValue(gain, juce::dontSendNotification);
            vs.dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(gain), 1));
        }
    }
}

void View::showMixSnapshotsMenu()
{
    auto safe = juce::Component::SafePointer<View>(this);
    juce::PopupMenu menu;
    menu.addItem(TRANS("Save Mix Snapshot..."), true, false, [safe] {
        if (safe)
            safe->promptSaveMixSnapshot();
    });
    menu.addItem(TRANS("Include Self & Aux Buses"), true, snapshotIncludeSelfAndBuses, [safe] {
        if (safe)
            safe->snapshotIncludeSelfAndBuses = !safe->snapshotIncludeSelfAndBuses;
    });
    menu.addSeparator();

    const auto names = processor.listMixSnapshots();
    if (names.isEmpty()) {
        menu.addItem(TRANS("(No saved snapshots)"), false, false, nullptr);
    } else {
        for (const auto& name : names) {
            menu.addItem(name, true, false, [safe, name] {
                if (safe)
                    safe->applyMixSnapshotWithUndo(name);
            });
        }
        menu.addSeparator();

        juce::PopupMenu overwriteSub;
        juce::PopupMenu deleteSub;
        for (const auto& name : names) {
            overwriteSub.addItem(name, true, false, [safe, name] {
                if (!safe)
                    return;
                const auto snap = safe->processor.captureMixSnapshot(name);
                if (safe->processor.saveMixSnapshotToFile(snap)) {
                    if (safe->onRecordingMessage)
                        safe->onRecordingMessage(TRANS("Saved mix snapshot: ") + name);
                } else if (safe->onRecordingMessage) {
                    safe->onRecordingMessage(TRANS("Failed to save mix snapshot: ") + name);
                }
            });
            deleteSub.addItem(name, true, false, [safe, name] {
                if (!safe)
                    return;
                if (safe->processor.deleteMixSnapshotFile(name)) {
                    if (safe->onRecordingMessage)
                        safe->onRecordingMessage(TRANS("Deleted mix snapshot: ") + name);
                } else if (safe->onRecordingMessage) {
                    safe->onRecordingMessage(TRANS("Failed to delete mix snapshot: ") + name);
                }
            });
        }
        menu.addSubMenu(TRANS("Overwrite"), overwriteSub);
        menu.addSubMenu(TRANS("Delete"), deleteSub);
    }

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&snapshotsButton));
}

void View::promptSaveMixSnapshot()
{
    auto safe = juce::Component::SafePointer<View>(this);
    auto* aw = new juce::AlertWindow(TRANS("Save Mix Snapshot"), TRANS("Enter a name for this mix ratio snapshot:"),
                                     juce::MessageBoxIconType::NoIcon, this);
    const int existingCount = processor.listMixSnapshots().size();
    aw->addTextEditor("name", TRANS("Mix") + " " + juce::String(existingCount + 1));
    aw->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    aw->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    aw->enterModalState(true, juce::ModalCallbackFunction::create([safe, aw](int result) {
                            if (result != 1 || !safe)
                                return;
                            const auto name = aw->getTextEditorContents("name").trim();
                            if (name.isEmpty())
                                return;
                            const auto snap = safe->processor.captureMixSnapshot(name);
                            if (safe->processor.saveMixSnapshotToFile(snap)) {
                                if (safe->onRecordingMessage)
                                    safe->onRecordingMessage(TRANS("Saved mix snapshot: ") + name);
                            } else if (safe->onRecordingMessage) {
                                safe->onRecordingMessage(TRANS("Failed to save mix snapshot: ") + name);
                            }
                        }),
                        true);
}

void View::applyMixSnapshotWithUndo(const juce::String& name)
{
    roommixsnapshot::MixSnapshotData targetSnap;
    if (!processor.loadMixSnapshotFromFile(name, targetSnap)) {
        if (onRecordingMessage)
            onRecordingMessage(TRANS("Failed to load mix snapshot: ") + name);
        return;
    }

    const auto beforeSnap = processor.captureMixSnapshot("__undo_before");
    const bool includeSelf = snapshotIncludeSelfAndBuses;
    auto safe = juce::Component::SafePointer<View>(this);
    auto appliedPeers = std::make_shared<int>(0);

    auto& um = processor.getUndoManager();
    um.beginNewTransaction(TRANS("Apply Mix Snapshot") + ": " + name);
    um.perform(new roomundo::LambdaUndoAction(
        [safe, targetSnap, includeSelf, appliedPeers]() -> bool {
            if (!safe)
                return false;
            *appliedPeers = safe->processor.applyMixSnapshot(targetSnap, includeSelf);
            safe->syncAllStrips();
            safe->syncVcaFromProcessor();
            return true;
        },
        [safe, beforeSnap, includeSelf]() -> bool {
            if (!safe)
                return false;
            safe->processor.applyMixSnapshot(beforeSnap, includeSelf);
            safe->syncAllStrips();
            safe->syncVcaFromProcessor();
            return true;
        },
        1024));

    if (onRecordingMessage)
        onRecordingMessage(
            TRANS("Applied snapshot: %1 (%2 peers)").replace("%1", name).replace("%2", juce::String(*appliedPeers)));
}

void View::applyLiveSmoothSettings()
{
    const bool enabled = processor.isMixerLiveSmoothEnabled();
    const int ms = processor.getMixerLiveSmoothDurationMs();
    const bool snap = processor.getSlidersSnapToMousePosition();
    auto apply = [enabled, ms, snap](StripBase* strip) {
        if (!strip)
            return;
        strip->fader.setLiveSmoothEnabled(enabled);
        strip->fader.setLiveSmoothDurationMs(ms);
        strip->fader.setSnapToMousePreference(snap);
    };
    apply(selfStrip.get());
    for (const auto& strip : strips)
        apply(strip.get());
    apply(metStrip.get());
    apply(backingTrackStrip.get());
    apply(reverbStrip.get());
    apply(aux2Strip.get());
    apply(masterStrip.get());
}

void View::syncToolbarFromProcessor()
{
    const bool enabled = processor.isMixerLiveSmoothEnabled();
    if (liveSmoothButton.getToggleState() != enabled)
        liveSmoothButton.setToggleState(enabled, juce::dontSendNotification);
    const int ms = processor.getMixerLiveSmoothDurationMs();
    const int id = ms <= 750 ? 1 : (ms >= 2250 ? 3 : 2);
    if (smoothDurationBox.getSelectedId() != id)
        smoothDurationBox.setSelectedId(id, juce::dontSendNotification);
    auto& um = processor.getUndoManager();
    undoButton.setEnabled(um.canUndo());
    redoButton.setEnabled(um.canRedo());
    const auto undoDesc = um.getUndoDescription();
    const auto redoDesc = um.getRedoDescription();
    undoButton.setTooltip(undoDesc.isNotEmpty() ? TRANS("Undo") + ": " + undoDesc : TRANS("Undo"));
    redoButton.setTooltip(redoDesc.isNotEmpty() ? TRANS("Redo") + ": " + redoDesc : TRANS("Redo"));

    const bool isRec = processor.isRecordingToFile();
    const double elapsed = isRec ? processor.getElapsedRecordTime() : 0.0;
    const uint64_t dropped = isRec ? processor.getRecordingDroppedSamples() : 0;
    recButton.setRecordingState(isRec, elapsed, dropped);
    if (isRec) {
        const int stems = processor.getActiveRecordingStemCount();
        juce::String tip = stems > 0 ? TRANS("Stop multitrack recording (%1 stems)").replace("%1", juce::String(stems))
                                     : TRANS("Stop multitrack recording");
        if (dropped > 0)
            tip << " - " << TRANS("Dropped samples:") << " " << juce::String(dropped);
        recButton.setTooltip(tip);
    } else {
        recButton.setTooltip(TRANS("Start one-click multitrack recording"));
    }

    const auto lastDir = processor.getLastRecordingDirectory();
    const auto defDir = configuredRecordingDir(processor);
    const bool canOpen = lastDir.exists() || defDir.exists();
    recFolderButton.setEnabled(canOpen);
    if (lastDir.exists())
        recFolderButton.setTooltip(TRANS("Open last recording folder: ") + lastDir.getFileName());
    else if (defDir.exists())
        recFolderButton.setTooltip(TRANS("Open recording folder: ") + defDir.getFullPathName());
    else
        recFolderButton.setTooltip(TRANS("No recording folder yet"));

    syncVcaFromProcessor();
}

void View::openRecordingSettingsPanel()
{
    auto panel = std::make_unique<RecordingSettingsPanel>(processor);
    juce::Component::SafePointer<View> safe(this);
    panel->onSettingsChanged = [safe] {
        if (safe)
            safe->syncToolbarFromProcessor();
    };
    juce::CallOutBox::launchAsynchronously(std::move(panel), recSettingsButton.getScreenBounds(), nullptr);
}

void View::handleRecordButtonClick()
{
    if (processor.isRecordingToFile()) {
        const int stems = processor.getActiveRecordingStemCount();
        processor.stopRecordingToFile();
        const auto dir = processor.getLastRecordingDirectory();
        juce::String msg;
        if (dir.exists()) {
            if (stems > 0)
                msg = TRANS("Saved %1 stems to %2").replace("%1", juce::String(stems)).replace("%2", dir.getFileName());
            else
                msg = TRANS("Saved stems to ") + dir.getFileName();
            if (processor.getRecordFinishOpens())
                dir.revealToUser();
        } else {
            msg = TRANS("Recording stopped");
        }
        if (onRecordingMessage)
            onRecordingMessage(msg);
    } else {
        if (!processor.startOneClickRecording()) {
            auto err = processor.getLastErrorMessage();
            if (err.isEmpty())
                err = TRANS("Could not start recording");
            if (onRecordingMessage)
                onRecordingMessage(err);
        }
    }
    syncToolbarFromProcessor();
}

void View::handleRecordFolderClick()
{
    const auto lastDir = processor.getLastRecordingDirectory();
    const auto defDir = configuredRecordingDir(processor);
    if (lastDir.exists())
        lastDir.revealToUser();
    else if (defDir.exists())
        defDir.revealToUser();
}

int View::currentInsertWellHeight() const
{
    return selfStrip ? selfStrip->getInsertWellHeight() : processor.getMixerInsertWellHeight();
}

void View::setInsertWellHeight(int h)
{
    h = juce::jlimit(bands::insertWellMin, 420, h);
    processor.setMixerInsertWellHeight(h);
    applyInsertWellHeight(h);
}

void View::applyInsertWellHeight(int h)
{
    auto apply = [h](StripBase* strip) {
        if (!strip)
            return;
        strip->setCustomInsertWellHeight(h);
    };
    apply(selfStrip.get());
    for (const auto& strip : strips)
        apply(strip.get());
    apply(metStrip.get());
    apply(backingTrackStrip.get());
    apply(reverbStrip.get());
    apply(aux2Strip.get());
    apply(masterStrip.get());
    layoutInsertDivider();
}

void View::layoutInsertDivider()
{
    if (!selfStrip)
        return;
    const int h = selfStrip->getInsertWellHeight();
    int left = 0;
    if (inputBayResizer.isVisible())
        left = inputBayResizer.getRight();
    else if (inputsStrip && inputsStrip->isVisible())
        left = inputsStrip->getRight();
    const int y = toolbarHeight + bands::insertHeader + h;
    insertDivider.setBounds(left, y, juce::jmax(0, getWidth() - left), bands::insertDividerGap);
    insertDivider.toFront(false);
}

void View::cancelAllGhostGlides()
{
    auto cancel = [](StripBase* strip) {
        if (strip)
            strip->fader.cancelGhostGlide();
    };
    cancel(selfStrip.get());
    for (const auto& strip : strips)
        cancel(strip.get());
    cancel(metStrip.get());
    cancel(backingTrackStrip.get());
    cancel(reverbStrip.get());
    cancel(aux2Strip.get());
    cancel(masterStrip.get());
}

int View::stripHeightForWidth(int deskContentWidth) const
{
    const bool needsHBar = viewport.isHorizontalScrollBarShown() && deskContentWidth > viewport.getWidth();
    const int sbHeight = needsHBar ? viewport.getScrollBarThickness() : 0;
    // When embedded at compact heights the strips shrink (the fader band
    // absorbs the slack because it is the only flexible band); only at
    // window-scale heights do we enforce the comfortable minimum.
    const int available = viewport.getHeight() - sbHeight;
    if (available < bands::stripMinHeight)
        return juce::jmax(180, available);
    return available;
}

void View::layoutDesk()
{
    constexpr int gap = 5;
    // the 'You (Stream)' strip is always pinned at the far left of the
    // console, ahead of every peer strip, even with zero remote peers
    const int contentWidth = gap + SelfStreamStrip::width + gap + (int)strips.size() * (PeerStrip::width + gap);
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

void View::layoutBusBay()
{
    // busBay-local coordinates: strips start at x = padding, y = 0 so the
    // top of each bus strip aligns exactly with the peer strips (desk
    // children also start at y = 0 and both containers share the same
    // View-space top edge).
    constexpr int padding = 6;
    constexpr int gap = 5;
    const int deskContentWidth = gap + SelfStreamStrip::width + gap + (int)strips.size() * (PeerStrip::width + gap);
    const int stripHeight = stripHeightForWidth(deskContentWidth);
    applyModuleVisibility(false, false);
    int x = padding;
    auto place = [&x, stripHeight, gap](StripBase* strip, int width) {
        if (strip && strip->isVisible()) {
            strip->setBounds(x, 0, width, stripHeight);
            x += width + gap;
        } else if (strip) {
            strip->setBounds(0, 0, 0, 0);
        }
    };
    place(metStrip.get(), MetronomeStrip::width);
    place(backingTrackStrip.get(), BackingTrackStrip::width);
    place(reverbStrip.get(), SharedReverbStrip::width);
    place(aux2Strip.get(), SharedAux2Strip::width);
    masterStrip->setBounds(x, 0, masterStrip->getEffectiveWidth(), stripHeight);
}
} // namespace roommixer
