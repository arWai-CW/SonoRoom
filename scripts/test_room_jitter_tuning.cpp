#include "../Source/RoomJitterTuning.h"
#include "../deps/aoo/lib/src/lockfree.hpp"
#include "../deps/aoo/lib/src/sonoroom_playout.hpp"
#include <iostream>

int main()
{
    using namespace RoomJitterTuning;
    const auto check = [](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        return condition;
    };
    bool ok = true;
    ok &= check(jitterFloor(6, 0) == 6, "Stable network starts at the hardware floor");
    const auto variableFloor = jitterFloor(6, 64);
    ok &= check(variableFloor == 18, "RTT variance is converted to milliseconds before calculating the jitter allowance");
    ok &= check(probe(6, 2, variableFloor, 12, 9, 5) == 6, "Variation alone does not reset the active jitter buffer");
    ok &= check(afterLoss(6, 2, variableFloor, 1, 5, 1) == 18, "Sustained loss applies the measured jitter allowance");
    ok &= check(afterLoss(18, 2, variableFloor, 1, 5, 1) == 20, "Loss burst raises the buffer");
    ok &= check(afterLoss(20, 2, variableFloor, 0.1, 5, 1) == 20, "Loss adjustments are rate limited");
    ok &= check(afterLoss(20, 2, variableFloor, 1, 0.5f, 1) == 20, "Sporadic loss does not force growth");
    ok &= check(afterLoss(120, 2, variableFloor, 1, 100, 1) == 120, "Persistent losses cannot grow the buffer indefinitely");
    ok &= check(probe(20, 2, variableFloor, 3, 9, 5) == 20, "No decrease immediately after loss");
    ok &= check(probe(20, 2, variableFloor, 12, 2, 5) == 20, "No decrease during probe cooldown");
    ok &= check(probe(20, 2, variableFloor, 12, 9, 5) == 18, "Stable stream steps down to the jitter floor");
    ok &= check(probe(18, 2, jitterFloor(6, 0), 12, 9, 5) == 16, "Recovery probes downward one block at a time");

    ok &= check(!sonoroom_playout::has_callback_reserve(0, 120, 48000, 128, 48000)
                && !sonoroom_playout::has_callback_reserve(1, 120, 48000, 128, 48000),
                "Retransmit wait ends when the queue cannot cover a callback");
    ok &= check(sonoroom_playout::has_callback_reserve(2, 120, 48000, 128, 48000),
                "A full callback of queued audio leaves time for retransmits");
    ok &= check(sonoroom_playout::has_callback_reserve(1, 120, 24000, 240, 48000)
                && !sonoroom_playout::has_callback_reserve(1, 120, 48000, 128, 44100),
                "Compare encoded and output frame counts at their own rates");

    sonoroom_playout::backlog_cut_gate cut_gate;
    ok &= check(!cut_gate.advance(true, true, 199, 1000)
                && !cut_gate.advance(false, true, 1, 1000)
                && !cut_gate.advance(true, true, 199, 1000)
                && cut_gate.advance(true, true, 1, 1000),
                "A cut needs 200 ms of uninterrupted excess encoded backlog");
    cut_gate.cut(1000);
    ok &= check(!cut_gate.advance(true, true, 99, 1000)
                && cut_gate.advance(true, true, 1, 1000)
                && !cut_gate.advance(true, false, 100, 1000)
                && !cut_gate.advance(true, true, 199, 1000),
                "Cuts are at least 100 ms apart and wait again after concealment");
    const float queued[][8] = {{1, 1, 1, 1, 1, 1, 1, 1},
                                {0.2f, 0, 0.2f, 0, 0.2f, 0, 0.2f, 0},
                                {0, 1, 0, 1, 0, 1, 0, 1},
                                {}};
    const auto cut = sonoroom_playout::quietest_cut(4, 8, [&](int i){ return queued[i]; });
    ok &= check(cut == 1, "Cut selects the quietest multichannel block with a queued successor");
    float joined[8];
    sonoroom_playout::join_cut(queued[1], queued[2], joined, 4, 3, 2);
    ok &= check(joined[0] == queued[1][0] && joined[1] == 0
                && std::abs(joined[3] * joined[3] - 0.5f) < 0.00001f
                && joined[4] == 0 && joined[5] == 1 && joined[6] == 0 && joined[7] == 1,
                "Equal-power cut joins channels independently and leaves samples after the overlap unchanged");

    sonoroom_playout::short_gap_concealer<float> playout;
    playout.setup(4, 2, 1000);
    ok &= check(!playout.can_conceal(), "A new stream cannot conceal without real audio");
    float history[] = {1, 10, 2, 20, 3, 30, 4, 40};
    playout.remember_and_blend(history, 4);
    float concealed[8]{};
    ok &= check(playout.can_conceal(), "Recent PCM can bridge a short underrun");
    playout.conceal(concealed, 4);
    ok &= check(playout.recovering(), "A pending fade back to real audio blocks cuts");
    ok &= check(concealed[0] == 4 && concealed[1] == 40 && concealed[6] == 1 && concealed[7] == 10,
                "Concealment starts at the last sample and keeps channels aligned");
    playout.remember_and_blend(history, 4);
    ok &= check(!playout.recovering(), "The fade clears after blending into real audio");
    ok &= check(history[2] == 2 && history[3] == 20, "Recovery completes the fade into new PCM");
    for (int i = 0; i < 22; ++i){
        playout.conceal(concealed, 4);
    }
    ok &= check(playout.can_conceal() && concealed[6] != 0 && concealed[7] != 0,
                "An extended outage remains covered even without codec PLC");
    float codec_plc[8] = {10, 100, 10, 100, 10, 100, 10, 100};
    ok &= check(playout.needs_codec(4), "Long outages request codec PLC");
    playout.conceal(concealed, 4, codec_plc);
    ok &= check(concealed[0] == 5.5f && concealed[1] == 55.0f,
                "Codec PLC is blended with reflected audio");
    playout.conceal(concealed, 4);
    playout.conceal(concealed, 4);
    ok &= check(!playout.can_conceal() && concealed[6] != 0 && concealed[7] != 0,
                "Concealment fades out and stops at the 100 ms cap");
    playout.reset();
    ok &= check(!playout.can_conceal(), "Reset discards pre-disconnect audio");

    playout.setup(10, 2, 1000);
    float steady[20], decayed_plc[20] = {}, tail[20];
    std::fill_n(steady, 20, 1.0f);
    playout.remember_and_blend(steady, 10);
    for (int elapsed_ms = 0; elapsed_ms <= 80; elapsed_ms += 10){
        playout.conceal(tail, 10, decayed_plc);
        if (elapsed_ms == 50 || elapsed_ms == 80){
            ok &= check(*std::min_element(tail, tail + 20) >= 0.5f,
                        "Reflected audio sustains the outage fade at 50 and 80 ms despite decayed PLC");
        }
    }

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
    return ok ? 0 : 1;
}
