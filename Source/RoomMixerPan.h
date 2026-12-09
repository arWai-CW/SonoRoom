#pragma once

#include <algorithm>

namespace roommixer
{
template <typename Count, typename Write>
void setParticipantPan(float pan, int groups, Count count, Write write)
{
    pan = std::clamp(pan, -1.0f, 1.0f);
    for (int group = 0; group < groups; ++group) {
        const int channels = count(group);
        for (int channel = 0; channel < channels; ++channel) {
            const float position = channels != 2 ? pan
                : channel == 0 ? -1.0f + 2.0f * std::max(pan, 0.0f)
                               :  1.0f + 2.0f * std::min(pan, 0.0f);
            write(group, channel, position);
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
