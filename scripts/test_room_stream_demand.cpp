// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomSafetyGuard.h"
#include "../Source/RoomStreamMix.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void testExhaustiveTruthTable()
{
    for (int mask = 0; mask < (1 << 9); ++mask) {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = (mask & (1 << 0)) != 0;
        in.selfStreamBufferFits = (mask & (1 << 1)) != 0;
        in.externalConsumerActive = (mask & (1 << 2)) != 0;
        in.masterTargetIsStreamMix = (mask & (1 << 3)) != 0;
        in.monitorStreamMixEnabled = (mask & (1 << 4)) != 0;
        in.micTestLoopback = (mask & (1 << 5)) != 0;
        in.selfStreamMuted = (mask & (1 << 6)) != 0;
        in.selfStreamAudition = (mask & (1 << 7)) != 0;
        in.sharedAux2WantsSelf = (mask & (1 << 8)) != 0;

        const auto got = roomstream::evaluateStreamDemand(in);

        const bool expectedStreamMix =
            in.streamMixBufferFits &&
            (in.externalConsumerActive ||
             (in.masterTargetIsStreamMix && in.monitorStreamMixEnabled && !in.micTestLoopback));
        const bool expectedSelfStream =
            in.selfStreamBufferFits &&
            ((expectedStreamMix && !in.selfStreamMuted) ||
             (!in.selfStreamMuted && in.selfStreamAudition && !in.micTestLoopback) || in.sharedAux2WantsSelf);

        require(got.needStreamMix == expectedStreamMix, "Truth table mismatch for needStreamMix");
        require(got.needSelfStream == expectedSelfStream, "Truth table mismatch for needSelfStream");
    }
}

void testNamedScenarios()
{
    // 1. DAW plugin / standalone idle (default state: MasterInsertTarget::StreamMix, monitor off, no external
    // consumer).
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.masterTargetIsStreamMix = true;
        const auto d = roomstream::evaluateStreamDemand(in);
        require(!d.needStreamMix && !d.needSelfStream,
                "Idle DAW/standalone must disable both StreamMix and SelfStream");
    }

    // 2. Standalone with OBS Direct / virtual audio output active.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.externalConsumerActive = true;
        const auto d = roomstream::evaluateStreamDemand(in);
        require(d.needStreamMix && d.needSelfStream, "Active external consumer requires both StreamMix and SelfStream");
    }

    // 3. Active external consumer with SelfStream muted: StreamMix needed, SelfStream skipped.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.externalConsumerActive = true;
        in.selfStreamMuted = true;
        const auto d = roomstream::evaluateStreamDemand(in);
        require(d.needStreamMix && !d.needSelfStream, "Muted SelfStream with external consumer only needs StreamMix");
    }

    // 4. Monitor StreamMix enabled on StreamMix target vs LocalOutput target.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.masterTargetIsStreamMix = true;
        in.monitorStreamMixEnabled = true;
        const auto onStreamTarget = roomstream::evaluateStreamDemand(in);
        require(onStreamTarget.needStreamMix && onStreamTarget.needSelfStream,
                "Monitor StreamMix on StreamMix target requires both");

        in.masterTargetIsStreamMix = false;
        const auto onLocalTarget = roomstream::evaluateStreamDemand(in);
        require(!onLocalTarget.needStreamMix && !onLocalTarget.needSelfStream,
                "Monitor StreamMix has no effect on LocalOutput target without external consumer");
    }

    // 5. micTestLoopback suppresses Monitor StreamMix and Audition, but not external consumer.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.masterTargetIsStreamMix = true;
        in.monitorStreamMixEnabled = true;
        in.selfStreamAudition = true;
        in.micTestLoopback = true;
        const auto noExt = roomstream::evaluateStreamDemand(in);
        require(!noExt.needStreamMix && !noExt.needSelfStream,
                "micTestLoopback suppresses Monitor StreamMix and Audition when no external consumer");

        in.externalConsumerActive = true;
        const auto withExt = roomstream::evaluateStreamDemand(in);
        require(withExt.needStreamMix && withExt.needSelfStream,
                "External consumer still requires StreamMix and SelfStream during micTestLoopback");
    }

    // 6. SelfStream Audition only (no external consumer, no monitor): SelfStream only.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.selfStreamAudition = true;
        const auto d = roomstream::evaluateStreamDemand(in);
        require(!d.needStreamMix && d.needSelfStream, "Audition only requires SelfStream, not StreamMix");
    }

    // 7. Shared Aux 2 self-send active (even with StreamMix idle and SelfStream muted): SelfStream only.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = true;
        in.selfStreamMuted = true;
        in.sharedAux2WantsSelf = true;
        const auto d = roomstream::evaluateStreamDemand(in);
        require(!d.needStreamMix && d.needSelfStream, "Shared Aux 2 self-send requires SelfStream without StreamMix");
    }

    // 8. Buffer capacity limits gate each layer independently.
    {
        roomstream::StreamDemandInputs in{};
        in.streamMixBufferFits = true;
        in.selfStreamBufferFits = false;
        in.externalConsumerActive = true;
        const auto noSelfBuf = roomstream::evaluateStreamDemand(in);
        require(noSelfBuf.needStreamMix && !noSelfBuf.needSelfStream,
                "Undersized selfStreamWorkBuffer disables SelfStream without disabling StreamMix");

        in.streamMixBufferFits = false;
        in.selfStreamBufferFits = true;
        const auto noStreamBuf = roomstream::evaluateStreamDemand(in);
        require(!noStreamBuf.needStreamMix && !noStreamBuf.needSelfStream,
                "Undersized streamMixBuffer disables StreamMix and dependent selfForStream");
    }
}

