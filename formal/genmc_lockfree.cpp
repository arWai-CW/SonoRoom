// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Dual-mode lock-free memory-ordering verification harness.
//
// 1. Under GenMC (weak-memory model checker, C++11/RC11 atomics):
//      genmc -- formal/genmc_lockfree.cpp
//    Tests pure C++11 acquire/release/seq_cst skeletons matching our 4 primitives:
//      - RoomAudioGate
//      - RoomSharedReverbSync::DestinationDirtyFlag
//      - RoomObsTransport::RingBuffer (initState CAS + SPSC)
//      - RoomMultitrackRecorder::StemRingBuffer (SPSC planar)
// 2. Standalone C++17 (CI & TSan):
//      clang++ -O1 -g -std=c++17 -pthread -Wall -Wextra -Werror -ISource \
//              -fsanitize=thread formal/genmc_lockfree.cpp -o /tmp/genmc_lf
//      /tmp/genmc_lf
//    Exercises the ACTUAL production headers under ThreadSanitizer!

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <iostream>

#ifdef __GENMC__

#include <pthread.h>

// Minimal RC11/C++11 memory-model proofs matching SonoRoom's exact orderings.
static std::atomic<uint32_t> g_gateState { 0 };
static int g_gatePayloadA = 0;
static int g_gatePayloadB = 0;
static constexpr uint32_t kPauseBit = 0x80000000u;
static constexpr uint32_t kReaderMask = 0x7fffffffu;

static void* gateControlThread(void*)
{
    g_gateState.fetch_or(kPauseBit, std::memory_order_acq_rel);
    while ((g_gateState.load(std::memory_order_acquire) & kReaderMask) != 0u) {
    }
    g_gatePayloadA = 42;
    g_gatePayloadB = 42;
    g_gateState.fetch_and(~kPauseBit, std::memory_order_release);
    return nullptr;
}

