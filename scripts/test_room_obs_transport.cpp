// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomObsTransport.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <string>
#include <thread>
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

static void testChannelMutationAndZeroCapacity()
{
    const size_t bytes = requiredSharedMemoryBytes();
    AlignedBuffer buffer(bytes);
    std::memset(buffer.ptr, 0, buffer.size);

    // A RingBuffer constructed before initialization has capacityFrames_ == 0
    // and must remain incompatible even after the backing memory is initialized.
    RingBuffer staleRing(buffer.ptr, buffer.size);
    require(RingBuffer::initialize(buffer.ptr, buffer.size), "initialize after stale RingBuffer");
    require(!staleRing.isCompatible(), "zero-capacity RingBuffer stays incompatible");

    std::vector<float> dummy(size_t(16) * kChannels, 1.0f);
    require(staleRing.write(dummy.data(), 16) == 0, "zero-capacity RingBuffer rejects write");
    require(staleRing.read(dummy.data(), 16) == 0, "zero-capacity RingBuffer rejects read");

    RingBuffer ring(buffer.ptr, buffer.size);
    require(ring.isCompatible(), "fresh RingBuffer is compatible");

    constexpr uint32_t kTestFrames = 64u;
    constexpr size_t kGuardFloats = 32u;
    constexpr float kGuardSentinel = -9999.5f;

    std::vector<float> src(size_t(kTestFrames) * kChannels + kGuardFloats, kGuardSentinel);
    for (uint32_t f = 0; f < kTestFrames; ++f)
        for (uint32_t ch = 0; ch < kChannels; ++ch)
            src[f * kChannels + ch] = pattern(f, ch);

    std::vector<float> dst(size_t(kTestFrames) * kChannels + kGuardFloats, kGuardSentinel);

    // Deterministic mutation: mutating header->channels must be rejected by isCompatible().
    auto* header = reinterpret_cast<RingHeader*>(buffer.ptr);
    header->channels = 1024u;
    require(!ring.isCompatible(), "mutated header->channels rejected");
    require(ring.write(src.data(), kTestFrames) == 0, "write rejected when header->channels mutated");
    require(ring.read(dst.data(), kTestFrames) == 0, "read rejected when header->channels mutated");
    for (size_t i = size_t(kTestFrames) * kChannels; i < dst.size(); ++i)
        require(dst[i] == kGuardSentinel, "read guard sentinel untouched after rejected read");

    // Restore valid channels and exercise concurrent mutation of header->channels
    // while write() and read() run repeatedly. Even if header->channels flips
    // between isCompatible() and copyIntoRing/copyOutOfRing, transfer stride must
    // remain kChannels so guard sentinels are never overwritten.
    header->channels = kChannels;
    require(ring.isCompatible(), "restored header->channels compatible");

    std::atomic<bool> stopMutating{false};
    std::thread mutator([header, &stopMutating] {
        uint32_t iter = 0;
        while (!stopMutating.load(std::memory_order_relaxed)) {
            header->channels = (iter++ & 1u) ? 4096u : kChannels;
        }
    });

    for (int i = 0; i < 2000; ++i) {
        const uint32_t written = ring.write(src.data(), kTestFrames);
        require(written == 0 || written == kTestFrames, "concurrent write returns 0 or full block");

        const uint32_t readCount = ring.read(dst.data(), kTestFrames);
        require(readCount == 0 || readCount == kTestFrames, "concurrent read returns 0 or full block");

        for (size_t g = size_t(kTestFrames) * kChannels; g < dst.size(); ++g)
            require(dst[g] == kGuardSentinel, "concurrent read never overflows past kChannels stride");
    }

    stopMutating.store(true, std::memory_order_relaxed);
    mutator.join();
    header->channels = kChannels;
}

#ifndef _WIN32
static void testPosixSharedMemoryHardening()
{
    const std::string defaultName = roomstream::obs::defaultSharedMemoryName();
    const std::string uidSuffix = std::to_string(static_cast<unsigned long long>(::geteuid()));
    require(defaultName.size() <= 30, "default POSIX shared memory name fits within macOS PSHMNAMLEN");
    require(defaultName.rfind(uidSuffix) == defaultName.size() - uidSuffix.size(),
            "default POSIX shared memory name is scoped to effective UID");

    const std::string badModeName = "/sonoroom_obs_perm_" + std::to_string(static_cast<long long>(::getpid()));
    const size_t bytes = requiredSharedMemoryBytes();

    SharedMemory::unlink(badModeName.c_str());

    // Pre-create a segment with overly permissive 0666 mode.
    const mode_t prevPermUmask = ::umask(0);
    const int fd = ::shm_open(badModeName.c_str(), O_RDWR | O_CREAT | O_EXCL, 0666);
    ::umask(prevPermUmask);
    require(fd >= 0, "pre-create permissive shm object");
    (void)::fchmod(fd, 0666);
    require(::ftruncate(fd, static_cast<off_t>(bytes)) == 0, "ftruncate permissive shm object");
    ::close(fd);

    {
        SharedMemory rejected = SharedMemory::openOrCreate(badModeName.c_str(), bytes);
        require(!rejected.isOpen(), "openOrCreate rejects existing 0666 segment");
    }

    // Verify openOrCreate did not unlink the rejected existing segment.
    const int stillThere = ::shm_open(badModeName.c_str(), O_RDWR, 0600);
    require(stillThere >= 0, "rejected existing segment was not unlinked");
    if (stillThere >= 0)
        ::close(stillThere);

    SharedMemory::unlink(badModeName.c_str());

    // Verify creating a new segment succeeds under a restrictive umask and enforces 0600.
    const std::string umaskName = "/sonoroom_obs_umask_" + std::to_string(static_cast<long long>(::getpid()));
    SharedMemory::unlink(umaskName.c_str());

#ifdef __linux__
    const mode_t testUmask = 0277;
#else
    const mode_t testUmask = 0077;
#endif
    const mode_t previousUmask = ::umask(testUmask);
    SharedMemory created = SharedMemory::openOrCreate(umaskName.c_str(), bytes);
    ::umask(previousUmask);

    require(created.isOpen(), "openOrCreate succeeds under restrictive umask");
    require(!created.alreadyExisted(), "umask test created new segment");

    const int checkFd = ::shm_open(umaskName.c_str(), O_RDWR, 0600);
    require(checkFd >= 0, "re-open newly created segment to inspect mode");
    struct stat st {
    };
    require(::fstat(checkFd, &st) == 0, "fstat newly created segment");
#ifdef __APPLE__
    require((st.st_mode & S_IFMT) == 0 || S_ISREG(st.st_mode), "segment is regular file or macOS shm");
#else
    require(S_ISREG(st.st_mode), "segment is regular file");
#endif
    require(st.st_uid == ::geteuid(), "segment owned by effective UID");
    require((st.st_mode & 0777) == 0600, "segment has exact 0600 permissions");
    ::close(checkFd);

    created.close();
    SharedMemory::unlink(umaskName.c_str());
}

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

