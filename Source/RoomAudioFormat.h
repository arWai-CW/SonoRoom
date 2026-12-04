#pragma once

namespace RoomAudioFormat
{
    inline double bandwidthKbps(int opusBitsPerSecond, int pcmBytesPerSample, double sampleRate)
    {
        return (opusBitsPerSecond > 0 ? opusBitsPerSecond : pcmBytesPerSample * 8 * sampleRate) / 1000.0;
    }
}