static void* gateAudioThread(void*)
{
    uint32_t cur = g_gateState.load(std::memory_order_acquire);
    if ((cur & kPauseBit) == 0u &&
        g_gateState.compare_exchange_strong(cur, cur + 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
        const int a = g_gatePayloadA;
        const int b = g_gatePayloadB;
        assert(a == b); // Audio block must never observe torn swap state.
        g_gateState.fetch_sub(1u, std::memory_order_release);
    }
    return nullptr;
}

static std::atomic<bool> g_dirty { false };
static int g_dirtyVal = 0;

static void* dirtyProducer(void*)
{
    g_dirtyVal = 7;
    g_dirty.store(true, std::memory_order_release);
    return nullptr;
}

static void* dirtyConsumer(void*)
{
    if (g_dirty.load(std::memory_order_acquire) && g_dirty.exchange(false, std::memory_order_acq_rel)) {
        assert(g_dirtyVal == 7); // release->acquire synchronizes payload write.
    }
    return nullptr;
}

static std::atomic<uint64_t> g_spscWrite { 0 };
static std::atomic<uint64_t> g_spscRead { 0 };
static int g_spscSlot = 0;

static void* spscProducer(void*)
{
    const uint64_t w = g_spscWrite.load(std::memory_order_relaxed);
    const uint64_t r = g_spscRead.load(std::memory_order_acquire);
    if (w - r < 1) {
        g_spscSlot = 99;
        g_spscWrite.store(w + 1, std::memory_order_release);
    }
    return nullptr;
}

static void* spscConsumer(void*)
{
    const uint64_t r = g_spscRead.load(std::memory_order_relaxed);
    const uint64_t w = g_spscWrite.load(std::memory_order_acquire);
    if (w > r) {
        assert(g_spscSlot == 99); // Consumer must observe producer's written data.
        g_spscRead.store(r + 1, std::memory_order_release);
    }
    return nullptr;
}

int main()
{
    pthread_t t1, t2;
    pthread_create(&t1, nullptr, gateControlThread, nullptr);
    pthread_create(&t2, nullptr, gateAudioThread, nullptr);
    pthread_join(t1, nullptr);
    pthread_join(t2, nullptr);

    pthread_create(&t1, nullptr, dirtyProducer, nullptr);
    pthread_create(&t2, nullptr, dirtyConsumer, nullptr);
    pthread_join(t1, nullptr);
    pthread_join(t2, nullptr);

    pthread_create(&t1, nullptr, spscProducer, nullptr);
    pthread_create(&t2, nullptr, spscConsumer, nullptr);
    pthread_join(t1, nullptr);
    pthread_join(t2, nullptr);
    return 0;
}

#else // Standalone / ThreadSanitizer verification of actual production headers

#include "RoomAudioGate.h"
#include "RoomMultitrackRecorder.h"
#include "RoomObsTransport.h"
#include "RoomSharedReverbSync.h"

#include <cstring>
#include <new>
#include <thread>
#include <vector>

namespace
{

void require(bool cond, const char* msg)
{
    if (!cond) {
        std::cerr << "FAIL: " << msg << '\n';
        std::abort();
    }
}

void verifyAudioGate()
{
    roomaudio::AudioGate gate;
    int payloadA = 0;
    int payloadB = 0;
    std::atomic<bool> stop { false };

    std::thread audio([&] {
        while (!stop.load(std::memory_order_acquire)) {
            roomaudio::AudioGate::ScopedAudioTryEnter guard(gate);
            if (guard.isEntered()) {
                const int a = payloadA;
                const int b = payloadB;
                require(a == b, "AudioGate observed torn swap payload");
            }
        }
    });

    for (int i = 1; i <= 5000; ++i) {
        roomaudio::AudioGate::ScopedControlSwap swap(gate);
        payloadA = i;
        payloadB = i;
    }

    stop.store(true, std::memory_order_release);
    audio.join();
}

void verifyDestinationDirtyFlag()
{
    roomsharedreverb::DestinationDirtyFlag flag(false);
    std::atomic<int> version { 0 };
    int observedVersion = 0;
    std::atomic<bool> done { false };

    std::thread consumer([&] {
        for (;;) {
            const bool synced = flag.syncIfDirty([&] {
                observedVersion = version.load(std::memory_order_acquire);
            });
            if (!synced && done.load(std::memory_order_acquire)) {
                // One final check after observing done to prove no markDirty was lost.
                flag.syncIfDirty([&] {
                    observedVersion = version.load(std::memory_order_acquire);
                });
                break;
            }
        }
    });

    constexpr int kUpdates = 5000;
    for (int i = 1; i <= kUpdates; ++i) {
        version.store(i, std::memory_order_release);
        flag.markDirty();
        if ((i & 31) == 0)
            std::this_thread::yield();
    }
    done.store(true, std::memory_order_release);
    consumer.join();

    require(observedVersion == kUpdates, "DestinationDirtyFlag lost final dirty notification");
}

void verifyObsRingBufferInitAndSpsc()
{
    const std::size_t bytes = roomstream::obs::requiredSharedMemoryBytes();
    uint8_t* raw = static_cast<uint8_t*>(::operator new(bytes, std::align_val_t(64)));
    std::memset(raw, 0, bytes);

    constexpr int kInitThreads = 4;
    std::atomic<int> ready { 0 };
    std::atomic<bool> go { false };
    std::atomic<int> ok { 0 };
    std::vector<std::thread> initThreads;
    for (int i = 0; i < kInitThreads; ++i) {
        initThreads.emplace_back([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire))
                std::this_thread::yield();
            if (roomstream::obs::RingBuffer::ensureInitialized(raw, bytes))
                ok.fetch_add(1, std::memory_order_relaxed);
        });
    }
    while (ready.load(std::memory_order_acquire) < kInitThreads)
        std::this_thread::yield();
    go.store(true, std::memory_order_release);
    for (auto& t : initThreads)
        t.join();
    require(ok.load() == kInitThreads, "concurrent ensureInitialized failed");

    roomstream::obs::RingBuffer producerRing(raw, bytes);
    roomstream::obs::RingBuffer consumerRing(raw, bytes);
    require(producerRing.isCompatible() && consumerRing.isCompatible(), "rings compatible");

    constexpr uint32_t kTotalFrames = 65536u;
    constexpr uint32_t kChunk = 64u;
    constexpr uint32_t kCh = roomstream::obs::kChannels;

    std::thread producer([&] {
        std::vector<float> buf(std::size_t(kChunk) * kCh);
        uint32_t sent = 0;
        while (sent < kTotalFrames) {
            for (uint32_t f = 0; f < kChunk; ++f) {
                const float v = static_cast<float>(sent + f);
                buf[f * kCh + 0] = v;
                buf[f * kCh + 1] = -v;
            }
            uint32_t offset = 0;
            while (offset < kChunk) {
                const uint32_t n = producerRing.write(buf.data() + offset * kCh, kChunk - offset);
                offset += n;
                if (n == 0)
                    std::this_thread::yield();
            }
            sent += kChunk;
        }
    });

    std::thread consumer([&] {
        std::vector<float> buf(std::size_t(kChunk) * kCh);
        uint32_t got = 0;
        while (got < kTotalFrames) {
            const uint32_t n = consumerRing.read(buf.data(), kChunk);
            for (uint32_t f = 0; f < n; ++f) {
                const float expected = static_cast<float>(got + f);
                require(buf[f * kCh + 0] == expected, "Obs RingBuffer L sample mismatch");
                require(buf[f * kCh + 1] == -expected, "Obs RingBuffer R sample mismatch");
            }
            got += n;
            if (n == 0)
                std::this_thread::yield();
        }
    });

    producer.join();
    consumer.join();
    ::operator delete(raw, std::align_val_t(64));
}

