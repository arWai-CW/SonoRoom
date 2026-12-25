#include "../Source/RoomAudioGate.h"

#include <atomic>
#include <cassert>
#include <iostream>
#include <thread>

int main()
{
    roomaudio::AudioGate gate;

    // 1. Nested lockControl() + ScopedControlSwap must never self-deadlock
    //    (mirrors RoomPeerReceiveInsert::prepare / release / setReceiveChannels).
    {
        auto control = gate.lockControl();
        {
            roomaudio::AudioGate::ScopedControlSwap swap(gate);
            roomaudio::AudioGate::ScopedAudioTryEnter audioDuringSwap(gate);
            assert(!audioDuringSwap.isEntered());
        }
        roomaudio::AudioGate::ScopedAudioTryEnter audioAfterSwap(gate);
        assert(audioAfterSwap.isEntered());
    }

    // 2. ScopedControlSwap must wait for an active audio reader to exit.
    std::atomic<bool> readerEntered { false };
    std::atomic<bool> swapFinished { false };
    std::atomic<bool> releaseReader { false };

    std::thread audioThread([&] {
        roomaudio::AudioGate::ScopedAudioTryEnter guard(gate);
        assert(guard.isEntered());
        readerEntered.store(true, std::memory_order_release);
        while (!releaseReader.load(std::memory_order_acquire))
            std::this_thread::yield();
    });

    while (!readerEntered.load(std::memory_order_acquire))
        std::this_thread::yield();

    std::thread controlThread([&] {
        roomaudio::AudioGate::ScopedControlSwap swap(gate);
        swapFinished.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(!swapFinished.load(std::memory_order_acquire));

    releaseReader.store(true, std::memory_order_release);
    audioThread.join();
    controlThread.join();
    assert(swapFinished.load(std::memory_order_acquire));

    std::cout << "RoomAudioGate tests passed.\n";
    return 0;
}
