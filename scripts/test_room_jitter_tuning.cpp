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
    using sonoroom_playout::can_wait_for_resend;
    ok &= check(!can_wait_for_resend(0, 128, 128), "An empty playout queue cannot wait for retransmission");
    ok &= check(!can_wait_for_resend(1, 120, 128), "A partial callback cannot wait for retransmission");
    ok &= check(can_wait_for_resend(2, 120, 128), "A queued callback can wait for retransmission");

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
    queue.grow_preserving(2);
    queue.grow_preserving(8);
    ok &= check(queue.read_available() == 2 && queue.write_available() == 2, "Growth retains both queued blocks");
    queue.write_data()[0] = 4;
    queue.write_data()[1] = -4;
    queue.write_commit();
    for (int i = 2; i <= 4; ++i) {
        const auto data = queue.read_data();
        ok &= check(data[0] == i && data[1] == -i, "Growth preserves wrapped block order and channel alignment");
        queue.read_commit();
    }
    return ok ? 0 : 1;
}