void testDemandTrackerTransitions()
{
    roomstream::StreamDemandTracker tracker;
    require(!tracker.wasStreamMixActive() && !tracker.wasSelfStreamActive(), "Initial tracker state is idle");

    // Idle -> Idle
    auto tr = tracker.update({false, false});
    require(!tr.selfStreamWokeUp && !tr.streamMixWokeUp, "Idle->Idle must not report wakeup");

    // Idle -> SelfStream only (e.g. Audition turned on)
    tr = tracker.update({false, true});
    require(tr.selfStreamWokeUp && !tr.streamMixWokeUp, "Idle->SelfStream must wake SelfStream only");
    require(!tracker.wasStreamMixActive() && tracker.wasSelfStreamActive(), "Tracker records SelfStream active");

    // Steady SelfStream -> SelfStream + StreamMix (e.g. OBS Direct turned on while Audition active)
    tr = tracker.update({true, true});
    require(!tr.selfStreamWokeUp && tr.streamMixWokeUp, "SelfStream stays active; StreamMix wakes up");
    require(tracker.wasStreamMixActive() && tracker.wasSelfStreamActive(), "Tracker records both active");

    // Steady active -> Steady active
    tr = tracker.update({true, true});
    require(!tr.selfStreamWokeUp && !tr.streamMixWokeUp, "Active->Active must not report wakeup");

    // Active -> Idle -> Active
    tr = tracker.update({false, false});
    require(!tr.selfStreamWokeUp && !tr.streamMixWokeUp, "Active->Idle must not report wakeup");
    tr = tracker.update({true, true});
    require(tr.selfStreamWokeUp && tr.streamMixWokeUp, "Idle->Active after cooldown must wake both");

    // Explicit reset forces wakeup on next active block
    tracker.reset();
    require(!tracker.wasStreamMixActive() && !tracker.wasSelfStreamActive(), "reset() clears active flags");
    tr = tracker.update({true, true});
    require(tr.selfStreamWokeUp && tr.streamMixWokeUp, "Active after reset() must report wakeup");
}

void testSoftLimiterReset()
{
    RoomSafetyGuard::SoftLimiter limiter;
    std::array<float, 8> ch0{1.5f, -1.5f, 0.25f, -0.25f, 2.0f, 0.0f, 0.5f, -0.5f};
    std::array<float, 8> ch1 = ch0;
    float* ptrs[2] = {ch0.data(), ch1.data()};

    const RoomSafetyGuard::SoftLimiterParams params{true, -3.0f, -0.5f};
    const auto first = limiter.processBlock(ptrs, 2, 8, params);
    require(first.softClippedSamples > 0 && first.maxGainReductionDb > 0.0f, "Limiter should engage on >1.0 signal");

    limiter.reset();

    std::array<float, 8> ch0b{1.5f, -1.5f, 0.25f, -0.25f, 2.0f, 0.0f, 0.5f, -0.5f};
    std::array<float, 8> ch1b = ch0b;
    float* ptrsB[2] = {ch0b.data(), ch1b.data()};
    const auto second = limiter.processBlock(ptrsB, 2, 8, params);
    require(second.softClippedSamples == first.softClippedSamples, "Reset limiter must reproduce identical clip count");
    require(std::fabs(second.maxGainReductionDb - first.maxGainReductionDb) < 1e-6f,
            "Reset limiter must reproduce identical gain reduction");
}
} // namespace

int main()
{
    testExhaustiveTruthTable();
    testNamedScenarios();
    testDemandTrackerTransitions();
    testSoftLimiterReset();
    std::cout << "test_room_stream_demand passed\n";
    return 0;
}
