#pragma once

#include <algorithm>

namespace roommixer
{
template <typename Count, typename Read, typename Write>
void setParticipantPan(float pan, int groups, Count count, Read read, Write write)
{
    pan = std::clamp(pan, -1.0f, 1.0f);
    const float availableHalfWidth = std::min(1.0f + pan, 1.0f - pan);
    for (int group = 0; group < groups; ++group) {
        const int channels = count(group);
        if (channels == 2) {
            const float halfWidth = (read(group, 1) - read(group, 0)) * 0.5f;
            const float squeezed = std::clamp(halfWidth, -availableHalfWidth, availableHalfWidth);
            write(group, 0, pan - squeezed);
            write(group, 1, pan + squeezed);
        } else {
            for (int channel = 0; channel < channels; ++channel)
                write(group, channel, pan);
        }
    }
}

template <typename Count, typename Read>
float getParticipantPan(int groups, Count count, Read read)
{
    float total = 0.0f;
    int totalChannels = 0;
    for (int group = 0; group < groups; ++group) {
        const int channels = count(group);
        for (int channel = 0; channel < channels; ++channel)
            total += read(group, channel);
        totalChannels += channels;
    }
    return totalChannels > 0 ? total / totalChannels : 0.0f;
}
}
