// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomObsTransport.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

using roomstream::obs::kCapacityFrames;
using roomstream::obs::kChannels;
using roomstream::obs::kProtocolVersion;
using roomstream::obs::RingBuffer;
using roomstream::obs::RingHeader;
using roomstream::obs::SharedMemory;
using roomstream::obs::requiredSharedMemoryBytes;

static void require (bool condition, const char* message)
{
    if (! condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit (1);
    }
}

struct AlignedBuffer
{
    explicit AlignedBuffer (size_t bytes)
        : ptr (static_cast<uint8_t*> (::operator new (bytes, std::align_val_t (64)))),
          size (bytes)
    {
    }

    ~AlignedBuffer()
    {
        ::operator delete (ptr, std::align_val_t (64));
    }

    AlignedBuffer (const AlignedBuffer&) = delete;
    AlignedBuffer& operator= (const AlignedBuffer&) = delete;

    uint8_t* ptr;
    size_t size;
};

static float pattern (uint32_t frame, uint32_t channel)
{
    return static_cast<float> (frame * 4u + channel) + 0.25f;
}

static void fillPattern (std::vector<float>& buffer, uint32_t frameOffset)
{
    const size_t frames = buffer.size() / kChannels;
    for (size_t frame = 0; frame < frames; ++frame)
    {
        for (uint32_t channel = 0; channel < kChannels; ++channel)
            buffer[frame * kChannels + channel] = pattern (static_cast<uint32_t> (frameOffset + frame), channel);
    }
}

static void verifyPattern (const std::vector<float>& buffer, uint32_t frameOffset)
{
    const size_t frames = buffer.size() / kChannels;
    for (size_t frame = 0; frame < frames; ++frame)
    {
        for (uint32_t channel = 0; channel < kChannels; ++channel)
        {
            const float expected = pattern (static_cast<uint32_t> (frameOffset + frame), channel);
            if (buffer[frame * kChannels + channel] != expected)
            {
                std::cerr << "FAIL: sample mismatch at frame " << (frameOffset + frame)
                          << " channel " << channel << '\n';
                std::exit (1);
            }
        }
    }
}

static void testInitializeAndValidation()
{
    const size_t bytes = requiredSharedMemoryBytes();
    AlignedBuffer buffer (bytes);

    require (RingBuffer::initialize (buffer.ptr, buffer.size), "initialize succeeds");
    {
        RingBuffer ring (buffer.ptr, buffer.size);
        require (ring.isCompatible(), "fresh ring is compatible");
        require (ring.availableToRead() == 0, "fresh ring has nothing to read");
        require (ring.availableToWrite() == kCapacityFrames, "fresh ring is fully writable");
    }

    // Invalid magic byte must be rejected.
    auto* header = reinterpret_cast<RingHeader*> (buffer.ptr);
    header->magic = 0x12345678u;
    {
        RingBuffer ring (buffer.ptr, buffer.size);
        require (! ring.isCompatible(), "bad magic rejected");
    }

    require (RingBuffer::initialize (buffer.ptr, buffer.size), "re-initialize succeeds");
    header = reinterpret_cast<RingHeader*> (buffer.ptr);
    header->version = kProtocolVersion + 1u;
    {
        RingBuffer ring (buffer.ptr, buffer.size);
        require (! ring.isCompatible(), "bad version rejected");
    }

    require (RingBuffer::initialize (buffer.ptr, buffer.size), "re-initialize succeeds again");
    {
        RingBuffer truncated (buffer.ptr, sizeof (RingHeader));
        require (! truncated.isCompatible(), "truncated mapping rejected");
    }

    require (! RingBuffer::initialize (nullptr, bytes), "null memory rejected");
    require (! RingBuffer::initialize (buffer.ptr, bytes - 1), "oversized capacity rejected");
}

