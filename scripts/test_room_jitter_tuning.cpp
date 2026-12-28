#include "../Source/RoomJitterTuning.h"
#include "../deps/aoo/lib/src/lockfree.hpp"
#include "../deps/aoo/lib/src/sonoroom_playout.hpp"
#include <iostream>

namespace
{
    bool nearlyEqual(float a, float b, float epsilon = 1e-4f)
    {
        return std::fabs(a - b) <= epsilon;
    }
}

int main()
{
    using namespace RoomJitterTuning;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        return condition;
    };
    bool ok = true;

    // --- Less-conservative one-way jitter floor ---
    ok &= check(jitterFloor(6, 0) == 6, "Stable network starts at the hardware floor");
    // variance 64 ms^2 -> stddev 8 ms RTT; one-way approximation is 8 * 0.75 = 6 ms allowance
    const auto variableFloor = jitterFloor(6, 64);
    ok &= check(nearlyEqual(variableFloor, 12.0f), "RTT variance uses the 0.75x one-way jitter approximation");
    ok &= check(variableFloor < 18.0f, "One-way floor is less conservative than the old 1.5x round-trip allowance");
    // variance 256 ms^2 -> stddev 16 ms; allowance 12 ms
    ok &= check(nearlyEqual(jitterFloor(6, 256), 18.0f), "Jitter allowance scales with variance standard deviation");
    // Cap: huge variance saturates the allowance at 60 ms
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f), 66.0f), "One-way jitter allowance is capped at 60 ms");
    // Non-finite variance contributes nothing
    ok &= check(jitterFloor(6, -1.0f) == 6, "Negative variance is clamped to zero");
    ok &= check(jitterFloor(6, INFINITY) == 6, "Non-finite variance adds no allowance");

    // --- Predictive fillRatio cushion ---
    // Default fillRatio of 1.0 (healthy buffer) adds no cushion
    ok &= check(nearlyEqual(jitterFloor(6, 64, 1.0f), 12.0f), "Full buffer adds no predictive cushion");
    // fillRatio 0.25 is the boundary: no cushion at or above it
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.25f), 12.0f), "Fill ratio at 0.25 adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.5f), 12.0f), "Fill ratio above 0.25 adds no cushion");
    // fillRatio 0.1 -> (0.25 - 0.1) * 16 = 2.4 ms cushion
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.1f), 14.4f), "Low fill ratio adds a predictive cushion before loss occurs");
    // fillRatio 0 -> maximum cushion of 4 ms
    ok &= check(nearlyEqual(jitterFloor(6, 64, 0.0f), 16.0f), "Empty buffer adds the maximum 4 ms predictive cushion");
    // Cushion applies even on a stable network
    ok &= check(nearlyEqual(jitterFloor(6, 0, 0.0f), 10.0f), "Cushion applies even without measured variance");
    // Cushion is still bounded by the variance cap plus cushion, not part of the cap
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f, 0.0f), 70.0f), "Cushion stacks on top of the capped variance allowance");
    // Degenerate fillRatio inputs are ignored
    ok &= check(nearlyEqual(jitterFloor(6, 64, -1.0f), 12.0f), "Negative fill ratio adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, NAN), 12.0f), "NaN fill ratio adds no cushion");
    ok &= check(nearlyEqual(jitterFloor(6, 64, INFINITY), 12.0f), "Infinite fill ratio adds no cushion");

    // --- Loss growth (afterLoss) stays safe and bounded ---
    ok &= check(probe(6, 2, variableFloor, 12, 9, 5) == 6, "Variation alone does not reset the active jitter buffer");
    ok &= check(afterLoss(6, 2, variableFloor, 1, 5, 1) == 12, "Sustained loss applies the measured jitter allowance");
    ok &= check(afterLoss(12, 2, variableFloor, 1, 5, 1) == 14, "Loss burst raises the buffer");
    ok &= check(afterLoss(14, 2, variableFloor, 0.1, 5, 1) == 14, "Loss adjustments are rate limited");
    ok &= check(afterLoss(14, 2, variableFloor, 1, 0.5f, 1) == 14, "Sporadic loss does not force growth");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1) == 120, "Persistent losses cannot grow the buffer indefinitely");
    // A floor above 120 ms is honored as-is (the ceiling is max(120, floor)),
    // but such floors cannot occur in practice because the variance allowance is capped at 60 ms
    ok &= check(afterLoss(6, 2, 200.0f, 1, 5, 1) == 200, "Floors above the ceiling raise the ceiling rather than exceed it");
    // Realistic worst-case floor: minimum 6 + capped allowance 60 + cushion 4 = 70 ms
    ok &= check(afterLoss(6, 2, jitterFloor(6, 1.0e6f, 0.0f), 1, 5, 1) == 70, "Loss jumps straight to the realistic worst-case floor, well below the ceiling");
    // Floor below current never shrinks the buffer during loss handling
    ok &= check(afterLoss(30, 2, variableFloor, 1, 5, 1) == 32, "Loss growth still steps up one block above floor");

    // --- Faster downward probing: 5 s without loss is enough ---
    ok &= check(probe(20, 2, variableFloor, 3, 9, 5) == 20, "No decrease immediately after loss");
    ok &= check(probe(20, 2, variableFloor, 5.0, 9, 5) == 20, "Exactly 5 s since loss is not enough to probe down");
    ok &= check(nearlyEqual(probe(20, 2, variableFloor, 6.0, 9, 5), 18.0f), "Clean link for more than 5 s probes downward");
    ok &= check(probe(20, 2, variableFloor, 12, 2, 5) == 20, "No decrease during probe cooldown");
    ok &= check(probe(20, 2, variableFloor, 12, 9, 5) == 18, "Stable stream steps down one block per probe");
    ok &= check(probe(18, 2, jitterFloor(6, 0), 12, 9, 5) == 16, "Recovery probes downward one block at a time");
    ok &= check(probe(12, 2, variableFloor, 12, 9, 5) == 12, "Probe never goes below the jitter floor");
    // Predictive cushion raises the floor, so probing stops higher while the buffer runs low
    const auto cushionedFloor = jitterFloor(6, 64, 0.0f);
    ok &= check(probe(cushionedFloor, 2, cushionedFloor, 12, 9, 5) == cushionedFloor, "Probe respects the cushioned floor while the buffer runs low");

    ok &= check(!sonoroom_playout::has_callback_reserve(0, 120, 48000, 128, 48000)
                && !sonoroom_playout::has_callback_reserve(1, 120, 48000, 128, 48000),
                "Retransmit wait ends when the queue cannot cover a callback");
    ok &= check(sonoroom_playout::has_callback_reserve(2, 120, 48000, 128, 48000),
                "A full callback of queued audio leaves time for retransmits");
    ok &= check(sonoroom_playout::has_callback_reserve(1, 120, 24000, 240, 48000)
                && !sonoroom_playout::has_callback_reserve(1, 120, 48000, 128, 44100),
                "Compare encoded and output frame counts at their own rates");

    sonoroom_playout::packet_arrival_jitter arrivals;
    arrivals.observe(0, 0, 120, 48000, true);
    int64_t timestamp = 0;
    for (int seq = 1; seq <= 256; ++seq){
        timestamp += seq <= 2 ? 30000 : 5800;
        arrivals.observe(timestamp, seq, 120, 48000, true);
        arrivals.observe(timestamp + 200, seq, 120, 48000, true);
    }
    ok &= check(arrivals.p99_us() == 3500, "Reserve uses the rounded p99 excess interarrival time, ignoring duplicates");
    sonoroom_playout::packet_arrival_jitter fragments;
    for (int seq = 0; seq <= 256; ++seq){
        fragments.observe(seq * 2500, seq, 120, 48000, false);
    }
    ok &= check(fragments.p99_us() == -1, "Incomplete codec blocks do not populate the jitter estimate");
    for (int seq = 0; seq <= 256; ++seq){
        fragments.observe(seq * 5500 + 1500000 - (seq % 2) * 3000, seq, 120, 48000, false);
        fragments.observe(seq * 5500 + 1500000, seq, 120, 48000, true);
    }
    ok &= check(fragments.p99_us() == 3000, "Fragmented codec blocks are sampled once at reassembly completion");
    sonoroom_playout::reserve_drain drain;
    for (int i = 0; i < 37; ++i){
        ok &= check(!drain.advance(4, 0, 120, 48000, 128, 48000, 3500),
                    "Reserve must exceed its jitter budget for a sustained interval");
    }
    ok &= check(drain.advance(4, 0, 120, 48000, 128, 48000, 3500),
                "A packet can be spliced when the remaining reserve still covers jitter plus one period");
    drain.cut(48000);
    ok &= check(!drain.advance(4, 0, 120, 48000, 128, 48000, 3500),
                "Cut cooldown prevents back-to-back edits");
    for (int i = 0; i < 40; ++i){
        ok &= check(!drain.advance(3, 0, 120, 48000, 128, 48000, 3500),
                    "Reserve equal to the jitter budget does not drain");
    }
    const float splice_head[] = {1, -1, 1, -1, 1, -1};
    const float splice_next[] = {3, -3, 3, -3, 3, -3};
    float spliced[6]{};
    sonoroom_playout::splice_packet(splice_head, splice_next, spliced, 3, 3, 2);
    ok &= check(spliced[0] == 1 && spliced[1] == -1 && spliced[2] == 2 && spliced[3] == -2
                && spliced[4] == 3 && spliced[5] == -3, "A packet splice joins both channels without changing speed");
    ok &= check(!sonoroom_playout::splice_covers_callback(2, 8, 120, 48000, 128, 48000)
                && !sonoroom_playout::splice_covers_callback(2, 10, 120, 48000, 128, 48000)
                && sonoroom_playout::splice_covers_callback(2, 11, 120, 48000, 128, 48000),
                "A splice keeps one full callback even if the resampling ratio falls after the splice");
    ok &= check(!sonoroom_playout::splice_covers_callback(3, 0, 120, 48000, 128, 48000)
                && sonoroom_playout::splice_covers_callback(2, 120, 120, 48000, 128, 48000),
                "A 128-frame callback can splice after feeding one ordinary Opus packet");
    ok &= check(!sonoroom_playout::splice_covers_callback(4, 0, 120, 48000, 256, 48000)
                && !sonoroom_playout::splice_covers_callback(3, 120, 120, 48000, 256, 48000)
                && sonoroom_playout::splice_covers_callback(2, 240, 120, 48000, 256, 48000)
                && !sonoroom_playout::splice_covers_callback(1, 240, 120, 48000, 256, 48000),
                "A 256-frame callback can splice after two ordinary Opus packets only if a pair remains");

    sonoroom_playout::short_gap_concealer<float> playout;
    playout.setup(4, 2, 1000);
    ok &= check(!playout.can_conceal(), "A new stream cannot conceal without real audio");
    float history[] = {1, 10, 2, 20, 3, 30, 4, 40};
    playout.remember_and_blend(history, 4);
    float concealed[8]{};
    ok &= check(playout.can_conceal(), "Recent PCM can bridge a short underrun");
    playout.conceal(concealed, 4);
    ok &= check(concealed[0] == 4 && concealed[1] == 40 && concealed[6] == 1 && concealed[7] == 10,
                "Concealment starts at the last sample and keeps channels aligned");
    playout.remember_and_blend(history, 4);
    ok &= check(history[2] == 2 && history[3] == 20, "Recovery completes the fade into new PCM");
    for (int i = 0; i < 22; ++i){
        playout.conceal(concealed, 4);
    }
    ok &= check(playout.can_conceal() && concealed[6] != 0 && concealed[7] != 0,
                "An extended outage remains covered even without codec PLC");
    float codec_plc[8] = {10, 100, 10, 100, 10, 100, 10, 100};
    ok &= check(playout.needs_codec(4), "Long outages request codec PLC");
    playout.conceal(concealed, 4, codec_plc);
    ok &= check(concealed[0] == 8.5f && concealed[1] == 85.0f,
                "Codec PLC is blended with reflected audio");
    playout.conceal(concealed, 4);
    playout.conceal(concealed, 4);
    ok &= check(!playout.can_conceal() && concealed[6] != 0 && concealed[7] != 0,
                "Concealment fades out and stops at the 100 ms cap");
    playout.reset();
    ok &= check(!playout.can_conceal(), "Reset discards pre-disconnect audio");

    {
        constexpr int callback_frames = 128;
        constexpr int recovery_frames = 96;
        sonoroom_playout::short_gap_concealer<float> transition;
        float pcm[callback_frames];
        float plc[callback_frames];
        float output[callback_frames];
        std::fill_n(plc, callback_frames, -0.75f);
        for (const float* codec : {static_cast<const float*>(plc), static_cast<const float*>(nullptr)}){
            transition.setup(callback_frames, 1, 48000);
            std::fill_n(pcm, callback_frames, 0.25f);
            transition.remember_and_blend(pcm, callback_frames);
            for (int i = 0; i < 7; ++i){
                transition.conceal(output, callback_frames, transition.needs_codec(callback_frames) ? codec : nullptr);
            }
            const auto expected_tail = codec ? 0.0078125f : 0.25f;
            std::fill_n(pcm, callback_frames, 0.5f);
            transition.remember_and_blend(pcm, callback_frames);
            ok &= check(nearlyEqual(output[callback_frames - 1], expected_tail)
                        && nearlyEqual(pcm[0], expected_tail * (1.0f - 1.0f / recovery_frames)
                                              + 0.5f / recovery_frames)
                        && pcm[recovery_frames - 1] == 0.5f,
                        "Recovery during the 18–20 ms crossfade starts from the emitted concealment");
        }
    }

    for (const int callback_frames : {64, 128, 256}){
        constexpr int recovery_frames = 96;
        sonoroom_playout::short_gap_concealer<float> transition;
        float pcm[256];
        float plc[256];
        float concealed_pcm[256];
        std::fill_n(plc, callback_frames, -0.75f);
        for (const float* codec : {static_cast<const float*>(plc), static_cast<const float*>(nullptr)}){
            transition.setup(callback_frames, 1, 48000);
            std::fill_n(pcm, callback_frames, 0.25f);
            transition.remember_and_blend(pcm, callback_frames);
            for (int i = 0; i < (896 + callback_frames - 1) / callback_frames; ++i){
                transition.conceal(concealed_pcm, callback_frames,
                                   transition.needs_codec(callback_frames) ? codec : nullptr);
            }
            const auto tail = concealed_pcm[callback_frames - 1];
            auto previous = tail;
            const auto slope = (0.5f - tail) / recovery_frames;
            for (int start = 0; start < recovery_frames; start += callback_frames){
                std::fill_n(pcm, callback_frames, 0.5f);
                transition.remember_and_blend(pcm, callback_frames);
                bool continuous = true;
                for (int i = 0; i < callback_frames; ++i){
                    const auto mix = float(std::min(start + i + 1, recovery_frames)) / recovery_frames;
                    continuous &= nearlyEqual(pcm[i], 0.5f * mix + (1 - mix) * tail);
                    continuous &= nearlyEqual(pcm[i] - previous,
                                              start + i < recovery_frames ? slope : 0.0f);
                    previous = pcm[i];
                }
                ok &= check(continuous, "A 96-sample recovery ramps from the emitted tail without callback boundary steps");
                ok &= check(transition.recovering() == (start + callback_frames < recovery_frames),
                            "A partially emitted recovery remains active until all 96 samples are blended");
            }
        }
    }

    {
        sonoroom_playout::short_gap_concealer<float> transition;
        float pcm[64]{};
        transition.setup(64, 1, 48000);
        transition.remember_and_blend(pcm, 64);
        transition.conceal(pcm, 64);
        std::fill_n(pcm, 64, 1.0f);
        transition.remember_and_blend(pcm, 64);
        auto last_output = pcm[63];
        transition.conceal(pcm, 64);
        ok &= check(nearlyEqual(pcm[0], last_output), "A new gap during recovery starts from the latest output");
        last_output = pcm[63];
        std::fill_n(pcm, 64, 1.0f);
        transition.remember_and_blend(pcm, 64);
        ok &= check(nearlyEqual(pcm[0], last_output * (95.0f / 96.0f) + 1.0f / 96.0f)
                    && transition.recovering(), "The next recovery starts a fresh 96-sample fade");
    }

    ok &= check(!playout.setup(4, 2, 1000, true), "A format change cannot bridge without history");
    playout.remember_and_blend(history, 4);
    ok &= check(playout.setup(4, 2, 1000, true), "A live codec change keeps compatible PCM history");
    playout.conceal(concealed, 4);
    ok &= check(concealed[0] == history[6] && concealed[1] == history[7],
                "A live format change bridges with previous PCM rather than zeros");
    for (int i = 0; i < 5; ++i){
        playout.conceal(concealed, 4, codec_plc);
    }
    ok &= check(playout.setup(4, 2, 1000, true) && playout.needs_codec(4),
                "A compatible format change preserves an active outage fade");
    ok &= check(!playout.setup(4, 1, 1000, true) && !playout.can_conceal(),
                "A channel layout change cannot replay incompatible PCM history");
    const sonoroom_playout::source_layout opus_layout{2, 48000, 120};
    ok &= check(opus_layout.matches({2, 48000, 120}), "A bitrate-only change keeps the source layout");
    ok &= check(!opus_layout.matches({1, 48000, 120})
                && !opus_layout.matches({2, 24000, 120})
                && !opus_layout.matches({2, 48000, 240}),
                "Channel count, source sample rate, and packet duration changes require recovery");

    aoo::lockfree::queue<int> queue;
    queue.resize(4, 2);
    for (int i = 1; i <= 3; ++i) {
        auto data = queue.write_data();
        data[0] = i;
        data[1] = -i;
        queue.write_commit();
        if (i == 1)
            queue.read_commit();
    }
    queue.resize_preserving(8);
    ok &= check(queue.read_available() == 2 && queue.write_available() == 2, "Growth retains both queued blocks");
    queue.write_data()[0] = 4;
    queue.write_data()[1] = -4;
    queue.write_commit();
    for (int i = 2; i <= 4; ++i) {
        const auto data = queue.read_data();
        ok &= check(data[0] == i && data[1] == -i, "Growth preserves wrapped block order and channel alignment");
        queue.read_commit();
    }
    aoo::lockfree::queue<int> info;
    info.resize(4, 1);
    for (int i = 5; i <= 8; ++i) {
        auto data = queue.write_data();
        data[0] = i;
        data[1] = -i;
        queue.write_commit();
        info.write(i);
    }
    queue.resize_preserving(4);
    info.resize_preserving(2);
    ok &= check(queue.read_available() == 2 && queue.write_available() == 0
                && info.read_available() == 2 && info.write_available() == 0,
                "Shrinking a full receive buffer applies the new capacity immediately");
    for (int i = 7; i <= 8; ++i) {
        int metadata = 0;
        info.read(metadata);
        const auto data = queue.read_data();
        ok &= check(data[0] == i && data[1] == -i && metadata == i,
                    "Shrinking a wrapped receive buffer keeps the newest audio and matching metadata");
        queue.read_commit();
    }
    queue.write_data()[0] = 9;
    queue.write_commit();
    ok &= check(queue.read_data()[0] == 9, "A queue shrunk while full wraps the write head correctly");
    using sonoroom_playout::packets_retained_on_shrink;
    ok &= check(packets_retained_on_shrink(16, 10) == 9 && packets_retained_on_shrink(10, 10) == 9,
                "A shrinking packet queue reserves space for the next packet even if the backlog exactly fits");
    ok &= check(packets_retained_on_shrink(4, 10) == 4, "Shrinking leaves a short packet backlog intact");

    // --- Session-mode optional parameters (Chat mode tuning) ---
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f, 1.0f, 100.0f), 106.0f),
                "Optional jitterFloor allowance cap can be raised to 100 ms");
    ok &= check(nearlyEqual(jitterFloor(6, 1.0e6f, 0.0f, 100.0f), 110.0f),
                "Raised allowance cap still stacks the predictive cushion");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1) == 120,
                "Default afterLoss ceiling remains 120 ms");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1, 200) == 122,
                "Optional afterLoss maxAutoMs allows growth above 120 ms");
    ok &= check(afterLoss(200, 2, variableFloor, 1, 100, 1, 200) == 200,
                "Raised afterLoss ceiling still bounds the buffer");
    ok &= check(probe(40, 2, variableFloor, 12, 99, 5) == 38,
                "Default probe steps the buffer down when stable");
    ok &= check(probe(40, 2, variableFloor, 12, 99, 5, false) == 40,
                "probe with allowProbeDown=false holds the buffer steady");

    return ok ? 0 : 1;
}
