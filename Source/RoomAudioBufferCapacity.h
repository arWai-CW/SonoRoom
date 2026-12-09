#pragma once

namespace roomaudio {
template <typename Buffer>
bool fits(const Buffer& buffer, int channels, int samples) noexcept
{
    return channels <= buffer.getNumChannels() && samples <= buffer.getNumSamples();
}
}
