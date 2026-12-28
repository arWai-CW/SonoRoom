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

inline LatencyBadgeInfo latencyBadgeFor(int samples, double sampleRate)
{
    LatencyBadgeInfo info;
    info.samples = juce::jmax(0, samples);
    info.sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    const auto tier = roomundo::classifyLatency(info.samples, info.sampleRate);
    info.warn = tier == roomundo::LatencyTier::Warn;
    info.high = tier == roomundo::LatencyTier::High;
    return info;
}

inline juce::String fxTooltipWithLatency(const juce::String& base, const LatencyBadgeInfo& info)
{
    if (!info.warn && !info.high)
        return base;
    const double ms = (double)info.samples * 1000.0 / info.sampleRate;
    return base + " (" + TRANS("Latency") + " " + juce::String(ms, 1) + " ms)";
}

inline void paintLatencyOverlay(juce::Graphics& g, juce::Rectangle<int> bounds, const LatencyBadgeInfo& info)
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

inline bool snapshotsEqual(const std::vector<roomeffectpresets::SlotSnapshot>& a,
                           const std::vector<roomeffectpresets::SlotSnapshot>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].bypassed != b[i].bypassed
            || a[i].state != b[i].state
            || a[i].description.createIdentifierString()
                   != b[i].description.createIdentifierString())
            return false;
    }
    return true;
}

inline std::mutex& chainRestoreMutex()
{
    static std::mutex m;
    return m;
}

inline uint64_t& chainRestoreCounter()
{
    static uint64_t counter = 0;
    return counter;
}

inline std::unordered_map<const roompeerreceive::Insert*, uint64_t>& chainRestoreGenerations()
{
    static std::unordered_map<const roompeerreceive::Insert*, uint64_t> generations;
    return generations;
}

inline bool isChainRestoreCurrent(const roompeerreceive::Insert* key, uint64_t generation)
{
    std::lock_guard<std::mutex> lock(chainRestoreMutex());
    auto& generations = chainRestoreGenerations();
    auto it = generations.find(key);
    return it != generations.end() && it->second == generation;
}

// Restores a full 8-slot insert chain asynchronously on the message thread.
// A per-Insert generation token makes rapid undo/redo safe: stale plugin
// instantiation callbacks are discarded instead of overwriting newer state.
inline void applyInsertChainSnapshots(std::weak_ptr<roompeerreceive::Insert> weakTarget,
                                      std::vector<roomeffectpresets::SlotSnapshot> slots,
                                      std::function<void()> onChanged)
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

    struct RestoreBatch : std::enable_shared_from_this<RestoreBatch>
    {
        std::weak_ptr<roompeerreceive::Insert> target;
        std::vector<roomeffectpresets::SlotSnapshot> slots;
        std::shared_ptr<juce::AudioPluginFormatManager> formats;
        roompeerreceive::Insert::Playback playback {};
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
    batch->formats->addDefaultFormats();
    batch->loadNext(0);
}

inline void recordInsertChainUndo(juce::UndoManager& um,
                                  const juce::String& name,
                                  std::weak_ptr<roompeerreceive::Insert> target,
                                  std::vector<roomeffectpresets::SlotSnapshot> before,
                                  std::vector<roomeffectpresets::SlotSnapshot> after,
                                  std::function<void()> onRestored)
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

inline void wireInsertRackUndo(InsertRack& rack,
                               SonobusAudioProcessor& processor,
                               std::weak_ptr<roompeerreceive::Insert> target,
                               std::function<void()> onRestored = {})
{
    auto* proc = &processor;
    rack.setUndoManager(&proc->getUndoManager());
    rack.setRestoreChainCallback([proc, target, onRestored](const std::vector<roomeffectpresets::SlotSnapshot>& slots) {
        applyInsertChainSnapshots(target, slots, [proc, onRestored] {
            if (onRestored)
                onRestored();
            proc->notifyPersistentStateChanged();
        });
    });
}

