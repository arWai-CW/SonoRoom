#pragma once

namespace roomaudio {
template <typename Buffer>
bool fits(const Buffer& buffer, int channels, int samples) noexcept
{
    return channels <= buffer.getNumChannels() && samples <= buffer.getNumSamples();
}

// Regression guard: sharedReverbBuffer is consumed on the RT thread behind fits()
// checks and is never allowed to allocate there. It MUST be pre-sized in
// ensureBuffers() with at least `requiredChannels` channels and `numSamples` samples,
// otherwise every shared-reverb fits() gate fails and the whole chain (host send
// meter, plugin processing, wet send meter, local wet output) is silently skipped.
constexpr bool needsSharedReverbResize(int bufferChannels, int bufferSamples,
                                       int requiredChannels, int numSamples) noexcept
{
    return bufferChannels < requiredChannels || bufferSamples < numSamples;
}
}
