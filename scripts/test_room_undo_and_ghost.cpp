#include "../Source/RoomUndoActions.h"

#include <cmath>
#include <iostream>
#include <optional>

int main()
{
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    // 1. Latency tier classification
    {
        using roomundo::LatencyTier;
        ok &= check(roomundo::classifyLatency(0, 48000.0) == LatencyTier::None, "0 samples -> None");
        ok &= check(roomundo::classifyLatency(-1, 48000.0) == LatencyTier::None, "-1 samples -> None");
        ok &= check(roomundo::classifyLatency(1, 48000.0) == LatencyTier::Warn, "1 sample @ 48k -> Warn");
        ok &= check(roomundo::classifyLatency(479, 48000.0) == LatencyTier::Warn, "479 samples @ 48k -> Warn");
        ok &= check(roomundo::classifyLatency(480, 48000.0) == LatencyTier::High, "480 samples @ 48k (10.0 ms) -> High");
        ok &= check(roomundo::classifyLatency(2048, 48000.0) == LatencyTier::High, "2048 samples @ 48k -> High");
        ok &= check(roomundo::classifyLatency(100, 0.0) == LatencyTier::Warn, "unknown sample rate > 0 samples -> Warn");
    }

    // 2. GhostFaderModel: disabled snaps immediately
    {
        roomundo::GhostFaderModel model;
        model.enabled = false;
        model.durationMs = 1500;
        model.setTarget(0.2, 0.8);
        ok &= check(!model.gliding, "disabled ghost snaps: gliding false");
        ok &= check(std::abs(model.currentNorm - 0.8) < 1.0e-9, "disabled ghost snaps: current == target");
        ok &= check(std::abs(model.targetNorm - 0.8) < 1.0e-9, "disabled ghost snaps: target stored");
    }

    // 3. GhostFaderModel: enabled glides monotonically 0.2 -> 0.8 over 1500 ms
    {
        roomundo::GhostFaderModel model;
        model.enabled = true;
        model.durationMs = 1500;
        model.setTarget(0.2, 0.8);
        ok &= check(model.gliding, "enabled ghost starts gliding");
        ok &= check(std::abs(model.currentNorm - 0.2) < 1.0e-9, "enabled ghost starts at current");

        double previous = model.currentNorm;
        bool monotonic = true;
        bool overshoot = false;
        for (int i = 0; i < 150; ++i) {
            const double v = model.advance(10.0);
            if (v < previous - 1.0e-9)
                monotonic = false;
            if (v > 0.8 + 1.0e-9)
                overshoot = true;
            previous = v;
        }
        ok &= check(monotonic, "ghost glide is monotonic");
        ok &= check(!overshoot, "ghost glide never overshoots target");
        ok &= check(std::abs(model.currentNorm - 0.8) < 1.0e-9, "ghost glide reaches target");
        ok &= check(!model.gliding, "ghost glide finishes with gliding false");
        ok &= check(std::abs(model.advance(50.0) - 0.8) < 1.0e-9, "finished ghost stays at target");
    }

    // 4. GhostFaderModel: retargeting mid-glide redirects smoothly without jumping
    {
        roomundo::GhostFaderModel model;
        model.enabled = true;
        model.durationMs = 1000;
        model.setTarget(0.2, 0.8);
        model.advance(250.0);
        const double mid = model.currentNorm;
        ok &= check(mid > 0.2 && mid < 0.8, "ghost mid-glide is intermediate");

        model.setTarget(model.currentNorm, 0.9);
        ok &= check(model.gliding, "retargeted ghost keeps gliding");
        ok &= check(std::abs(model.currentNorm - mid) < 1.0e-9, "retarget does not jump current");
        ok &= check(std::abs(model.startNorm - mid) < 1.0e-9, "retarget starts from intermediate");

        const double next = model.advance(10.0);
        ok &= check(next >= mid - 1.0e-9 && next <= 0.9 + 1.0e-9, "retarget advances smoothly");
        model.advance(2000.0);
        ok &= check(std::abs(model.currentNorm - 0.9) < 1.0e-9, "retargeted ghost reaches new target");
        ok &= check(!model.gliding, "retargeted ghost finishes");
    }

    // 5. GhostFaderModel: cancel freezes immediately at intermediate position
    {
        roomundo::GhostFaderModel model;
        model.enabled = true;
        model.durationMs = 1000;
        model.setTarget(0.2, 0.8);
        model.advance(300.0);
        const double mid = model.currentNorm;
        model.cancel();
        ok &= check(!model.gliding, "cancel stops gliding");
        ok &= check(std::abs(model.currentNorm - mid) < 1.0e-9, "cancel freezes at current");
        ok &= check(std::abs(model.targetNorm - mid) < 1.0e-9, "cancel aligns target to current");
        ok &= check(std::abs(model.advance(500.0) - mid) < 1.0e-9, "cancelled ghost does not move");
    }

    // 6. LambdaUndoAction with juce::UndoManager
    {
        int value = 0;
        juce::UndoManager um;
        const auto makeAction = [&value](int newValue) {
            const int oldValue = value;
            return new roomundo::LambdaUndoAction(
                [&value, newValue]() {
                    value = newValue;
                    return true;
                },
                [&value, oldValue]() {
                    value = oldValue;
                    return true;
                });
        };

        um.beginNewTransaction("Set 1");
        ok &= check(um.perform(makeAction(1)), "perform action 1");
        ok &= check(value == 1, "action 1 applied");
        um.beginNewTransaction("Set 2");
        ok &= check(um.perform(makeAction(2)), "perform action 2");
        ok &= check(value == 2, "action 2 applied");
        ok &= check(um.canUndo(), "canUndo after two actions");

        ok &= check(um.undo(), "undo action 2");
        ok &= check(value == 1, "undo action 2 restores 1");
        ok &= check(um.undo(), "undo action 1");
        ok &= check(value == 0, "undo action 1 restores 0");
        ok &= check(!um.canUndo(), "canUndo false at stack bottom");
        ok &= check(um.canRedo(), "canRedo true after undo");

        ok &= check(um.redo(), "redo action 1");
        ok &= check(value == 1, "redo action 1 applies 1");
        ok &= check(um.redo(), "redo action 2");
        ok &= check(value == 2, "redo action 2 applies 2");
        ok &= check(!um.canRedo(), "canRedo false at stack top");

        ok &= check(um.undo(), "undo again before new action");
        ok &= check(value == 1, "value 1 before new action");
        ok &= check(um.canRedo(), "canRedo true before new action");

        um.beginNewTransaction("Set 3");
        ok &= check(um.perform(makeAction(3)), "perform new action clears redo stack");
        ok &= check(value == 3, "new action applied");
        ok &= check(!um.canRedo(), "new action clears redo stack");
    }

    // 7. performScalarChange helper
    {
        int scalar = 5;
        juce::UndoManager um;
        roomundo::performScalarChange(
            um, "Scalar",
            [&scalar] { scalar = 9; },
            [&scalar] { scalar = 5; });
        ok &= check(scalar == 9, "performScalarChange applies new value");
        ok &= check(um.undo(), "performScalarChange undo");
        ok &= check(scalar == 5, "performScalarChange undo restores old value");
        ok &= check(um.redo(), "performScalarChange redo");
        ok &= check(scalar == 9, "performScalarChange redo reapplies new value");
    }

    // 7b. performValueChange helper (scalar and composite values)
    {
        double level = 0.5;
        int applyCount = 0;
        juce::UndoManager um;
        roomundo::performValueChange(um, "Channel Level", 0.5, 1.25, [&level, &applyCount](double v) {
            level = v;
            ++applyCount;
        });
        ok &= check(std::abs(level - 1.25) < 1.0e-9, "performValueChange applies new scalar");
        ok &= check(applyCount == 1, "performValueChange invokes apply once on perform");
        ok &= check(um.getUndoDescription() == "Channel Level", "performValueChange records transaction name");
        ok &= check(um.undo(), "performValueChange scalar undo");
        ok &= check(std::abs(level - 0.5) < 1.0e-9 && applyCount == 2, "performValueChange undo restores old scalar");
        ok &= check(um.redo(), "performValueChange scalar redo");
        ok &= check(std::abs(level - 1.25) < 1.0e-9 && applyCount == 3, "performValueChange redo reapplies new scalar");

        std::vector<bool> mask = {false, false, false};
        const std::vector<bool> beforeMask = {false, false, false};
        const std::vector<bool> afterMask = {false, true, false};
        roomundo::performValueChange(um, "Mute Input", beforeMask, afterMask,
                                     [&mask](const std::vector<bool>& m) { mask = m; });
        ok &= check(mask == afterMask, "performValueChange applies vector value");
        ok &= check(um.undo() && mask == beforeMask, "performValueChange undo restores vector value");
        ok &= check(um.redo() && mask == afterMask, "performValueChange redo reapplies vector value");

        std::pair<float, float> limiter{-3.0f, -0.5f};
        roomundo::performValueChange(um, "Reset Limiter Defaults", limiter, std::pair<float, float>{-1.0f, -0.2f},
                                     [&limiter](const std::pair<float, float>& p) { limiter = p; });
        ok &= check(std::abs(limiter.first - (-1.0f)) < 1.0e-6f && std::abs(limiter.second - (-0.2f)) < 1.0e-6f,
                    "performValueChange applies pair value");
        ok &= check(um.undo() && std::abs(limiter.first - (-3.0f)) < 1.0e-6f &&
                        std::abs(limiter.second - (-0.5f)) < 1.0e-6f,
                    "performValueChange undo restores pair value");
        ok &= check(um.redo() && std::abs(limiter.first - (-1.0f)) < 1.0e-6f &&
                        std::abs(limiter.second - (-0.2f)) < 1.0e-6f,
                    "performValueChange redo reapplies pair value");
    }

    // 8. SharedReverbPluginUndoAction with skipFirstPerform
    {
        roomeffectpresets::SlotSnapshot slot;
        slot.description.name = "ReverbA";
        slot.description.pluginFormatName = "VST3";
        slot.description.fileOrIdentifier = "reverbA";
        std::optional<roomeffectpresets::SlotSnapshot> applied;
        int applyCount = 0;

        juce::UndoManager um;
        um.beginNewTransaction("Add Shared Reverb");
        ok &= check(um.perform(new roomundo::SharedReverbPluginUndoAction(
                      std::nullopt, slot,
                      [&applied, &applyCount](
                          const std::optional<roomeffectpresets::SlotSnapshot>& snap) {
                          applied = snap;
                          ++applyCount;
                      },
                      true)),
                  "shared reverb action perform recorded");
        ok &= check(applyCount == 0, "skipFirstPerform does not reapply on record");
        ok &= check(um.undo(), "shared reverb action undo");
        ok &= check(applyCount == 1 && !applied.has_value(), "shared reverb undo restores nullopt");
        ok &= check(um.redo(), "shared reverb action redo");
        ok &= check(applyCount == 2 && applied.has_value()
                        && applied->description.name == "ReverbA",
                    "shared reverb redo restores after slot");
    }

    if (ok)
        std::cout << "room_undo_and_ghost: all tests passed\n";
    else
        std::cerr << "room_undo_and_ghost: FAILED\n";
    return ok ? 0 : 1;
}
