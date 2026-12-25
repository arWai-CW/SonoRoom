// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace roomaudio
{

// Lock-free reader gate for real-time audio threads with yielding control-thread swaps.
// - Audio thread calls ScopedAudioTryEnter: single atomic CAS, zero syscalls, RTSan-safe.
// - Control thread calls ScopedControlSwap: serializes writers with a mutex, sets the
//   pause bit, and yields until any in-flight audio block exits. Keep the swapped region
//   O(1) (pointer/flag swaps only) and run prepareToPlay()/releaseResources() outside it.
class AudioGate
{
public:
    class ScopedAudioTryEnter
    {
    public:
        explicit ScopedAudioTryEnter(AudioGate& g) noexcept : gate(g)
        {
            uint32_t current = gate.state.load(std::memory_order_acquire);
            while ((current & kPauseBit) == 0u) {
                if (gate.state.compare_exchange_weak(
                        current, current + 1u,
                        std::memory_order_acq_rel, std::memory_order_acquire)) {
                    entered = true;
                    return;
                }
            }
        }

        ~ScopedAudioTryEnter() noexcept
        {
            if (entered)
                gate.state.fetch_sub(1u, std::memory_order_release);
        }

        ScopedAudioTryEnter(const ScopedAudioTryEnter&) = delete;
        ScopedAudioTryEnter& operator=(const ScopedAudioTryEnter&) = delete;

        bool isEntered() const noexcept { return entered; }

    private:
        AudioGate& gate;
        bool entered = false;
    };

    class ScopedControlSwap
    {
    public:
        explicit ScopedControlSwap(AudioGate& g) : gate(g), writerLock(g.writerMutex)
        {
            gate.state.fetch_or(kPauseBit, std::memory_order_acq_rel);
            while ((gate.state.load(std::memory_order_acquire) & kReaderMask) != 0u)
                std::this_thread::yield();
        }

        ~ScopedControlSwap() noexcept
        {
            gate.state.fetch_and(~kPauseBit, std::memory_order_release);
        }

        ScopedControlSwap(const ScopedControlSwap&) = delete;
        ScopedControlSwap& operator=(const ScopedControlSwap&) = delete;

    private:
        AudioGate& gate;
        std::unique_lock<std::recursive_mutex> writerLock;
    };

    std::unique_lock<std::recursive_mutex> lockControl()
    {
        return std::unique_lock<std::recursive_mutex>(writerMutex);
    }

private:
    static constexpr uint32_t kPauseBit = 0x80000000u;
    static constexpr uint32_t kReaderMask = 0x7fffffffu;

    std::atomic<uint32_t> state { 0u };
    std::recursive_mutex writerMutex;
};

} // namespace roomaudio
