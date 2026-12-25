#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>

namespace roompeerreceive
{
template <typename SwapFn>
inline int reorderRange(int count, int from, int to, SwapFn&& swapFn)
{
    if (count <= 0 || from < 0 || from >= count)
        return from;
    const int clampedTo = std::clamp(to, 0, count - 1);
    if (from < clampedTo) {
        for (int i = from; i < clampedTo; ++i)
            swapFn(i, i + 1);
    } else if (from > clampedTo) {
        for (int i = from; i > clampedTo; --i)
            swapFn(i, i - 1);
    }
    return clampedTo;
}

template <typename Container>
inline int reorderRange(Container& items, int from, int to)
{
    const int count = static_cast<int>(items.size());
    return reorderRange(count, from, to, [&](int a, int b) {
        using std::swap;
        swap(items[static_cast<std::size_t>(a)], items[static_cast<std::size_t>(b)]);
    });
}

template <typename Slots, typename Enabled, typename Process>
void processChain(Slots& slots, Enabled&& enabled, Process&& process)
{
    for (auto& slot : slots)
        if (enabled(slot))
            process(slot);
}

template <typename Buffer, typename Effect>
Buffer& localAudio(Buffer& networkAudio, Buffer& scratch, int channels, int samples, Effect&& effect)
{
    if (channels < 1 || channels > networkAudio.getNumChannels()
        || networkAudio.getNumChannels() > scratch.getNumChannels()
        || samples < 1 || samples > scratch.getNumSamples()
        || samples > networkAudio.getNumSamples())
        return networkAudio;

    for (int channel = 0; channel < networkAudio.getNumChannels(); ++channel)
        scratch.copyFrom(channel, 0, networkAudio, channel, 0, samples);

    effect(scratch, channels, samples);
    return scratch;
}
}