static void testWraparound()
{
    const uint32_t chunkFrames = 10000;
    AlignedBuffer buffer (requiredSharedMemoryBytes());
    require (RingBuffer::initialize (buffer.ptr, buffer.size), "initialize for wraparound");
    RingBuffer ring (buffer.ptr, buffer.size);

    std::vector<float> input (size_t (chunkFrames) * kChannels);
    std::vector<float> output (size_t (chunkFrames) * kChannels);

    fillPattern (input, 0);
    require (ring.write (input.data(), chunkFrames) == chunkFrames, "first write 10000 frames");
    require (ring.availableToRead() == chunkFrames, "availableToRead after first write");
    require (ring.availableToWrite() == kCapacityFrames - chunkFrames, "availableToWrite after first write");

    require (ring.read (output.data(), chunkFrames) == chunkFrames, "first read 10000 frames");
    verifyPattern (output, 0);
    require (ring.availableToRead() == 0, "empty after first read");

    // Second round starts at frame 10000 and wraps past 16384.
    fillPattern (input, chunkFrames);
    require (ring.write (input.data(), chunkFrames) == chunkFrames, "wrapped write 10000 frames");
    require (ring.availableToRead() == chunkFrames, "availableToRead after wrapped write");
    std::fill (output.begin(), output.end(), 0.0f);
    require (ring.read (output.data(), chunkFrames) == chunkFrames, "wrapped read 10000 frames");
    verifyPattern (output, chunkFrames);
    require (ring.availableToRead() == 0, "empty after wrapped read");
}

static void testFullBufferAndDiscard()
{
    AlignedBuffer buffer (requiredSharedMemoryBytes());
    require (RingBuffer::initialize (buffer.ptr, buffer.size), "initialize for full buffer");
    RingBuffer ring (buffer.ptr, buffer.size);

    const uint32_t extraFrames = 100;
    const uint32_t inputFrames = kCapacityFrames + extraFrames;
    std::vector<float> input (size_t (inputFrames) * kChannels);
    fillPattern (input, 0);

    require (ring.write (input.data(), inputFrames) == kCapacityFrames,
             "write clamps to availableToWrite");
    require (ring.availableToRead() == kCapacityFrames, "buffer full for reading");
    require (ring.availableToWrite() == 0, "buffer has no writable space");
    require (ring.write (input.data(), 1) == 0, "write into full buffer returns 0");

    std::vector<float> head (size_t (100) * kChannels);
    require (ring.read (head.data(), 100) == 100, "read 100 frames from full buffer");
    verifyPattern (head, 0);
    require (ring.availableToRead() == kCapacityFrames - 100, "availableToRead after partial read");
    require (ring.availableToWrite() == 100, "availableToWrite after partial read");

    std::vector<float> tail (size_t (100) * kChannels);
    fillPattern (tail, kCapacityFrames);
    require (ring.write (tail.data(), 100) == 100, "write refills freed space");
    require (ring.availableToWrite() == 0, "buffer full again");

    ring.discardAll();
    require (ring.availableToRead() == 0, "discardAll empties read side");
    require (ring.availableToWrite() == kCapacityFrames, "discardAll frees whole buffer");

    std::vector<float> after (size_t (16) * kChannels);
    fillPattern (after, 777);
    require (ring.write (after.data(), 16) == 16, "write after discardAll");
    std::vector<float> readBack (size_t (16) * kChannels, 0.0f);
    require (ring.read (readBack.data(), 16) == 16, "read after discardAll");
    verifyPattern (readBack, 777);
}