inline std::optional<roomeffectpresets::SlotSnapshot> captureSharedReverbSnapshot(SonobusAudioProcessor& processor)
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
              std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xffd8be4e), width),
          processor(p),
          target(peer.insert),
          openInsertsFn(std::move(openInsertsFnIn)),
          insertRack(peer.insert, peer.name)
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
                std::move(before), std::move(after),
                [safe] {
                    if (safe)
                        safe->insertRack.refresh(safe->processor.getSampleRate());
                });
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<PeerStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, target, footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.setTitle(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        detail::wireInsertRackUndo(insertRack, processor, target);
        addAndMakeVisible(insertRack);
        fx.setClickingTogglesState(false);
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
        preFaderButton.onClick = [this] {
            const bool newState = preFaderButton.getToggleState();
            auto* proc = &processor;
            auto targetKey = target;
            auto safe = juce::Component::SafePointer<PeerStrip>(this);
            auto apply = [proc, targetKey, safe](bool v) {
                proc->setMixerPeerControl(targetKey, Control::reverbPreFader, v ? 1.0 : 0.0);
                if (safe)
                    safe->preFaderButton.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Pre-Fader Send"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        addChildComponent(preFaderButton);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute"));
        mute.onClick = [this] {
            const bool newState = mute.getToggleState();
            auto* proc = &processor;
            auto targetKey = target;
            auto safe = juce::Component::SafePointer<PeerStrip>(this);
            auto apply = [proc, targetKey, safe](bool v) {
                proc->setMixerPeerControl(targetKey, Control::mute, v ? 1.0 : 0.0);
                if (safe)
                    safe->mute.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Mute"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        solo.setButtonText("S");
        solo.setTooltip(TRANS("Solo"));
        solo.onClick = [this] {
            const bool newState = solo.getToggleState();
            auto* proc = &processor;
            auto targetKey = target;
            auto safe = juce::Component::SafePointer<PeerStrip>(this);
            auto apply = [proc, targetKey, safe](bool v) {
                proc->setMixerPeerControl(targetKey, Control::solo, v ? 1.0 : 0.0);
                if (safe)
                    safe->solo.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Solo"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        for (auto* b : { &mute, &solo, &fx })
            addAndMakeVisible(b);

        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Level"));
        fader.onValueChange = [this] { change(Control::gain, fader.getValue()); };
        fader.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto targetKey = target;
            auto safe = juce::Component::SafePointer<PeerStrip>(this);
            auto apply = [proc, targetKey, safe](double v) {
                proc->setMixerPeerControl(targetKey, Control::gain, v);
                if (safe) {
                    if (!safe->fader.isMouseButtonDown(true))
                        safe->fader.setValue(v, juce::dontSendNotification);
                    safe->dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(v), 1));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Channel Level"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        panBar.onValueChange = [this] { change(Control::pan, panBar.getValue()); };
        panBar.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto targetKey = target;
            auto safe = juce::Component::SafePointer<PeerStrip>(this);
            auto apply = [proc, targetKey, safe](double v) {
                proc->setMixerPeerControl(targetKey, Control::pan, v);
                if (safe) {
                    if (!safe->panBar.isMouseButtonDown(true))
                        safe->panBar.setValue(v, juce::dontSendNotification);
                    safe->panPlate.setText(panText(v));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Channel Pan"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        meter.setRawPeakMode();
        lufsPlate.onResetLufs = [this] { processor.resetMixerPeerLoudness(target); };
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
        insertRack.setChannelName(peer.name);
        insertRack.refresh(processor.getSampleRate());
        updateFxLatencyBadge();
    }

    void layoutContent() override
    {
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
        presetButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
        addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);
        insertRack.setBounds(insertWellRect.withTrimmedTop(2));
        // sends header: power icon + label, matching the bus strips
        sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                                   juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
        // sends well content
        if (sendStatus.isVisible())
            sendStatus.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(4).withHeight(20));
        if (preFaderButton.isVisible())
            preFaderButton.setBounds(sendsWellRect.reduced(8, 0).withTrimmedTop(30).withHeight(24));
        // buttons: 2 rows of 24px targets with 2px gap inside 54px band
        auto buttonsArea = buttonsRect.reduced(6, 2);
        auto row1 = buttonsArea.removeFromTop(24);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        solo.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(24).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // blue send indicator bar in the sends well when shared reverb is active
        if (sendStatus.isVisible()) {
            auto row = sendStatus.getBounds();
            g.setColour(console::blue);
            g.fillRect(row.getX() - 5, row.getY() + 2, 3, row.getHeight() - 4);
        }
        detail::paintLatencyOverlay(g, fx.getBounds(), fxLatency);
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

    void change(Control control, double value) { processor.setMixerPeerControl(target, control, value); }

public:
    void refreshLocalizedText() override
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
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        updateFxLatencyBadge();
        fader.setTitle(TRANS("Level"));
        sendStatus.setText(TRANS("Shared Reverb"), juce::dontSendNotification);
        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Pre-fader send to shared reverb"));
        insertRack.refreshLocalizedText();
        repaint();
    }

private:
    void updateFxLatencyBadge()
    {
        const auto next = detail::latencyBadgeFor(insertRack.getMaxActiveLatencySamples(),
                                                  insertRack.getLastSampleRate());
        const bool changed = next.samples != fxLatency.samples
                          || next.warn != fxLatency.warn
                          || next.high != fxLatency.high
                          || next.sampleRate != fxLatency.sampleRate;
        fxLatency = next;
        const auto tip = detail::fxTooltipWithLatency(TRANS("Channel presets & insert chain"), fxLatency);
        if (fx.getTooltip() != tip)
            fx.setTooltip(tip);
        if (changed)
            repaint(fx.getBounds());
    }

    SonobusAudioProcessor& processor;
    std::weak_ptr<roompeerreceive::Insert> target;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    detail::LatencyBadgeInfo fxLatency;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    AddIcon addButton;
    InsertRack insertRack;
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
    static constexpr int width = 100;

    explicit SelfStreamStrip(SonobusAudioProcessor& p,
                             std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xff34d399), width),
          processor(p),
          openInsertsFn(std::move(openInsertsFnIn)),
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
                processor.getSelfStreamInsert(), std::move(before), std::move(after),
                [safe] {
                    if (safe)
                        safe->insertRack.refresh(safe->processor.getSampleRate());
                });
        };
        addAndMakeVisible(bypassAll);
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        presetButton.onClick = [this] {
            juce::PopupMenu menu;
            juce::Component::SafePointer<SelfStreamStrip> safe(this);
            roomplugins::populatePresetMenu(
                menu, processor.getSelfStreamInsert(), footerName, this,
                [safe] {
                    if (safe)
                        safe->insertRack.refresh();
                },
                [safe] {
                    if (safe)
                        safe->openInsertWindow();
                });
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetButton));
        };
        addAndMakeVisible(presetButton);
        addButton.setTooltip(TRANS("Add insert plugin"));
        addButton.setTitle(TRANS("Add insert plugin"));
        addButton.onClick = [this] { insertRack.openAddPicker(addButton); };
        addAndMakeVisible(addButton);
        insertRack.onOpenPanel = [this] { openInsertWindow(); };
        insertRack.onStateChanged = [this](int occupied, bool anyActive) {
            bypassAll.setEnabled(occupied > 0);
            bypassAll.setToggleState(anyActive, juce::dontSendNotification);
            addButton.setEnabled(occupied < roompeerreceive::Insert::capacity);
        };
        detail::wireInsertRackUndo(insertRack, processor, processor.getSelfStreamInsert());
        addAndMakeVisible(insertRack);

        // emerald-tinted purpose badge in the sends well
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        streamBadge.setFont(console::stripFont(9.0f, juce::Font::bold));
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
        mute.onClick = [this] {
            const bool newState = mute.getToggleState();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SelfStreamStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setSelfStreamMuted(v);
                if (safe)
                    safe->mute.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Mute in stream"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        audition.setButtonText("S");
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        audition.onClick = [this] {
            const bool newState = audition.getToggleState();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SelfStreamStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setSelfStreamAudition(v);
                if (safe)
                    safe->audition.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Audition your stream effects locally"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        fx.setButtonText("FX");
        fx.setTooltip(TRANS("Channel presets & insert chain"));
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
        fader.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SelfStreamStrip>(this);
            auto apply = [proc, safe](double v) {
                proc->setSelfStreamGain((float)v);
                if (safe) {
                    if (!safe->fader.isMouseButtonDown(true))
                        safe->fader.setValue(v, juce::dontSendNotification);
                    safe->dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(v), 1));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Stream Level"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        panBar.setValue(processor.getSelfStreamPan(), juce::dontSendNotification);
        panBar.onValueChange = [this] {
            processor.setSelfStreamPan((float)panBar.getValue());
            panPlate.setText(panText(panBar.getValue()));
        };
        panBar.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SelfStreamStrip>(this);
            auto apply = [proc, safe](double v) {
                proc->setSelfStreamPan((float)v);
                if (safe) {
                    if (!safe->panBar.isMouseButtonDown(true))
                        safe->panBar.setValue(v, juce::dontSendNotification);
                    safe->panPlate.setText(panText(v));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Stream Pan"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        meter.setRawPeakMode(2);
        lufsPlate.onResetLufs = [this] { processor.resetSelfStreamLoudness(); };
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
        bypassAll.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
        presetButton.setBounds(insertHeaderRect.getRight() - 51, insertHeaderRect.getY() + 1, 24, 24);
        addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1, 24, 24);
        insertRack.setBounds(insertWellRect.withTrimmedTop(2));
        sendPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                                   juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
        streamBadge.setBounds(sendsWellRect.reduced(4, 0).withTrimmedTop(12).withHeight(24));
        auto buttonsArea = buttonsRect.reduced(6, 2);
        auto row1 = buttonsArea.removeFromTop(24);
        mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        audition.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(24).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // emerald indicator bar beside the purpose badge
        auto row = streamBadge.getBounds();
        g.setColour(accent);
        g.fillRect(row.getX() - 2, row.getY() + 2, 3, row.getHeight() - 4);
        detail::paintLatencyOverlay(g, fx.getBounds(), fxLatency);
    }

    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Inserts"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Stream"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Input"), juce::dontSendNotification);
        footerName = TRANS("You (Stream)");
        bypassAll.setTooltip(TRANS("Bypass all insert plugins"));
        presetButton.setTooltip(TRANS("Channel effect presets..."));
        addButton.setTooltip(TRANS("Add insert plugin"));
        streamBadge.setText(TRANS("Stream Output"), juce::dontSendNotification);
        sendPower.setTooltip(TRANS("Stream Output"));
        mute.setTooltip(TRANS("Mute in stream"));
        audition.setTooltip(TRANS("Audition your stream effects locally"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        updateFxLatencyBadge();
        fader.setTitle(TRANS("Level"));
        insertRack.setChannelName(TRANS("You (Stream)"));
        insertRack.refreshLocalizedText();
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

    void timerCallback() override
    {
        float left = 0.0f, right = 0.0f;
        processor.getSelfStreamPeaks(left, right);
        meter.pushRawPeak(left, right);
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
        mute.setToggleState(processor.getSelfStreamMuted(), juce::dontSendNotification);
        audition.setToggleState(processor.getSelfStreamAudition(), juce::dontSendNotification);
        insertRack.refresh(processor.getSampleRate());
        updateFxLatencyBadge();
    }

    void updateFxLatencyBadge()
    {
        const auto next = detail::latencyBadgeFor(insertRack.getMaxActiveLatencySamples(),
                                                  insertRack.getLastSampleRate());
        const bool changed = next.samples != fxLatency.samples
                          || next.warn != fxLatency.warn
                          || next.high != fxLatency.high
                          || next.sampleRate != fxLatency.sampleRate;
        fxLatency = next;
        const auto tip = detail::fxTooltipWithLatency(TRANS("Channel presets & insert chain"), fxLatency);
        if (fx.getTooltip() != tip)
            fx.setTooltip(tip);
        if (changed)
            repaint(fx.getBounds());
    }

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    detail::LatencyBadgeInfo fxLatency;
    PowerIcon bypassAll, sendPower;
    PresetIcon presetButton;
    AddIcon addButton;
    InsertRack insertRack;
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
    static constexpr int width = 100;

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
        bpmEntry.onChange = [this](double v) {
            processor.getUndoManager().beginNewTransaction(TRANS("Tempo"));
            bpm.setValue(v, juce::sendNotificationSync);
        };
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

        // Every attachment writes through the processor UndoManager; a fresh
        // transaction per gesture keeps unrelated control changes separate.
        auto beginTx = [proc = &processor](const juce::String& name) {
            proc->getUndoManager().beginNewTransaction(name);
        };
        power.onClick = [beginTx] { beginTx(TRANS("Metronome Enabled")); };
        syncHost.onClick = [beginTx] { beginTx(TRANS("Sync Host")); };
        record.onClick = [beginTx] { beginTx(TRANS("Record Metronome to File")); };
        sendsPower.onClick = [beginTx] { beginTx(TRANS("Send Metronome Audio")); };
        sendRow.onClick = [beginTx] { beginTx(TRANS("Send Metronome Audio")); };
        streamRow.onClick = [beginTx] { beginTx(TRANS("Send Metronome to Stream")); };
        muteButton.onClick = [beginTx] { beginTx(TRANS("Mute Metronome")); };
        streamButton.onClick = [beginTx] { beginTx(TRANS("Send Metronome to Stream")); };
        onButton.onClick = [beginTx] { beginTx(TRANS("Metronome Enabled")); };
        sndButton.onClick = [beginTx] { beginTx(TRANS("Send Metronome Audio")); };
        bpm.onDragStart = [beginTx] { beginTx(TRANS("Tempo")); };
        fader.onDragStart = [beginTx] { beginTx(TRANS("Metronome Gain")); };
        timeSigBox.onChange = [beginTx] { beginTx(TRANS("Time Signature")); };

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
        panBar.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MetronomeStrip>(this);
            auto apply = [proc, safe](double v) {
                proc->setMetronomePan((float)v);
                if (safe) {
                    if (!safe->panBar.isMouseButtonDown(true))
                        safe->panBar.setValue(v, juce::dontSendNotification);
                    safe->panPlate.setText(panText(v));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Metronome Pan"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        meter.setMeterSource(&processor.getMetronomeMeterSource(), 1);
        lufsPlate.onResetLufs = [this] { processor.resetMetronomeLoudness(); };
        setChannelMode(1);
        startTimerHz(10);
    }

    void layoutContent() override
    {
        power.setBounds(insertHeaderRect.getX() + 3, insertHeaderRect.getY() + 1, 24, 24);
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 29, insertHeaderRect.getY(),
                                    juce::jmax(0, insertHeaderRect.getWidth() - 32), bands::insertHeader);
        auto well = insertWellRect.reduced(8, 6);
        bpm.setBounds(0, 0, 0, 0);
        const int bpmH = juce::jmin(52, juce::jmax(36, well.getHeight() - 50));
        bpmEntry.setBounds(well.removeFromTop(bpmH));
        well.removeFromTop(4);
        if (well.getHeight() >= 24) {
            timeSigBox.setBounds(well.removeFromTop(juce::jmin(24, well.getHeight())));
            well.removeFromTop(4);
        } else {
            timeSigBox.setBounds(0, 0, 0, 0);
        }
        if (syncHost.isVisible() && well.getHeight() >= 26) {
            syncHost.setBounds(well.removeFromTop(24).reduced(0, 1));
            well.removeFromTop(2);
        } else {
            syncHost.setBounds(0, 0, 0, 0);
        }
        record.setBounds(well.removeFromTop(juce::jmin(24, well.getHeight())).reduced(0, 1));
        sendsPower.setBounds(sendsHeaderRect.getX() + 3, sendsHeaderRect.getCentreY() - 12, 24, 24);
        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 29, sendsHeaderRect.getY(),
                                   juce::jmax(0, sendsHeaderRect.getWidth() - 32), bands::sendsHeader);
        auto sendsWell = sendsWellRect.reduced(8, 0).withTrimmedTop(4);
        sendRow.setBounds(sendsWell.removeFromTop(24));
        sendsWell.removeFromTop(4);
        streamRow.setBounds(sendsWell.removeFromTop(juce::jmin(24, sendsWell.getHeight())));
        auto buttonsArea = buttonsRect.reduced(6, 2);
        auto row1 = buttonsArea.removeFromTop(24);
        muteButton.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
        streamButton.setBounds(row1.reduced(1, 0));
        buttonsArea.removeFromTop(2);
        auto row2 = buttonsArea.removeFromTop(24);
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
        lufsPlate.setIntegratedLufs(processor.getMetronomeIntegratedLufs());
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
            g.setColour(console::well);
            g.fillRoundedRectangle(box, 4.0f);
            g.setColour(editing ? console::blue : hovered ? console::blue.withAlpha(0.5f) : console::border);
            g.drawRoundedRectangle(box, 4.0f, 1.0f);
            // subtle caption below the value
            g.setColour(console::textFaint);
            g.setFont(console::stripFont(8.5f, juce::Font::bold));
            g.drawText("BPM", captionRect, juce::Justification::centred, false);
        }

        void resized() override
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
                g.setFont(console::stripFont(11.5f, juce::Font::bold));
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
    static constexpr int width = 100;

    SharedReverbStrip(SonobusAudioProcessor& p, std::function<void()> openSharedReverbIn)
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
                timerCallback();
                return;
            }
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SharedReverbStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setSharedReverbBypassed(v);
                if (safe)
                    safe->timerCallback();
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Bypass Shared Reverb"),
                [apply, state] { apply(state); }, [apply, oldState] { apply(oldState); });
        };
        reverbSlot.onContextMenu = [this](int, juce::Point<int> screenPos) {
            showReverbContextMenu(screenPos);
        };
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
        sendMuteButton.onClick = [this] {
            const bool newState = sendMuteButton.getToggleState();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SharedReverbStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setSharedReverbSendMuted(v);
                if (safe)
                    safe->sendMuteButton.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Mute Send"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        addChildComponent(sendMuteButton);

        preFaderButton.setButtonText(TRANS("Pre-Fader"));
        preFaderButton.setTooltip(TRANS("Default Pre-Fader send to shared reverb"));
        preFaderButton.onClick = [this] {
            const bool newState = preFaderButton.getToggleState();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SharedReverbStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setSharedReverbPreFader(v);
                if (safe)
                    safe->preFaderButton.setToggleState(v, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Pre-Fader Send"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        addChildComponent(preFaderButton);

        listenerStatus.setFont(console::stripFont(10.0f));
        listenerStatus.setColour(juce::Label::textColourId, console::textDim);
        listenerStatus.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(listenerStatus);

        // Buttons section aligned with PeerStrip / SelfStreamStrip
        mute.setButtonText("M");
        mute.setTooltip(TRANS("Mute local shared reverb return"));
        mute.onClick = [this] {
            const bool newState = !mute.getToggleState();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SharedReverbStrip>(this);
            auto apply = [proc, safe](bool hearEnabled) {
                proc->setSharedReverbHearEnabled(hearEnabled);
                if (safe)
                    safe->mute.setToggleState(!hearEnabled, juce::dontSendNotification);
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Mute Shared Reverb Return"),
                [apply, newState] { apply(newState); }, [apply, oldState = !newState] { apply(oldState); });
        };
        fx.setButtonText("FX");
        fx.setClickingTogglesState(false);
        fx.setTooltip(TRANS("Open shared reverb setup"));
        fx.onClick = [this] {
            if (openSharedReverb)
                openSharedReverb();
        };
        addAndMakeVisible(mute);
        addAndMakeVisible(fx);

        panBar.setEnabled(false);
        fader.setRange(0.0, 1.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 0.5);
        fader.setTitle(TRANS("Shared reverb wet level"));
        fader.onValueChange = [this] {
            processor.sharedReverbLevel = (float)fader.getValue();
            dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels((float)fader.getValue()), 1));
        };
        fader.onUserChangeCommitted = [this](double startValue, double endValue) {
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<SharedReverbStrip>(this);
            auto apply = [proc, safe](double v) {
                proc->sharedReverbLevel = (float)v;
                if (safe) {
                    if (!safe->fader.isMouseButtonDown(true))
                        safe->fader.setValue(v, juce::dontSendNotification);
                    safe->dbPlate.setText(juce::Decibels::toString(juce::Decibels::gainToDecibels(v), 1));
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Shared Reverb Wet"),
                [apply, endValue] { apply(endValue); }, [apply, startValue] { apply(startValue); });
        };
        lufsPlate.onResetLufs = [this] {
            processor.resetSharedReverbLoudness(processor.isSharedReverbHosting() && meterPreButton.getToggleState());
        };
        startTimerHz(10);
        timerCallback();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 6, insertHeaderRect.getY(),
                                    juce::jmax(0, insertHeaderRect.getWidth() - 34), bands::insertHeader);
        addButton.setBounds(insertHeaderRect.getRight() - 26, insertHeaderRect.getY() + 1,
                            24, 24);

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

        auto buttonsArea = buttonsRect.reduced(6, 2);
        auto row1 = buttonsArea.removeFromTop(24);
        if (meterPreButton.isVisible()) {
            mute.setBounds(row1.removeFromLeft(row1.getWidth() / 2).reduced(1, 0));
            meterPreButton.setBounds(row1.reduced(1, 0));
        } else {
            mute.setBounds(row1.reduced(1, 0));
            meterPreButton.setBounds(0, 0, 0, 0);
        }
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(24).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        detail::paintLatencyOverlay(g, fx.getBounds(), fxLatency);
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Reverb"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Return"), juce::dontSendNotification);
        footerName = TRANS("Shared Reverb");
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
        fx.setTooltip(TRANS("Open shared reverb setup"));
        updateFxLatencyBadge(0, 0.0, false);
        fader.setTitle(TRANS("Shared reverb wet level"));
        timerCallback();
        repaint();
    }

