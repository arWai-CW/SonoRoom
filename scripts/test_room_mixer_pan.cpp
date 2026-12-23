#include "../Source/RoomMixerPan.h"

#include <array>
#include <cassert>
#include <iostream>

int main()
{
    constexpr std::array channels { 1, 2, 1 };
    constexpr int groups = channels.size();
    std::array<std::array<float, 2>, groups> panners {};
    std::array<float, groups> baselineHalfWidth { 0.0f, 1.0f, 0.0f };
    const auto count = [&](int group) { return channels[group]; };
    const auto read = [&](int group, int channel) { return panners[group][channel]; };
    const auto halfWidth = [&](int group) { return baselineHalfWidth[group]; };
    const auto write = [&](int group, int channel, float pan) { panners[group][channel] = pan; };

    assert(roommixer::getParticipantPan(0, count, read) == 0.0f);
    for (const float pan : { -1.0f, -0.5f, 0.0f, 0.5f, 1.0f }) {
        roommixer::setParticipantPan(pan, groups, count, halfWidth, write);
        assert(panners[0][0] == pan && panners[2][0] == pan);
        assert(panners[1][0] <= panners[1][1]);
        assert((panners[1][0] + panners[1][1]) / 2.0f == pan);
        assert(roommixer::getParticipantPan(groups, count, read) == pan);
    }

    // Full-width stereo (-1, +1) restores (-1, +1) after panning to either extreme and back to C
    panners[1] = { -1.0f, 1.0f };
    baselineHalfWidth[1] = 1.0f;
    roommixer::setParticipantPan(1.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == 1.0f && panners[1][1] == 1.0f);
    roommixer::setParticipantPan(0.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == -1.0f && panners[1][1] == 1.0f);
    roommixer::setParticipantPan(-1.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == -1.0f && panners[1][1] == -1.0f);
    roommixer::setParticipantPan(0.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == -1.0f && panners[1][1] == 1.0f);

    // Custom narrow stereo (-0.25, +0.25) squeezes near edges and restores (-0.25, +0.25) at C
    panners[1] = { -0.25f, 0.25f };
    baselineHalfWidth[1] = 0.25f;
    roommixer::setParticipantPan(0.5f, groups, count, halfWidth, write);
    assert(panners[1][0] == 0.25f && panners[1][1] == 0.75f);
    roommixer::setParticipantPan(0.875f, groups, count, halfWidth, write);
    assert(panners[1][0] == 0.75f && panners[1][1] == 1.0f);
    roommixer::setParticipantPan(1.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == 1.0f && panners[1][1] == 1.0f);
    roommixer::setParticipantPan(0.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == -0.25f && panners[1][1] == 0.25f);

    // Swapped stereo (+0.25, -0.25) preserves reversed ordering after round-tripping through -1
    panners[1] = { 0.25f, -0.25f };
    baselineHalfWidth[1] = -0.25f;
    roommixer::setParticipantPan(-0.5f, groups, count, halfWidth, write);
    assert(panners[1][0] == -0.25f && panners[1][1] == -0.75f);
    assert(roommixer::getParticipantPan(groups, count, read) == -0.5f);
    roommixer::setParticipantPan(-1.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == -1.0f && panners[1][1] == -1.0f);
    roommixer::setParticipantPan(0.0f, groups, count, halfWidth, write);
    assert(panners[1][0] == 0.25f && panners[1][1] == -0.25f);

    std::cout << "Participant pan moves all groups and non-destructively preserves stereo width.\n";
}
