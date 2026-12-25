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

    struct Effect { float gain, offset; bool bypassed = false; };
    std::array<Effect, 3> chain {{{ 1, 1 }, { 2, 0 }, { 1, 3 }}};
    const auto render = [&] {
        return roompeerreceive::localAudio(network, scratch, 2, 4,
            [&](Buffer& audio, int chans, int samples) {
                roompeerreceive::processChain(chain, [](const auto& effect) { return !effect.bypassed; },
                    [&](const auto& effect) {
                        for (int ch = 0; ch < chans; ++ch)
                            for (int i = 0; i < samples; ++i)
                                audio.data[ch][i] = audio.data[ch][i] * effect.gain + effect.offset;
                    });
            }).data;
    };
    assert(render()[0][0] == 7);
    std::swap(chain[0], chain[1]);
    assert(render()[0][0] == 6);
    std::swap(chain[0], chain[1]);
    chain[1].bypassed = true;
    const auto bypassed = render();
    assert(bypassed[0][0] == 5 && bypassed[1][0] == 9);
    assert(bypassed[2] == original[2]);
    assert(network.data == original);
    std::cout << "Receive chain order, middle-slot bypass and source isolation passed.\n";
    std::cout << "Receive insert isolation passed for mono, stereo and oversized blocks.\n";

    // Insert-and-shift reorder helper tests
    {
        // Drag up: 3 -> 0
        std::array<int, 4> items { 10, 20, 30, 40 };
        assert(roompeerreceive::reorderRange(items, 3, 0) == 0);
        assert((items == std::array<int, 4> { 40, 10, 20, 30 }));

        // Drag down: 0 -> 3
        items = { 10, 20, 30, 40 };
        assert(roompeerreceive::reorderRange(items, 0, 3) == 3);
        assert((items == std::array<int, 4> { 20, 30, 40, 10 }));

        // Adjacent swap up and down
        items = { 10, 20, 30, 40 };
        assert(roompeerreceive::reorderRange(items, 2, 1) == 1);
        assert((items == std::array<int, 4> { 10, 30, 20, 40 }));
        assert(roompeerreceive::reorderRange(items, 1, 2) == 2);
        assert((items == std::array<int, 4> { 10, 20, 30, 40 }));

        // Same index no-op
        assert(roompeerreceive::reorderRange(items, 1, 1) == 1);
        assert((items == std::array<int, 4> { 10, 20, 30, 40 }));

        // Out-of-bounds destination clamped, out-of-bounds source ignored
        assert(roompeerreceive::reorderRange(items, 1, 99) == 3);
        assert((items == std::array<int, 4> { 10, 30, 40, 20 }));
        assert(roompeerreceive::reorderRange(items, 3, -5) == 0);
        assert((items == std::array<int, 4> { 20, 10, 30, 40 }));
        const auto beforeInvalid = items;
        assert(roompeerreceive::reorderRange(items, -1, 2) == -1);
        assert(items == beforeInvalid);
        assert(roompeerreceive::reorderRange(items, 4, 0) == 4);
        assert(items == beforeInvalid);

        // Partial count (occupied subset of fixed-capacity storage)
        std::array<int, 5> slots { 1, 2, 3, -1, -1 };
        auto swapPair = [&](int a, int b) { std::swap(slots[a], slots[b]); };
        assert(roompeerreceive::reorderRange(3, 2, 4, swapPair) == 2);
        assert((slots == std::array<int, 5> { 1, 2, 3, -1, -1 }));
        assert(roompeerreceive::reorderRange(3, 2, 0, swapPair) == 0);
        assert((slots == std::array<int, 5> { 3, 1, 2, -1, -1 }));
    }
    std::cout << "Receive insert reorderRange tests passed.\n";
}
