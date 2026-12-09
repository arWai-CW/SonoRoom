#include "../Source/RoomPeerReceiveAudio.h"

#include <array>
#include <cassert>
#include <iostream>

struct Buffer
{
    int getNumChannels() const { return 3; }
    int getNumSamples() const { return 4; }

    void copyFrom(int dest, int destStart, const Buffer& source, int chan, int sourceStart, int count)
    {
        for (int i = 0; i < count; ++i)
            data[dest][destStart + i] = source.data[chan][sourceStart + i];
    }

    std::array<std::array<float, 4>, 3> data {};
};

int main()
{
    Buffer network, scratch;
    network.data = {{{ 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 }}};
    const auto original = network.data;

    for (int channels : { 1, 2 }) {
        auto& local = roompeerreceive::localAudio(network, scratch, channels, 4,
            [](Buffer& audio, int chans, int samples) {
                for (int channel = 0; channel < chans; ++channel)
                    for (int i = 0; i < samples; ++i)
                        audio.data[channel][i] *= 0.5f;
            });

        assert(&local == &scratch);
        assert(network.data == original);
        for (int channel = 0; channel < 3; ++channel)
            for (int sample = 0; sample < 4; ++sample)
                assert(local.data[channel][sample] == original[channel][sample] * (channel < channels ? 0.5f : 1.0f));
    }

    const auto mustNotRun = [](Buffer&, int, int) { assert(false); };
    assert(&roompeerreceive::localAudio(network, scratch, 2, 5, mustNotRun) == &network);
    assert(&roompeerreceive::localAudio(network, scratch, 0, 4, mustNotRun) == &network);
    std::cout << "Receive insert isolation passed for mono, stereo and oversized blocks.\n";
}
