#pragma once

// Undo/Redo actions and pure state helpers for the SonoRoom console mixer.
// Header-only so both the mixer UI and lightweight unit tests can use it.

#include "RoomEffectPresets.h"
#include <juce_data_structures/juce_data_structures.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace roomundo
{
// ---------------------------------------------------------------------------
// Latency classification shared by the insert rack UI and tests.
// ---------------------------------------------------------------------------
enum class LatencyTier { None, Warn, High };

inline LatencyTier classifyLatency(int latencySamples, double sampleRate) noexcept
{
    if (latencySamples <= 0)
        return LatencyTier::None;
    if (sampleRate > 0.0
        && (static_cast<double>(latencySamples) * 1000.0 / sampleRate) >= 10.0)
        return LatencyTier::High;
    return LatencyTier::Warn;
}

// ---------------------------------------------------------------------------
// GhostFaderModel: pure state machine for the StudioFader live-smooth glide.
// Normalised values are always in [0, 1] where 1 is the top of the fader.
// ---------------------------------------------------------------------------
struct GhostFaderModel
{
    bool enabled = false;
    int durationMs = 1500;
    bool gliding = false;
    double currentNorm = 0.0;
    double targetNorm = 0.0;
    double startNorm = 0.0;
    double elapsedMs = 0.0;

    void setTarget(double currentNormalized, double targetNormalized)
    {
        const double cur = juce::jlimit(0.0, 1.0, currentNormalized);
        const double tgt = juce::jlimit(0.0, 1.0, targetNormalized);
        currentNorm = cur;
        targetNorm = tgt;
        if (!enabled || durationMs <= 0 || std::abs(tgt - cur) < 1.0e-9) {
            currentNorm = tgt;
            startNorm = tgt;
            elapsedMs = 0.0;
            gliding = false;
            return;
        }
        startNorm = cur;
        elapsedMs = 0.0;
        gliding = true;
    }

    double advance(double dtMs)
    {
        if (!gliding)
            return currentNorm;
        if (dtMs > 0.0)
            elapsedMs += dtMs;
        if (durationMs <= 0 || elapsedMs >= static_cast<double>(durationMs)) {
            currentNorm = targetNorm;
            elapsedMs = static_cast<double>(juce::jmax(0, durationMs));
            gliding = false;
            return currentNorm;
        }
        const double t = juce::jlimit(0.0, 1.0, elapsedMs / static_cast<double>(durationMs));
        const double eased = 1.0 - std::pow(1.0 - t, 3.0); // smooth cubic ease-out
        currentNorm = startNorm + (targetNorm - startNorm) * eased;
        return currentNorm;
    }

    void cancel()
    {
        targetNorm = currentNorm;
        startNorm = currentNorm;
        elapsedMs = 0.0;
        gliding = false;
    }
};

// ---------------------------------------------------------------------------
// LambdaUndoAction: generic action for scalar parameters.
// ---------------------------------------------------------------------------
class LambdaUndoAction final : public juce::UndoableAction
{
public:
    LambdaUndoAction(std::function<bool()> redoFnIn,
                     std::function<bool()> undoFnIn,
                     int sizeBytesIn = 64)
        : redoFn(std::move(redoFnIn)),
          undoFn(std::move(undoFnIn)),
          sizeBytes(sizeBytesIn)
    {
    }

    bool perform() override
    {
        return redoFn ? redoFn() : false;
    }

    bool undo() override
    {
        return undoFn ? undoFn() : false;
    }

    int getSizeInUnits() override
    {
        return juce::jmax(1, sizeBytes);
    }

private:
    std::function<bool()> redoFn;
    std::function<bool()> undoFn;
    int sizeBytes = 64;
};

inline void performScalarChange(juce::UndoManager& um,
                                const juce::String& name,
                                std::function<void()> applyNew,
                                std::function<void()> applyOld)
{
    um.beginNewTransaction(name);
    um.perform(new LambdaUndoAction(
        [fn = std::move(applyNew)]() -> bool {
            if (fn)
                fn();
            return true;
        },
        [fn = std::move(applyOld)]() -> bool {
            if (fn)
                fn();
            return true;
        },
        64));
}

template <typename T, typename ApplyFn>
inline void performValueChange(juce::UndoManager& um, const juce::String& name, T oldValue, T newValue, ApplyFn&& apply)
{
    auto sharedApply = std::make_shared<std::decay_t<ApplyFn>>(std::forward<ApplyFn>(apply));
    performScalarChange(
        um, name, [sharedApply, newValue = std::move(newValue)] { (*sharedApply)(newValue); },
        [sharedApply, oldValue = std::move(oldValue)] { (*sharedApply)(oldValue); });
}

// ---------------------------------------------------------------------------
// InsertChainUndoAction: full 8-slot chain snapshots restored asynchronously
// through a supplied callback (e.g. restoreInsertChainAsync on the processor).
// Set skipFirstPerform = true when recording a change that has already been
// applied by the UI; the first perform() call then becomes a no-op.
// ---------------------------------------------------------------------------
class InsertChainUndoAction final : public juce::UndoableAction
{
public:
    using SnapshotList = std::vector<roomeffectpresets::SlotSnapshot>;

    InsertChainUndoAction(std::weak_ptr<roompeerreceive::Insert> targetIn,
                          SnapshotList beforeIn,
                          SnapshotList afterIn,
                          std::function<void(const SnapshotList&)> applySnapshotFnIn,
                          bool skipFirstPerform = false)
        : target(std::move(targetIn)),
          beforeSlots(std::move(beforeIn)),
          afterSlots(std::move(afterIn)),
          applySnapshotFn(std::move(applySnapshotFnIn)),
          skipNextPerform(skipFirstPerform)
    {
    }

    bool perform() override
    {
        if (skipNextPerform) {
            skipNextPerform = false;
            return true;
        }
        return apply(afterSlots);
    }

    bool undo() override
    {
        return apply(beforeSlots);
    }

    int getSizeInUnits() override
    {
        int total = 64;
        for (const auto& slot : beforeSlots)
            total += static_cast<int>(slot.state.getSize()) + 64;
        for (const auto& slot : afterSlots)
            total += static_cast<int>(slot.state.getSize()) + 64;
        return juce::jmax(64, total);
    }

    const SnapshotList& getBeforeSlots() const noexcept { return beforeSlots; }
    const SnapshotList& getAfterSlots() const noexcept { return afterSlots; }

private:
    bool apply(const SnapshotList& slots)
    {
        // Never fail an undo/redo step just because the target disappeared:
        // UndoManager clears the whole history when an action returns false.
        if (target.expired())
            return true;
        if (applySnapshotFn)
            applySnapshotFn(slots);
        return true;
    }

    std::weak_ptr<roompeerreceive::Insert> target;
    SnapshotList beforeSlots;
    SnapshotList afterSlots;
    std::function<void(const SnapshotList&)> applySnapshotFn;
    bool skipNextPerform = false;
};

// ---------------------------------------------------------------------------
// SharedReverbPluginUndoAction: add / replace / remove the shared reverb
// plugin slot. std::nullopt represents "no shared reverb plugin".
// ---------------------------------------------------------------------------
class SharedReverbPluginUndoAction final : public juce::UndoableAction
{
public:
    using SlotSnapshotOpt = std::optional<roomeffectpresets::SlotSnapshot>;

    SharedReverbPluginUndoAction(SlotSnapshotOpt beforeIn,
                                 SlotSnapshotOpt afterIn,
                                 std::function<void(const SlotSnapshotOpt&)> applySnapshotFnIn,
                                 bool skipFirstPerform = false)
        : beforeSlot(std::move(beforeIn)),
          afterSlot(std::move(afterIn)),
          applySnapshotFn(std::move(applySnapshotFnIn)),
          skipNextPerform(skipFirstPerform)
    {
    }

    bool perform() override
    {
        if (skipNextPerform) {
            skipNextPerform = false;
            return true;
        }
        return apply(afterSlot);
    }

    bool undo() override
    {
        return apply(beforeSlot);
    }

    int getSizeInUnits() override
    {
        int total = 64;
        if (beforeSlot)
            total += static_cast<int>(beforeSlot->state.getSize()) + 64;
        if (afterSlot)
            total += static_cast<int>(afterSlot->state.getSize()) + 64;
        return juce::jmax(64, total);
    }

    const SlotSnapshotOpt& getBeforeSlot() const noexcept { return beforeSlot; }
    const SlotSnapshotOpt& getAfterSlot() const noexcept { return afterSlot; }

private:
    bool apply(const SlotSnapshotOpt& slot)
    {
        if (applySnapshotFn)
            applySnapshotFn(slot);
        return true;
    }

    SlotSnapshotOpt beforeSlot;
    SlotSnapshotOpt afterSlot;
    std::function<void(const SlotSnapshotOpt&)> applySnapshotFn;
    bool skipNextPerform = false;
};

} // namespace roomundo