private:
    class ReverbEditorWindow final : public juce::DocumentWindow
    {
    public:
        explicit ReverbEditorWindow(const juce::String& title)
            : juce::DocumentWindow(title, roomstyle::inkBg, closeButton)
        {
            setUsingNativeTitleBar(true);
            setAlwaysOnTop(true);
        }

        ~ReverbEditorWindow() override
        {
            clearContentComponent();
        }

        void closeButtonPressed() override { setVisible(false); }
    };

    void openSharedReverbPluginEditor()
    {
        processor.showSharedReverbPluginEditor([](auto& plugin) {
            auto* content = plugin.hasEditor() ? plugin.createEditorIfNeeded() : nullptr;
            if (!content)
                content = new juce::GenericAudioProcessorEditor(plugin);
            auto editor = std::make_unique<ReverbEditorWindow>(plugin.getName());
            editor->setResizable(content->isResizable(), false);
            editor->setContentOwned(content, true);
            editor->centreWithSize(editor->getWidth(), editor->getHeight());
            return editor;
        });
    }

    void openReverbPicker(juce::Component& anchor)
    {
        const auto currentId = processor.getSharedReverbPluginIdentifier();
        const auto actionText = processor.hasSharedReverbPlugin() ? TRANS("Replace") : TRANS("Load");
        juce::Component::SafePointer<SharedReverbStrip> safe(this);
        roomplugins::InlinePickerPopover::show(
            anchor,
            TRANS("Shared Reverb Plugin"),
            true,
            currentId,
            [safe](const juce::PluginDescription& desc,
                   std::shared_ptr<juce::AudioPluginFormatManager> formats,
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
                    formats->addDefaultFormats();
                }
                formats->createPluginInstanceAsync(
                    desc, sampleRate, blockSize,
                    [safe, formats, desc, done = std::move(done)](
                        std::unique_ptr<juce::AudioPluginInstance> plugin,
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
                        safe->timerCallback();
                        if (done)
                            done({});
                    });
            },
            actionText);
    }

    void handleHostButton()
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
            hostButton,
            processor.getSharedReverbPluginName(),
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

    void showReverbContextMenu(juce::Point<int> screenPos)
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
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea({ screenPos.x, screenPos.y, 1, 1 }),
            [safe, wasBypassed](int result) {
                if (!safe || result == 0)
                    return;
                switch (result) {
                    case 1:
                        safe->openSharedReverbPluginEditor();
                        break;
                    case 2: {
                        auto* proc = &safe->processor;
                        auto strip = safe;
                        auto apply = [proc, strip](bool v) {
                            proc->setSharedReverbBypassed(v);
                            if (strip)
                                strip->timerCallback();
                        };
                        roomundo::performScalarChange(proc->getUndoManager(),
                            TRANS("Bypass Shared Reverb"),
                            [apply, target = !wasBypassed] { apply(target); },
                            [apply, old = wasBypassed] { apply(old); });
                        break;
                    }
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
                        safe->timerCallback();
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

    void timerCallback() override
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
        if (reverbSlot.occupied != hasPlugin
            || reverbSlot.bypassed != bypassed
            || reverbSlot.pluginName != pluginName
            || reverbSlot.editorOpen != editorOpen
            || reverbSlot.latencySamples != latencySamples
            || reverbSlot.sampleRate != sampleRate) {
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
            statusText = bypassed
                ? TRANS("Hosting") + juce::String::fromUTF8(" \xC2\xB7 ") + TRANS("Bypassed")
                : TRANS("Hosting");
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
        sendsHeaderLabel.setText(hosting ? TRANS("Host Send") : TRANS("Status"),
                                 juce::dontSendNotification);
        sendMuteButton.setVisible(hosting);
        preFaderButton.setVisible(hosting);
        listenerStatus.setVisible(!hosting);
        if (hosting) {
            sendMuteButton.setToggleState(processor.isSharedReverbSendMuted(), juce::dontSendNotification);
            preFaderButton.setToggleState(processor.isSharedReverbPreFader(), juce::dontSendNotification);
        } else {
            listenerStatus.setText(hostName.isNotEmpty()
                                       ? TRANS("Receiving")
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

    void syncMeterSource()
    {
        const bool usePreFaderMeter = processor.isSharedReverbHosting() && meterPreButton.getToggleState();
        if (meterSourceBound && usePreFaderMeter == preFaderMeterActive)
            return;
        preFaderMeterActive = usePreFaderMeter;
        meterSourceBound = true;
        meter.setMeterSource(usePreFaderMeter ? &processor.getSharedReverbSendMeterSource()
                                              : &processor.getSharedReverbReturnMeterSource(), 2);
    }

    void updateFxLatencyBadge(int samples, double sampleRate, bool force)
    {
        const auto next = detail::latencyBadgeFor(samples, sampleRate);
        const bool changed = force
                          || next.samples != fxLatency.samples
                          || next.warn != fxLatency.warn
                          || next.high != fxLatency.high
                          || next.sampleRate != fxLatency.sampleRate;
        fxLatency = next;
        const auto tip = detail::fxTooltipWithLatency(TRANS("Open shared reverb setup"), fxLatency);
        if (fx.getTooltip() != tip)
            fx.setTooltip(tip);
        if (changed)
            repaint(fx.getBounds());
    }

    SonobusAudioProcessor& processor;
    std::function<void()> openSharedReverb;
    detail::LatencyBadgeInfo fxLatency;
    AddIcon addButton;
    InsertSlotRow reverbSlot;
    juce::Label status;
    StudioButton hostButton { {}, console::blue };
    StudioButton sendMuteButton { {}, console::amberSolo };
    StudioButton preFaderButton { {}, console::amberSolo };
    juce::Label listenerStatus;
    StudioButton mute { "M", console::redMute };
    StudioButton meterPreButton { "PRE", console::amberSolo };
    StudioButton fx { "FX", console::blue };
    bool preFaderMeterActive = false;
    bool meterSourceBound = false;
};

// ---------------------------------------------------------------------------
// MasterLimiterPanel: popover content for the built-in configurable limiter
// ---------------------------------------------------------------------------
class MasterLimiterPanel final : public juce::Component, private juce::Timer
{
public:
    explicit MasterLimiterPanel(SonobusAudioProcessor& p) : processor(p)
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
            const bool oldState = !newState;
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
            auto apply = [proc, safe](bool v) {
                proc->setMasterLimiterEnabled(v);
                if (safe) {
                    if (safe->enableButton.getToggleState() != v)
                        safe->enableButton.setToggleState(v, juce::dontSendNotification);
                    if (safe->onChanged)
                        safe->onChanged();
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Soft Limiter"),
                [apply, newState] { apply(newState); },
                [apply, oldState] { apply(oldState); });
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
        threshold.onDragStart = [this] { thresholdDragStart = threshold.getValue(); };
        threshold.onValueChange = [this] {
            if (syncing)
                return;
            const double v = threshold.getValue();
            processor.setMasterLimiterThresholdDb((float)v);
            if (onChanged)
                onChanged();
            if (thresholdDragStart.has_value())
                return;
            if (std::abs(v - thresholdCommitted) > 0.001) {
                const double oldValue = thresholdCommitted;
                auto* proc = &processor;
                auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
                auto apply = [proc, safe](double target) {
                    proc->setMasterLimiterThresholdDb((float)target);
                    if (safe) {
                        const double actual = proc->getMasterLimiterThresholdDb();
                        safe->syncing = true;
                        safe->threshold.setValue(actual, juce::dontSendNotification);
                        safe->syncing = false;
                        safe->thresholdCommitted = actual;
                        if (safe->onChanged)
                            safe->onChanged();
                    }
                };
                roomundo::performScalarChange(proc->getUndoManager(), TRANS("Limiter Threshold"),
                    [apply, v] { apply(v); },
                    [apply, oldValue] { apply(oldValue); });
            }
        };
        threshold.onDragEnd = [this] {
            if (!thresholdDragStart.has_value())
                return;
            const double start = *thresholdDragStart;
            thresholdDragStart.reset();
            const double end = threshold.getValue();
            if (std::abs(end - start) <= 0.001)
                return;
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
            auto apply = [proc, safe](double target) {
                proc->setMasterLimiterThresholdDb((float)target);
                if (safe) {
                    const double actual = proc->getMasterLimiterThresholdDb();
                    safe->syncing = true;
                    safe->threshold.setValue(actual, juce::dontSendNotification);
                    safe->syncing = false;
                    safe->thresholdCommitted = actual;
                    if (safe->onChanged)
                        safe->onChanged();
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Limiter Threshold"),
                [apply, end] { apply(end); },
                [apply, start] { apply(start); });
        };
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
        ceiling.onDragStart = [this] { ceilingDragStart = ceiling.getValue(); };
        ceiling.onValueChange = [this] {
            if (syncing)
                return;
            const double v = ceiling.getValue();
            processor.setMasterLimiterCeilingDb((float)v);
            if (onChanged)
                onChanged();
            if (ceilingDragStart.has_value())
                return;
            if (std::abs(v - ceilingCommitted) > 0.001) {
                const double oldValue = ceilingCommitted;
                auto* proc = &processor;
                auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
                auto apply = [proc, safe](double target) {
                    proc->setMasterLimiterCeilingDb((float)target);
                    if (safe) {
                        const double actual = proc->getMasterLimiterCeilingDb();
                        safe->syncing = true;
                        safe->ceiling.setValue(actual, juce::dontSendNotification);
                        safe->syncing = false;
                        safe->ceilingCommitted = actual;
                        if (safe->onChanged)
                            safe->onChanged();
                    }
                };
                roomundo::performScalarChange(proc->getUndoManager(), TRANS("Limiter Ceiling"),
                    [apply, v] { apply(v); },
                    [apply, oldValue] { apply(oldValue); });
            }
        };
        ceiling.onDragEnd = [this] {
            if (!ceilingDragStart.has_value())
                return;
            const double start = *ceilingDragStart;
            ceilingDragStart.reset();
            const double end = ceiling.getValue();
            if (std::abs(end - start) <= 0.001)
                return;
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
            auto apply = [proc, safe](double target) {
                proc->setMasterLimiterCeilingDb((float)target);
                if (safe) {
                    const double actual = proc->getMasterLimiterCeilingDb();
                    safe->syncing = true;
                    safe->ceiling.setValue(actual, juce::dontSendNotification);
                    safe->syncing = false;
                    safe->ceilingCommitted = actual;
                    if (safe->onChanged)
                        safe->onChanged();
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Limiter Ceiling"),
                [apply, end] { apply(end); },
                [apply, start] { apply(start); });
        };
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
            const float oldT = processor.getMasterLimiterThresholdDb();
            const float oldC = processor.getMasterLimiterCeilingDb();
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterLimiterPanel>(this);
            auto apply = [proc, safe](float t, float c) {
                proc->setMasterLimiterThresholdDb(t);
                proc->setMasterLimiterCeilingDb(c);
                if (safe) {
                    safe->syncFromProcessor();
                    if (safe->onChanged)
                        safe->onChanged();
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Reset Limiter Defaults"),
                [apply] { apply(-1.0f, -0.2f); },
                [apply, oldT, oldC] { apply(oldT, oldC); });
        };
        addAndMakeVisible(resetButton);

        setSize(320, 204);
        startTimerHz(20);
        syncFromProcessor();
    }

    ~MasterLimiterPanel() override
    {
        stopTimer();
    }

    std::function<void()> onChanged;

    void paint(juce::Graphics& g) override
    {
        g.fillAll(console::stripSurface);
        g.setColour(console::border);
        g.drawRect(getLocalBounds());
    }

    void resized() override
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

private:
    void timerCallback() override { syncFromProcessor(); }

    void syncFromProcessor()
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
        const juce::String preText = pre <= -90.0f ? juce::String("-inf") : juce::String(pre, 1);
        prePeakLabel.setText(TRANS("Pre-Peak") + ": " + preText + " dB", juce::dontSendNotification);
        grLabel.setText("GR: " + juce::String(gr, 1) + " dB", juce::dontSendNotification);
    }

    SonobusAudioProcessor& processor;
    juce::Label title, thresholdLabel, ceilingLabel, prePeakLabel, grLabel;
    juce::TextButton enableButton, resetButton;
    juce::Slider threshold, ceiling;
    std::optional<double> thresholdDragStart, ceilingDragStart;
    double thresholdCommitted = -1.0, ceilingCommitted = -0.2;
    bool syncing = false;
};

// ---------------------------------------------------------------------------
// MasterStrip: Pre-Limiter + Post-Limiter insert racks, Soft Limiter module,
// GR/CLIP metering and INT LUFS readout.
// ---------------------------------------------------------------------------
class MasterStrip final : public StripBase, private juce::Timer
{
public:
    static constexpr int width = 148;

    explicit MasterStrip(SonobusAudioProcessor& p,
                         std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {})
        : StripBase(juce::Colour(0xffb83c45), width),
          processor(p),
          openInsertsFn(std::move(openInsertsFnIn)),
          preRack(p.getMasterPreInsert(), "Master Pre"),
          postRack(p.getMasterPostInsert(), "Master Post")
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
        detail::wireInsertRackUndo(preRack, processor, preTarget,
            [safe = juce::Component::SafePointer<MasterStrip>(this)] {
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
            const bool oldState = !newState;
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setMasterLimiterEnabled(v);
                if (safe) {
                    if (safe->limiterPower.getToggleState() != v)
                        safe->limiterPower.setToggleState(v, juce::dontSendNotification);
                    safe->updateLimiterSummary();
                    safe->repaint();
                }
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Soft Limiter"),
                [apply, newState] { apply(newState); },
                [apply, oldState] { apply(oldState); });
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
            const bool oldStream = !newStream;
            if (newStream == (processor.getMasterInsertTarget() == SonobusAudioProcessor::MasterInsertTarget::StreamMix)) {
                syncMasterControls();
                return;
            }
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterStrip>(this);
            auto apply = [proc, safe](bool stream) {
                proc->setMasterInsertTarget(stream
                    ? SonobusAudioProcessor::MasterInsertTarget::StreamMix
                    : SonobusAudioProcessor::MasterInsertTarget::LocalOutput);
                if (safe)
                    safe->syncMasterControls();
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Master Insert Target"),
                [apply, newStream] { apply(newStream); },
                [apply, oldStream] { apply(oldStream); });
        };
        addAndMakeVisible(targetButton);

        monButton.setButtonText("MON");
        monButton.setTooltip(TRANS("Monitor Stream Master"));
        monButton.onClick = [this] {
            const bool newState = monButton.getToggleState();
            const bool oldState = !newState;
            auto* proc = &processor;
            auto safe = juce::Component::SafePointer<MasterStrip>(this);
            auto apply = [proc, safe](bool v) {
                proc->setMasterMonitorStreamMixEnabled(v);
                if (safe)
                    safe->syncMasterControls();
            };
            roomundo::performScalarChange(proc->getUndoManager(), TRANS("Monitor Stream Master"),
                [apply, newState] { apply(newState); },
                [apply, oldState] { apply(oldState); });
        };
        addAndMakeVisible(monButton);

        mute.setButtonText("M");
        mute.setTooltip(TRANS("Main Receive Mute"));
        muteAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            p.getValueTreeState(), SonobusAudioProcessor::paramMainRecvMute, mute);
        mute.onClick = [this] { processor.getUndoManager().beginNewTransaction(TRANS("Main Receive Mute")); };
        addAndMakeVisible(mute);

        fx.setButtonText("FX");
        fx.setClickingTogglesState(false);
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fx.onClick = [this] { openInsertWindow(); };
        addAndMakeVisible(fx);

        panBar.setEnabled(false);
        fader.setRange(0.0, 2.0);
        fader.setSkewFactor(0.4);
        fader.setDoubleClickReturnValue(true, 1.0);
        fader.setTitle(TRANS("Output Level"));
        fader.onDragStart = [this] {
            processor.getUndoManager().beginNewTransaction(TRANS("Output Level"));
        };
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
        startTimerHz(20);
        timerCallback();
    }

    ~MasterStrip() override
    {
        stopTimer();
        insertWindow.reset();
    }

    void layoutContent() override
    {
        insertHeaderLabel.setBounds(insertHeaderRect.getX() + 8, insertHeaderRect.getY(),
                                    juce::jmax(0, insertHeaderRect.getWidth() - 16), bands::insertHeader);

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

        sendsHeaderLabel.setBounds(sendsHeaderRect.getX() + 6, sendsHeaderRect.getY(),
                                   juce::jmax(0, sendsHeaderRect.getWidth() - 38), bands::sendsHeader);
        limiterPower.setBounds(sendsHeaderRect.getRight() - 27, sendsHeaderRect.getCentreY() - 12, 24, 24);

        auto sw = sendsWellRect.reduced(6, 4);
        limiterSummary.setBounds(sw.removeFromTop(24));
        sw.removeFromTop(4);
        auto row2 = sw.removeFromTop(24);
        const int half = juce::jmax(0, (row2.getWidth() - 4) / 2);
        targetButton.setBounds(row2.removeFromLeft(half));
        row2.removeFromLeft(4);
        monButton.setBounds(row2);

        auto buttonsArea = buttonsRect.reduced(6, 2);
        mute.setBounds(buttonsArea.removeFromTop(24).reduced(1, 0));
        buttonsArea.removeFromTop(2);
        fx.setBounds(buttonsArea.removeFromTop(24).reduced(1, 0));
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        detail::paintLatencyOverlay(g, fx.getBounds(), fxLatency);
    }

public:
    void refreshLocalizedText() override
    {
        StripBase::refreshLocalizedText();
        insertHeaderLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        sendsHeaderLabel.setText(TRANS("Soft Limiter"), juce::dontSendNotification);
        routingLabel.setText(TRANS("Main Out"), juce::dontSendNotification);
        footerName = TRANS("Master");
        preLabel.setText("PRE", juce::dontSendNotification);
        postLabel.setText("POST", juce::dontSendNotification);
        preAddButton.setTooltip(TRANS("Add insert plugin"));
        postAddButton.setTooltip(TRANS("Add insert plugin"));
        limiterPower.setTooltip(TRANS("Enable Soft Limiter"));
        limiterSummary.setTooltip(TRANS("Limiter Threshold / Ceiling"));
        targetButton.setTooltip(TRANS("Master Insert Target"));
        monButton.setTooltip(TRANS("Monitor Stream Master"));
        mute.setTooltip(TRANS("Main Receive Mute"));
        fx.setTooltip(TRANS("Channel presets & insert chain"));
        fader.setTitle(TRANS("Output Level"));
        preRack.refreshLocalizedText();
        postRack.refreshLocalizedText();
        updateFxLatencyBadge();
        syncMasterControls();
        updateRackHeaderLabels();
        if (insertWindow) {
            insertWindow->setName(TRANS("Master") + " - " + TRANS("Inserts"));
            if (auto* view = dynamic_cast<roompeerreceive::View*>(insertWindow->getContentComponent()))
                view->refreshLocalizedText();
        }
        repaint();
    }

private:
    void updateLimiterSummary()
    {
        const float t = processor.getMasterLimiterThresholdDb();
        const float c = processor.getMasterLimiterCeilingDb();
        limiterSummary.setButtonText(juce::String(t, 1) + " / " + juce::String(c, 1) + " dB");
    }

    void syncMasterControls()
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
    }

    void updateRackHeaderLabels()
    {
        auto apply = [](juce::Label& label, const juce::String& base,
                        const detail::LatencyBadgeInfo& info) {
            if (!info.warn && !info.high) {
                label.setText(base, juce::dontSendNotification);
                label.setColour(juce::Label::textColourId, console::textDim);
                label.setTooltip(base);
                return;
            }
            const double ms = (double)info.samples * 1000.0 / info.sampleRate;
            label.setText(base + " " + juce::String(ms, 1) + "ms", juce::dontSendNotification);
            label.setColour(juce::Label::textColourId,
                            info.high ? console::latencyHigh : console::latencyWarn);
            label.setTooltip(TRANS("Latency") + ": " + juce::String(ms, 2) + " ms ("
                             + juce::String(info.samples) + " " + TRANS("samples") + ")");
        };
        const auto preInfo = detail::latencyBadgeFor(preRack.getMaxActiveLatencySamples(),
                                                     preRack.getLastSampleRate());
        const auto postInfo = detail::latencyBadgeFor(postRack.getMaxActiveLatencySamples(),
                                                      postRack.getLastSampleRate());
        apply(preLabel, "PRE", preInfo);
        apply(postLabel, "POST", postInfo);
    }

    void updateFxLatencyBadge()
    {
        const int samples = juce::jmax(preRack.getMaxActiveLatencySamples(),
                                       postRack.getMaxActiveLatencySamples());
        const double sr = preRack.getLastSampleRate() > 0.0 ? preRack.getLastSampleRate()
                                                            : postRack.getLastSampleRate();
        const auto next = detail::latencyBadgeFor(samples, sr);
        const bool changed = next.samples != fxLatency.samples
                          || next.warn != fxLatency.warn
                          || next.high != fxLatency.high
                          || next.sampleRate != fxLatency.sampleRate;
        fxLatency = next;
        const auto tip = detail::fxTooltipWithLatency(TRANS("Channel presets & insert chain"), fxLatency);
        if (fx.getTooltip() != tip)
            fx.setTooltip(tip);
        if (changed)
            repaint(fx.getBounds());
    }

    void openLimiterPanel()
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

    void openInsertWindow()
    {
        if (openInsertsFn) {
            openInsertsFn(processor.getMasterInsert(), TRANS("Master"));
            return;
        }
        if (!insertWindow) {
            insertWindow = std::make_unique<roompeerreceive::Window>(TRANS("Master") + " - " + TRANS("Inserts"));
            insertWindow->setContentOwned(new roompeerreceive::View(processor.getMasterInsert(), TRANS("Master"),
                                                                   roompeerreceive::View::masterScopeKey()), true);
            insertWindow->centreWithSize(insertWindow->getWidth(), insertWindow->getHeight());
        }
        insertWindow->setVisible(true);
        insertWindow->toFront(true);
    }

public:
    void refresh()
    {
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

private:
    void timerCallback() override
    {
        lufsPlate.setIntegratedLufs(processor.getOutputIntegratedLufs());
        if (isShowing())
            refresh();
    }

    SonobusAudioProcessor& processor;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::unique_ptr<roompeerreceive::Window> insertWindow;
    InsertRack preRack, postRack;
    juce::Label preLabel, postLabel;
    AddIcon preAddButton, postAddButton;
    PowerIcon limiterPower;
    juce::TextButton limiterSummary;
    StudioButton targetButton { "Stream", console::blue };
    StudioButton monButton { "MON", console::amberSolo };
    StudioButton mute { "M", console::redMute };
    StudioButton fx { "FX", console::blue };
    detail::LatencyBadgeInfo fxLatency;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> muteAttach;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> wetAttach;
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
    InputBayResizer()
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        setCollapsed(false);
    }

    void setCollapsed(bool c)
    {
        collapsed = c;
        const auto tip = collapsed ? TRANS("Expand Input Meters")
                                   : TRANS("Resize or collapse Input Meters");
        setTooltip(tip);
        setTitle(tip);
        setMouseCursor(collapsed ? juce::MouseCursor::PointingHandCursor
                                 : juce::MouseCursor::LeftRightResizeCursor);
        repaint();
    }

    bool isCollapsed() const { return collapsed; }

    std::function<void()> onDragStart;
    std::function<void(int)> onDragDelta;
    std::function<void(int)> onStep;
    std::function<void()> onReset;
    std::function<void()> onClickToggle;

    void mouseEnter(const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent&) override { hovered = false; repaint(); }
    void mouseDown(const juce::MouseEvent&) override
    {
        dragged = false;
        if (onDragStart)
            onDragStart();
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (std::abs(e.getDistanceFromDragStartX()) >= 4)
            dragged = true;
        if (onDragDelta)
            onDragDelta(e.getDistanceFromDragStartX());
    }
    void mouseUp(const juce::MouseEvent&) override
    {
        if (!dragged && collapsed && onClickToggle)
            onClickToggle();
    }
    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (onReset)
            onReset();
    }
    bool keyPressed(const juce::KeyPress& key) override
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
    void paint(juce::Graphics& g) override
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
            g.strokePath(chevron, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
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
    HorizontalInsertDivider()
    {
        setWantsKeyboardFocus(true);
        setMouseClickGrabsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        setTitle(TRANS("Resize Inserts Height"));
        setTooltip(TRANS("Resize Inserts Height"));
    }

    std::function<void()> onDragStart;
    std::function<void(int)> onDragDelta;
    std::function<void(int)> onStep;
    std::function<void()> onReset;

    void mouseEnter(const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent&) override { hovered = false; repaint(); }
    void mouseDown(const juce::MouseEvent&) override
    {
        if (onDragStart)
            onDragStart();
    }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (onDragDelta)
            onDragDelta(e.getDistanceFromDragStartY());
    }
    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (onReset)
            onReset();
    }
    bool keyPressed(const juce::KeyPress& key) override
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
    void paint(juce::Graphics& g) override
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

private:
    bool hovered = false;
};

