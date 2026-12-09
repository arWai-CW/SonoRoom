#include "../Source/RoomMixerPan.h"

#include <array>
#include <cassert>
#include <iostream>

int main()
{
    constexpr std::array channels { 1, 2, 1 };
    constexpr int groups = channels.size();
    std::array<std::array<float, 2>, groups> panners {};
    const auto count = [&](int group) { return channels[group]; };
    const auto read = [&](int group, int channel) { return panners[group][channel]; };
    const auto write = [&](int group, int channel, float pan) { panners[group][channel] = pan; };

    assert(roommixer::getParticipantPan(0, count, read) == 0.0f);
    for (const float pan : { -1.0f, -0.5f, 0.0f, 0.5f, 1.0f }) {
        roommixer::setParticipantPan(pan, groups, count, write);
        assert(panners[0][0] == pan && panners[2][0] == pan);
        assert(panners[1][0] <= panners[1][1]);
        assert((panners[1][0] + panners[1][1]) / 2.0f == pan);
        assert(roommixer::getParticipantPan(groups, count, read) == pan);
    }

    roommixer::setParticipantPan(0.0f, groups, count, write);
    assert(panners[1][0] == -1.0f && panners[1][1] == 1.0f);
    std::cout << "Participant pan moves all groups and preserves stereo ordering.\n";
}