static void testEnsureInitializedContentionAndCorruption()
{
    const size_t bytes = requiredSharedMemoryBytes();

    // 1. Fresh zeroed buffer initialized concurrently by many threads.
    {
        AlignedBuffer buffer(bytes);
        std::memset(buffer.ptr, 0, buffer.size);

        constexpr int kThreads = 8;
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> successes{0};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int i = 0; i < kThreads; ++i) {
            threads.emplace_back([&] {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire))
                    std::this_thread::yield();
                if (RingBuffer::ensureInitialized(buffer.ptr, buffer.size))
                    successes.fetch_add(1, std::memory_order_relaxed);
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads)
            std::this_thread::yield();
        go.store(true, std::memory_order_release);
        for (auto& t : threads)
            t.join();

        require(successes.load() == kThreads, "all threads succeed initializing fresh buffer");
        RingBuffer ring(buffer.ptr, buffer.size);
        require(ring.isCompatible(), "concurrently initialized fresh ring is compatible");
    }

    // 2. Corrupt kInitReady header (bad magic/capacity) repaired concurrently via CAS.
    for (int round = 0; round < 32; ++round) {
        AlignedBuffer buffer(bytes);
        require(RingBuffer::initialize(buffer.ptr, buffer.size), "seed valid header");
        auto* header = reinterpret_cast<RingHeader*>(buffer.ptr);
        if ((round % 3) == 0)
            header->magic = 0xDEADBEEFu;
        else if ((round % 3) == 1)
            header->capacityFrames = 0u;
        else
            header->initState.store(0xBAD00001u, std::memory_order_release);

        constexpr int kThreads = 8;
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> successes{0};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int i = 0; i < kThreads; ++i) {
            threads.emplace_back([&] {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire))
                    std::this_thread::yield();
                if (RingBuffer::ensureInitialized(buffer.ptr, buffer.size))
                    successes.fetch_add(1, std::memory_order_relaxed);
            });
        }
        while (ready.load(std::memory_order_acquire) < kThreads)
            std::this_thread::yield();
        go.store(true, std::memory_order_release);
        for (auto& t : threads)
            t.join();

        require(successes.load() == kThreads, "all threads succeed repairing corrupt header");
        RingBuffer ring(buffer.ptr, buffer.size);
        require(ring.isCompatible(), "repaired ring is compatible");
        require(ring.availableToRead() == 0, "repaired ring is empty");
        require(ring.availableToWrite() == kCapacityFrames, "repaired ring has full capacity");
    }

    // 3. Invalid arguments fail cleanly without clobbering a header.
    {
        AlignedBuffer buffer(bytes);
        std::memset(buffer.ptr, 0, buffer.size);
        require(!RingBuffer::ensureInitialized(buffer.ptr, bytes, 300u), "non-power-of-two capacity rejected");
        require(!RingBuffer::ensureInitialized(buffer.ptr, sizeof(RingHeader)), "undersized buffer rejected");
        auto* header = reinterpret_cast<RingHeader*>(buffer.ptr);
        require(header->initState.load(std::memory_order_acquire) == roomstream::obs::kInitUninitialized,
                "rejected ensureInitialized leaves initState untouched");
    }

    // 4. Stuck kInitInProgress times out cleanly instead of running unlocked initialize().
    {
        AlignedBuffer buffer(bytes);
        std::memset(buffer.ptr, 0, buffer.size);
        auto* header = reinterpret_cast<RingHeader*>(buffer.ptr);
        header->initState.store(roomstream::obs::kInitInProgress, std::memory_order_release);
        require(!RingBuffer::ensureInitialized(buffer.ptr, buffer.size),
                "stuck kInitInProgress returns false on timeout");
        require(header->initState.load(std::memory_order_acquire) == roomstream::obs::kInitInProgress,
                "timeout does not force-reset stuck kInitInProgress");
    }
}

int main()
{
    testInitializeAndValidation();
    testWraparound();
    testFullBufferAndDiscard();
    testHeartbeats();
    testChannelMutationAndZeroCapacity();
    testEnsureInitializedContentionAndCorruption();
#ifndef _WIN32
    testPosixSharedMemory();
    testPosixSharedMemoryHardening();
#endif

    std::cout << "RoomObsTransport tests passed\n";
    return 0;
}