void verifyStemRingBufferSpsc()
{
    roomrecorder::StemRingBuffer ring;
    ring.prepare(2, 256);

    constexpr int kTotalSamples = 65536;
    constexpr int kChunk = 64;

    std::thread producer([&] {
        std::vector<float> l(kChunk), r(kChunk);
        const float* ptrs[2] = { l.data(), r.data() };
        int sent = 0;
        while (sent < kTotalSamples) {
            for (int i = 0; i < kChunk; ++i) {
                l[static_cast<std::size_t>(i)] = static_cast<float>(sent + i);
                r[static_cast<std::size_t>(i)] = static_cast<float>(-(sent + i));
            }
            int offset = 0;
            while (offset < kChunk) {
                const float* offPtrs[2] = { l.data() + offset, r.data() + offset };
                const int n = ring.pushPlanar(offPtrs, 2, kChunk - offset);
                offset += n;
                if (n == 0)
                    std::this_thread::yield();
            }
            (void)ptrs;
            sent += kChunk;
        }
    });

    std::thread consumer([&] {
        std::vector<float> l(kChunk), r(kChunk);
        float* ptrs[2] = { l.data(), r.data() };
        int got = 0;
        while (got < kTotalSamples) {
            const int n = ring.popPlanar(ptrs, 2, kChunk);
            for (int i = 0; i < n; ++i) {
                const float expected = static_cast<float>(got + i);
                require(l[static_cast<std::size_t>(i)] == expected, "StemRingBuffer L mismatch");
                require(r[static_cast<std::size_t>(i)] == -expected, "StemRingBuffer R mismatch");
            }
            got += n;
            if (n == 0)
                std::this_thread::yield();
        }
    });

    producer.join();
    consumer.join();
}

} // namespace

int main()
{
    verifyAudioGate();
    verifyDestinationDirtyFlag();
    verifyObsRingBufferInitAndSpsc();
    verifyStemRingBufferSpsc();
    std::cout << "genmc_lockfree (TSan/standalone mode) passed\n";
    return 0;
}

#endif // __GENMC__
