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

    using sonoroom_playout::packet_deadline;
    const auto packetDuration = 120.0 / 48000;
    const auto callbackDuration = 128.0 / 48000;
    const auto deadline = packet_deadline(1.0, 2, packetDuration, callbackDuration);
    ok &= check(deadline > 1.0018 && deadline < 1.0019,
                "Subtract one callback and decode time from the scheduled play time");
    const auto following = packet_deadline(1.0, 3, packetDuration, callbackDuration);
    ok &= check(following > deadline + 0.0024 && following < deadline + 0.0026,
                "Newly decoded audio extends the scheduled play time");
    const auto laterCallback = packet_deadline(1.0 + callbackDuration - packetDuration, 2,
                                               packetDuration, callbackDuration);
    ok &= check(laterCallback > deadline + 0.00016 && laterCallback < deadline + 0.00017,
                "The callback position and resampler remainder anchor the deadline");
    ok &= check(packet_deadline(1.0, 0, packetDuration, callbackDuration) < 1.0,
                "An empty reserve cannot extend a deadline beyond the output position");
    ok &= check(!sonoroom_playout::can_conceal_missing(0.0, deadline)
                && !sonoroom_playout::can_conceal_missing(deadline - 0.0001, deadline)
                && sonoroom_playout::can_conceal_missing(deadline, deadline),
                "A missing block is concealed only after a receive drain at or past its deadline");

    using sonoroom_playout::backlog_playout_rate;
    ok &= check(backlog_playout_rate(0, 4, 3, 120, 180, 128, 48000) == 1.0
                && backlog_playout_rate(2, 4, 3, 120, 128, 128, 48000) == 1.0,
                "Backlog drain requires contiguous audio and a full accelerated callback");
    ok &= check(backlog_playout_rate(1, 1, 3, 120, 180, 128, 48000) == 1.0,
                "Backlog drain preserves the target reserve");
    ok &= check(backlog_playout_rate(1, 2, 3, 120, 180, 128, 48000) > 1.0
                && backlog_playout_rate(3, 4, 3, 120, 180, 128, 48000)
                == sonoroom_playout::max_backlog_rate,
                "Backlog drain increases with excess reserve up to the rate limit");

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
    using sonoroom_playout::encoded_queue_capacity;
    ok &= check(encoded_queue_capacity(4, 0, 120, 48000, true) == 44
                && encoded_queue_capacity(4, 0, 120, 48000, false) == 12,
                "Reserve encoded reordering space without increasing the decoded target");
    ok &= check(encoded_queue_capacity(4, 50, 128, 48000, true) == 51
                && encoded_queue_capacity(4, 0, 128, 48000, true) == 42,
                "Give pending packets room to drain across a target decrease");
    return ok ? 0 : 1;
}