// ---------------------------------------------------------------------------
// View: pinned input bay + resizer + scrollable peer bay + divider + pinned
// right bus bay, with a 32px Live Smooth / Undo / insert-height toolbar.
// ---------------------------------------------------------------------------
class View final : public juce::Component,
                   public juce::DragAndDropContainer,
                   private juce::Timer
{
public:
    static constexpr int toolbarHeight = 32;
    static constexpr int defaultInputBayWidth = 116;
    static constexpr int busWidth = 12 + MetronomeStrip::width + 5 + SharedReverbStrip::width + 5 + MasterStrip::width;
    static constexpr int embeddedMinWidth = LocalInputsStrip::collapsedWidth + 6 + busWidth + 4 + 5 + SelfStreamStrip::width + 5;

    explicit View(SonobusAudioProcessor& p, std::function<void()> openSharedReverbFn = {},
                  std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFnIn = {},
                  std::function<juce::StringArray()> getInputChannelNamesFnIn = {})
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
                : (inputsStrip && inputsStrip->getWidth() > 0
                       ? inputsStrip->getWidth()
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
            processor.setMixerInputBayWidth(inputsStrip ? inputsStrip->getPreferredWidth()
                                                        : defaultInputBayWidth);
            resized();
        };

        viewport.setViewedComponent(&desk, false);
        viewport.setScrollBarsShown(false, true, false, false);
        viewport.setScrollBarThickness(10);
        addAndMakeVisible(viewport);
        selfStrip = std::make_unique<SelfStreamStrip>(processor, openInsertsFn);
        desk.addAndMakeVisible(*selfStrip);
        metStrip = std::make_unique<MetronomeStrip>(processor);
        reverbStrip = std::make_unique<SharedReverbStrip>(processor, std::move(openSharedReverbFn));
        masterStrip = std::make_unique<MasterStrip>(processor, openInsertsFn);
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            busBay.addAndMakeVisible(*strip);
        addAndMakeVisible(busBay);

        addAndMakeVisible(insertDivider);
        insertDivider.onDragStart = [this] {
            dividerDragStartHeight = selfStrip ? selfStrip->getInsertWellHeight()
                                               : processor.getMixerInsertWellHeight();
        };
        insertDivider.onDragDelta = [this](int dy) {
            setInsertWellHeight(dividerDragStartHeight + dy);
        };
        insertDivider.onStep = [this](int dir) {
            setInsertWellHeight(currentInsertWellHeight() + dir * 12);
        };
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

        undoButton.setButtonText(TRANS("Undo"));
        undoButton.onClick = [this] {
            processor.getUndoManager().undo();
            refresh();
        };
        addAndMakeVisible(undoButton);
        redoButton.setButtonText(TRANS("Redo"));
        redoButton.onClick = [this] {
            processor.getUndoManager().redo();
            refresh();
        };
        addAndMakeVisible(redoButton);

        insertHeightDown.setButtonText("-");
        insertHeightDown.setTooltip(TRANS("Decrease Inserts Height"));
        insertHeightDown.setTitle(TRANS("Decrease Inserts Height"));
        insertHeightDown.onClick = [this] { setInsertWellHeight(currentInsertWellHeight() - 12); };
        addAndMakeVisible(insertHeightDown);
        insertHeightUp.setButtonText("+");
        insertHeightUp.setTooltip(TRANS("Increase Inserts Height"));
        insertHeightUp.setTitle(TRANS("Increase Inserts Height"));
        insertHeightUp.onClick = [this] { setInsertWellHeight(currentInsertWellHeight() + 12); };
        addAndMakeVisible(insertHeightUp);

        applyInsertWellHeight(juce::jlimit(bands::insertWellMin, 420, processor.getMixerInsertWellHeight()));
        applyLiveSmoothSettings();
        refresh();
        // No fixed size is forced here: when embedded in a parent Component the
        // parent assigns the bounds and resized() lays everything out inside them.
        if (getWidth() == 0 || getHeight() == 0)
            setSize(820, 610);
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
        if (inputsStrip)
            inputsStrip->refreshLocalizedText();
        selfStrip->refreshLocalizedText();
        for (const auto& strip : strips)
            strip->refreshLocalizedText();
        for (auto* strip : { (StripBase*)metStrip.get(), (StripBase*)reverbStrip.get(), (StripBase*)masterStrip.get() })
            strip->refreshLocalizedText();
        liveSmoothButton.setButtonText(TRANS("Live Smooth"));
        liveSmoothButton.setTooltip(TRANS("Live Smooth glides fader changes to prevent accidental jumps"));
        smoothDurationBox.setTitle(TRANS("Smooth Time"));
        smoothDurationBox.setTooltip(TRANS("Smooth Time"));
        undoButton.setButtonText(TRANS("Undo"));
        redoButton.setButtonText(TRANS("Redo"));
        insertHeightDown.setTooltip(TRANS("Decrease Inserts Height"));
        insertHeightDown.setTitle(TRANS("Decrease Inserts Height"));
        insertHeightUp.setTooltip(TRANS("Increase Inserts Height"));
        insertHeightUp.setTitle(TRANS("Increase Inserts Height"));
        insertDivider.setTooltip(TRANS("Resize Inserts Height"));
        insertDivider.setTitle(TRANS("Resize Inserts Height"));
        inputBayResizer.setCollapsed(inputsStrip && inputsStrip->isCollapsed());
        syncToolbarFromProcessor();
        repaint();
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey) {
            if (!isAnyGhostGliding())
                return false;
            cancelAllGhostGlides();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics& g) override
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

    void resized() override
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

        auto busArea = area.removeFromRight(busWidth);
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