static void testHeartbeats()
{
    AlignedBuffer buffer (requiredSharedMemoryBytes());
    require (RingBuffer::initialize (buffer.ptr, buffer.size), "initialize for heartbeats");
    RingBuffer ring (buffer.ptr, buffer.size);

    const uint64_t t0 = 10'000'000ull;
    require (! ring.isConsumerActive (1500, t0), "never-touched consumer inactive");
    require (! ring.isProducerActive (1500, t0), "never-touched producer inactive");

    ring.touchProducer (t0);
    require (ring.isProducerActive (1500, t0), "producer active immediately");
    require (ring.isProducerActive (1500, t0 + 1500ull * 1000000ull), "producer active at max age");
    require (! ring.isProducerActive (1500, t0 + 1500ull * 1000000ull + 1ull), "producer stale past max age");
    require (! ring.isConsumerActive (1500, t0), "consumer still inactive");

    ring.touchConsumer (t0);
    require (ring.isConsumerActive (1500, t0), "consumer active immediately");

    ring.touchConsumer (t0 + 5000000000ull);
    require (ring.isConsumerActive (1500, t0 + 5000000000ull + 1500ull * 1000000ull),
             "consumer refreshed heartbeat active");
    require (! ring.isConsumerActive (1500, t0 + 5000000000ull + 1500ull * 1000000ull + 1ull),
             "consumer stale after refresh window");

    // Default-argument overloads use steadyClockNs().
    require (roomstream::obs::steadyClockNs() > 0, "steady clock is non-zero");
    require (RingBuffer::initialize (buffer.ptr, buffer.size), "re-init default heartbeat ring");
    RingBuffer ring2 (buffer.ptr, buffer.size);
    ring2.touchConsumer();
    require (ring2.isConsumerActive(), "default consumer heartbeat active");
    require (! ring2.isProducerActive(), "producer heartbeat independent");
    ring2.touchProducer();
    require (ring2.isProducerActive(), "default producer heartbeat active");
}

#ifndef _WIN32
static void testPosixSharedMemory()
{
    const std::string name = "/sonoroom_obs_test_"
        + std::to_string (static_cast<long long> (::getpid()));
    const size_t bytes = requiredSharedMemoryBytes();

    SharedMemory::unlink (name.c_str());

    {
        SharedMemory first = SharedMemory::openOrCreate (name.c_str(), bytes);
        require (first.isOpen(), "first shared memory open");
        require (! first.alreadyExisted(), "first open creates new mapping");
        require (first.size() == bytes, "first mapping size matches");
        require (RingBuffer::initialize (first.data(), first.size()), "initialize shared ring");

        RingBuffer ringA (first.data(), first.size());
        std::vector<float> inputA (size_t (512) * kChannels);
        fillPattern (inputA, 0);
        require (ringA.write (inputA.data(), 512) == 512, "write on first mapping");

        SharedMemory second = SharedMemory::openOrCreate (name.c_str(), bytes);
        require (second.isOpen(), "second shared memory open");
        require (second.alreadyExisted(), "second open attaches to existing mapping");
        require (second.size() == bytes, "second mapping size matches");

        RingBuffer ringB (second.data(), second.size());
        require (ringB.isCompatible(), "second mapping sees compatible header");
        require (ringB.availableToRead() == 512, "second mapping sees written frames");

        std::vector<float> outputB (size_t (512) * kChannels, 0.0f);
        require (ringB.read (outputB.data(), 512) == 512, "read on second mapping");
        verifyPattern (outputB, 0);

        // Reverse direction: write on second mapping, read on first.
        std::vector<float> inputB (size_t (256) * kChannels);
        fillPattern (inputB, 1000);
        require (ringB.write (inputB.data(), 256) == 256, "write on second mapping");

        std::vector<float> outputA (size_t (256) * kChannels, 0.0f);
        require (ringA.read (outputA.data(), 256) == 256, "read on first mapping");
        verifyPattern (outputA, 1000);
        require (ringA.availableToRead() == 0, "shared ring drained");
    }

    SharedMemory::unlink (name.c_str());
    const int fd = ::shm_open (name.c_str(), O_RDWR, 0600);
    require (fd < 0, "unlink removes shared memory name");
    if (fd >= 0)
        ::close (fd);
}
#endif

int main()
{
    testInitializeAndValidation();
    testWraparound();
    testFullBufferAndDiscard();
    testHeartbeats();
#ifndef _WIN32
    testPosixSharedMemory();
#endif

    std::cout << "RoomObsTransport tests passed\n";
    return 0;
}
