#pragma once

namespace roompeerreceive
{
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