private:
    int maxInputBayWidth() const
    {
        const int resizerW = (inputsStrip && !inputsStrip->isCollapsed()) ? 6 : 0;
        // collapsed input bay leaves the 12px drawer tab on the far left
        const int reserved = busWidth + 4 + resizerW + (SelfStreamStrip::width + 16);
        return juce::jmin(280, juce::jmax(68, getWidth() - reserved));
    }

    bool isAnyGhostGliding() const
    {
        auto gliding = [](const StripBase* strip) { return strip && strip->fader.isGhostGliding(); };
        if (gliding(selfStrip.get()))
            return true;
        for (const auto& strip : strips)
            if (gliding(strip.get()))
                return true;
        return gliding(metStrip.get()) || gliding(reverbStrip.get()) || gliding(masterStrip.get());
    }

    void timerCallback() override
    {
        if (isShowing())
            refresh();
    }

    void refresh()
    {
        const int inputCount = processor.getMixerInputChannelCount();
        const bool showInputs = inputCount >= 1;
        if (inputCount != lastInputCount || showInputs != hasActiveInputs) {
            lastInputCount = inputCount;
            hasActiveInputs = showInputs;
            inputsStrip->syncChannelCount(inputCount);
            resized();
        }
        const auto peers = processor.getMixerPeers();
        if (peers.size() == strips.size() &&
            std::equal(peers.begin(), peers.end(), strips.begin(), [](const auto& peer, const auto& strip) {
                return strip->matches(peer);
            })) {
            for (size_t i = 0; i < peers.size(); ++i)
                strips[i]->refresh(peers[i], (int)i);
        } else {
            std::vector<std::unique_ptr<PeerStrip>> ordered;
            for (size_t i = 0; i < peers.size(); ++i) {
                const auto& peer = peers[i];
                auto existing = std::find_if(strips.begin(), strips.end(), [&](const auto& strip) {
                    return strip && strip->matches(peer);
                });
                if (existing != strips.end()) {
                    ordered.push_back(std::move(*existing));
                } else {
                    auto newStrip = std::make_unique<PeerStrip>(processor, peer, openInsertsFn);
                    newStrip->setCustomInsertWellHeight(processor.getMixerInsertWellHeight());
                    newStrip->fader.setLiveSmoothEnabled(processor.isMixerLiveSmoothEnabled());
                    newStrip->fader.setLiveSmoothDurationMs(processor.getMixerLiveSmoothDurationMs());
                    newStrip->fader.setSnapToMousePreference(processor.getSlidersSnapToMousePosition());
                    desk.addAndMakeVisible(*newStrip);
                    ordered.push_back(std::move(newStrip));
                }
                ordered.back()->refresh(peer, (int)i);
            }
            strips = std::move(ordered);
            layoutDesk();
        }
        if (masterStrip)
            masterStrip->refresh();
        applyLiveSmoothSettings();
        syncToolbarFromProcessor();
    }

    void layoutToolbar(juce::Rectangle<int> toolbarArea)
    {
        int x = 8;
        const int y = toolbarArea.getY() + 4;
        const int h = 24;
        liveSmoothButton.setBounds(x, y, 106, h);
        x += 110;
        smoothDurationBox.setBounds(x, y, 74, h);
        x += 82;
        undoButton.setBounds(x, y, 58, h);
        x += 62;
        redoButton.setBounds(x, y, 58, h);
        x += 70;
        insertHeightDown.setBounds(x, y, 24, h);
        x += 26;
        insertHeightUp.setBounds(x, y, 24, h);
    }

    void applyLiveSmoothSettings()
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
        apply(reverbStrip.get());
        apply(masterStrip.get());
    }

    void syncToolbarFromProcessor()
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
    }

    int currentInsertWellHeight() const
    {
        return selfStrip ? selfStrip->getInsertWellHeight() : processor.getMixerInsertWellHeight();
    }

    void setInsertWellHeight(int h)
    {
        h = juce::jlimit(bands::insertWellMin, 420, h);
        processor.setMixerInsertWellHeight(h);
        applyInsertWellHeight(h);
    }

    void applyInsertWellHeight(int h)
    {
        auto apply = [h](StripBase* strip) {
            if (!strip)
                return;
            strip->setCustomInsertWellHeight(h);
            strip->resized();
        };
        apply(selfStrip.get());
        for (const auto& strip : strips)
            apply(strip.get());
        apply(metStrip.get());
        apply(reverbStrip.get());
        apply(masterStrip.get());
        layoutInsertDivider();
    }

    void layoutInsertDivider()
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

    void cancelAllGhostGlides()
    {
        auto cancel = [](StripBase* strip) {
            if (strip)
                strip->fader.cancelGhostGlide();
        };
        cancel(selfStrip.get());
        for (const auto& strip : strips)
            cancel(strip.get());
        cancel(metStrip.get());
        cancel(reverbStrip.get());
        cancel(masterStrip.get());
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
        constexpr int gap = 5;
        // the 'You (Stream)' strip is always pinned at the far left of the
        // console, ahead of every peer strip, even with zero remote peers
        const int contentWidth = gap + SelfStreamStrip::width + gap
                               + (int)strips.size() * (PeerStrip::width + gap);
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
        constexpr int padding = 6;
        constexpr int gap = 5;
        const int deskContentWidth = gap + SelfStreamStrip::width + gap
                                   + (int)strips.size() * (PeerStrip::width + gap);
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
    std::unique_ptr<LocalInputsStrip> inputsStrip;
    std::unique_ptr<MetronomeStrip> metStrip;
    std::unique_ptr<SharedReverbStrip> reverbStrip;
    std::unique_ptr<MasterStrip> masterStrip;
    InputBayResizer inputBayResizer;
    HorizontalInsertDivider insertDivider;
    StudioButton liveSmoothButton { "Live Smooth", console::ghostAccent };
    juce::ComboBox smoothDurationBox;
    juce::TextButton undoButton, redoButton, insertHeightDown, insertHeightUp;
    std::vector<std::unique_ptr<PeerStrip>> strips;
    std::function<void(std::weak_ptr<roompeerreceive::Insert>, const juce::String&)> openInsertsFn;
    std::function<juce::StringArray()> getInputChannelNamesFn;
    int dividerX = 0;
    int lastInputCount = -1;
    bool hasActiveInputs = false;
    int inputResizeStartWidth = defaultInputBayWidth;
    bool inputResizeStartCollapsed = false;
    int dividerDragStartHeight = bands::insertWell;
};
} // namespace roommixer
