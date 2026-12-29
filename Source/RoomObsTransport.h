// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

// Cross-platform Named Shared Memory + lock-free SPSC RingBuffer transport
// for streaming audio from SonoRoom to an OBS plugin. Header-only, C++17,
// no JUCE dependency.
//
// Threading & memory-ordering contract:
// - Single producer: write(), touchProducer() (no locks, release-store writePos).
// - Single consumer: read(), discardAll(), touchConsumer() (no locks, release-store readPos).
// - Multi-caller startup: ensureInitialized() serializes concurrent initializers
//   via acq_rel CAS on initState (kInitUninitialized -> kInitInProgress -> kInitReady).
// - Cross-process safety: all shared header fields are always-lock-free atomics
//   padded to 64-byte cache-line boundaries; RingBuffer copies using compile-time
//   kChannels stride so concurrent header mutation cannot cause OOB memory access.

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace roomstream::obs
{

inline constexpr uint32_t kProtocolMagic = 0x53524F42u; // "SROB"
inline constexpr uint32_t kProtocolVersion = 1u;
inline constexpr uint32_t kSampleRate = 48000u;
inline constexpr uint32_t kChannels = 2u;
inline constexpr uint32_t kCapacityFrames = 16384u; // power of 2

#ifdef _WIN32
inline constexpr const char* kSharedMemoryName = "Local\\SonoRoom.ObsAudio.v1";
#else
inline constexpr const char* kSharedMemoryName = "/sonoroom_obs_audio_v1";
#endif

inline std::string defaultSharedMemoryName()
{
#ifdef _WIN32
    return std::string(kSharedMemoryName);
#else
    // Keep under macOS PSHMNAMLEN (31 chars) even for 10-digit UIDs.
    return "/sonoroom_obs_v1_" + std::to_string(static_cast<unsigned long long>(::geteuid()));
#endif
}

inline uint64_t steadyClockNs() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t> (
        std::chrono::duration_cast<std::chrono::nanoseconds> (now).count());
}

inline constexpr uint32_t kInitUninitialized = 0u;
inline constexpr uint32_t kInitInProgress = 1u;
inline constexpr uint32_t kInitReady = 2u;

// Header is padded to cache-line boundaries so producer and consumer do not
// share cache lines for their hot atomics.
struct alignas(64) RingHeader
{
    std::atomic<uint32_t> magic;
    std::atomic<uint32_t> version;
    std::atomic<uint32_t> sampleRate;
    std::atomic<uint32_t> channels;
    std::atomic<uint32_t> capacityFrames;
    std::atomic<uint32_t> initState;

    alignas(64) std::atomic<uint64_t> writePos;
    alignas(64) std::atomic<uint64_t> readPos;
    alignas(64) std::atomic<uint64_t> consumerHeartbeatNs;
    alignas(64) std::atomic<uint64_t> producerHeartbeatNs;
};

static_assert (std::atomic<uint64_t>::is_always_lock_free,
               "RingHeader requires lock-free 64-bit atomics for cross-process shared memory");
static_assert (std::atomic<uint32_t>::is_always_lock_free,
               "RingHeader requires lock-free 32-bit atomics for cross-process shared memory");
static_assert (sizeof (std::atomic<uint32_t>) == sizeof (uint32_t),
               "RingHeader atomic uint32_t layout must match uint32_t");
static_assert (alignof (std::atomic<uint32_t>) == alignof (uint32_t),
               "RingHeader atomic uint32_t alignment must match uint32_t");
static_assert (alignof (RingHeader) == 64, "RingHeader must be cache-line aligned");

inline constexpr size_t headerStorageBytes() noexcept
{
    return (sizeof (RingHeader) + size_t (63)) & ~size_t (63);
}

inline constexpr size_t requiredSharedMemoryBytes (uint32_t capacityFrames = kCapacityFrames,
                                                   uint32_t channels = kChannels) noexcept
{
    return headerStorageBytes()
        + size_t (capacityFrames) * size_t (channels) * sizeof (float);
}

class SharedMemory
{
public:
    SharedMemory() noexcept = default;

    ~SharedMemory()
    {
        close();
    }

    SharedMemory (const SharedMemory&) = delete;
    SharedMemory& operator= (const SharedMemory&) = delete;

    SharedMemory (SharedMemory&& other) noexcept
        : data_ (other.data_),
          size_ (other.size_),
          alreadyExisted_ (other.alreadyExisted_)
#ifdef _WIN32
          , mappingHandle_ (other.mappingHandle_)
#endif
    {
        other.data_ = nullptr;
        other.size_ = 0;
        other.alreadyExisted_ = false;
#ifdef _WIN32
        other.mappingHandle_ = nullptr;
#endif
    }

    SharedMemory& operator= (SharedMemory&& other) noexcept
    {
        if (this != &other)
        {
            close();
            data_ = other.data_;
            size_ = other.size_;
            alreadyExisted_ = other.alreadyExisted_;
#ifdef _WIN32
            mappingHandle_ = other.mappingHandle_;
            other.mappingHandle_ = nullptr;
#endif
            other.data_ = nullptr;
            other.size_ = 0;
            other.alreadyExisted_ = false;
        }
        return *this;
    }

    static SharedMemory openOrCreate (const char* name, size_t bytes) noexcept
    {
        SharedMemory result;

        if (name == nullptr || bytes == 0)
            return result;

#ifdef _WIN32
        const DWORD sizeHigh = static_cast<DWORD> ((static_cast<uint64_t> (bytes) >> 32) & 0xFFFFFFFFu);
        const DWORD sizeLow = static_cast<DWORD> (static_cast<uint64_t> (bytes) & 0xFFFFFFFFu);

        HANDLE handle = CreateFileMappingA (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                            sizeHigh, sizeLow, name);
        if (handle == nullptr)
            return result;

        const bool existed = (GetLastError() == ERROR_ALREADY_EXISTS);

        void* view = MapViewOfFile (handle, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
        if (view == nullptr)
        {
            CloseHandle (handle);
            return result;
        }

        result.data_ = static_cast<uint8_t*> (view);
        result.size_ = bytes;
        result.alreadyExisted_ = existed;
        result.mappingHandle_ = handle;
        return result;
#else
        bool existed = false;
        int fd = shm_open (name, O_RDWR | O_CREAT | O_EXCL, 0600);

        if (fd < 0 && errno == EEXIST)
        {
            fd = shm_open (name, O_RDWR, 0600);
            existed = true;
        }

        if (fd < 0)
            return result;

        if (!existed)
            (void)::fchmod(fd, 0600);

        struct stat st {};
        if (fstat (fd, &st) != 0)
        {
            ::close (fd);
            if (! existed)
                ::shm_unlink (name);
            return result;
        }

        const mode_t fileType = st.st_mode & S_IFMT;
#ifdef __APPLE__
        // On macOS (XNU), fstat() on a shm_open() fd reports permission bits with S_IFMT == 0.
        const bool isRegularOrShm = (fileType == 0 || fileType == S_IFREG);
#else
        const bool isRegularOrShm = (fileType == S_IFREG);
#endif
        if (!isRegularOrShm || st.st_uid != ::geteuid() || (st.st_mode & 0777) != 0600) {
            ::close(fd);
            if (!existed)
                ::shm_unlink(name);
            return result;
        }

        const bool needsResize = ! existed
            || (st.st_size >= 0 && static_cast<size_t> (st.st_size) < bytes);

        if (needsResize && ftruncate (fd, static_cast<off_t> (bytes)) != 0)
        {
            ::close (fd);
            if (! existed)
                ::shm_unlink (name);
            return result;
        }

        void* view = mmap (nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close (fd);

        if (view == MAP_FAILED)
        {
            if (! existed)
                ::shm_unlink (name);
            return result;
        }

        result.data_ = static_cast<uint8_t*> (view);
        result.size_ = bytes;
        result.alreadyExisted_ = existed;
        return result;
#endif
    }

    bool isOpen() const noexcept
    {
        return data_ != nullptr;
    }

    bool alreadyExisted() const noexcept
    {
        return alreadyExisted_;
    }

    uint8_t* data() noexcept
    {
        return data_;
    }

    const uint8_t* data() const noexcept
    {
        return data_;
    }

    size_t size() const noexcept
    {
        return size_;
    }

    void close() noexcept
    {
#ifdef _WIN32
        if (data_ != nullptr)
            UnmapViewOfFile (data_);
        if (mappingHandle_ != nullptr)
            CloseHandle (mappingHandle_);
        mappingHandle_ = nullptr;
#else
        if (data_ != nullptr)
            ::munmap (data_, size_);
#endif
        data_ = nullptr;
        size_ = 0;
    }

    // Removes the name from the system namespace. Active mappings remain valid.
    static void unlink (const char* name) noexcept
    {
        if (name == nullptr)
            return;
#ifndef _WIN32
        ::shm_unlink (name);
#else
        // Windows section objects are released when the last handle closes.
        (void) name;
#endif
    }

private:
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
    bool alreadyExisted_ = false;
#ifdef _WIN32
    void* mappingHandle_ = nullptr;
#endif
};

class RingBuffer
{
public:
    RingBuffer (uint8_t* memory, size_t bytes) noexcept
        : memory_ (memory),
          bytes_ (bytes)
    {
        if (memory_ != nullptr && bytes_ >= sizeof (RingHeader))
        {
            header_ = reinterpret_cast<RingHeader*> (memory_);
            data_ = memory_ + headerStorageBytes();
            if (header_->initState.load (std::memory_order_acquire) == kInitReady)
                capacityFrames_ = header_->capacityFrames.load (std::memory_order_relaxed);
        }
    }

    static bool initialize (uint8_t* memory, size_t bytes,
                            uint32_t capacityFrames = kCapacityFrames,
                            uint32_t channels = kChannels,
                            uint32_t sampleRate = kSampleRate) noexcept
    {
        if (memory == nullptr || capacityFrames == 0
            || (capacityFrames & (capacityFrames - 1u)) != 0
            || channels == 0)
            return false;

        const size_t required = requiredSharedMemoryBytes (capacityFrames, channels);
        if (bytes < required)
            return false;

        if ((reinterpret_cast<uintptr_t> (memory) % alignof (RingHeader)) != 0)
            return false;

        std::memset (memory, 0, required);

        RingHeader* header = ::new (static_cast<void*> (memory)) RingHeader;
        header->magic.store (kProtocolMagic, std::memory_order_relaxed);
        header->version.store (kProtocolVersion, std::memory_order_relaxed);
        header->sampleRate.store (sampleRate, std::memory_order_relaxed);
        header->channels.store (channels, std::memory_order_relaxed);
        header->capacityFrames.store (capacityFrames, std::memory_order_relaxed);
        header->writePos.store (0, std::memory_order_relaxed);
        header->readPos.store (0, std::memory_order_relaxed);
        header->consumerHeartbeatNs.store (0, std::memory_order_relaxed);
        header->producerHeartbeatNs.store (0, std::memory_order_relaxed);
        header->initState.store (kInitReady, std::memory_order_release);
        return true;
    }

    // Race-free initialization across concurrent producer/consumer startups.
    static bool ensureInitialized (uint8_t* memory, size_t bytes,
                                   uint32_t capacityFrames = kCapacityFrames,
                                   uint32_t channels = kChannels,
                                   uint32_t sampleRate = kSampleRate) noexcept
    {
        if (memory == nullptr || bytes < sizeof (RingHeader))
            return false;
        if ((reinterpret_cast<uintptr_t> (memory) % alignof (RingHeader)) != 0)
            return false;

        RingBuffer probe (memory, bytes);
        if (probe.isCompatible())
            return true;

        const size_t required = requiredSharedMemoryBytes (capacityFrames, channels);
        if (capacityFrames == 0 || (capacityFrames & (capacityFrames - 1u)) != 0
            || channels == 0 || bytes < required)
            return false;

        auto* header = reinterpret_cast<RingHeader*> (memory);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (50);
        constexpr int kMaxReinitAttempts = 8;
        int attempts = 0;
        while (attempts < kMaxReinitAttempts)
        {
            uint32_t expected = header->initState.load (std::memory_order_acquire);
            if (expected == kInitInProgress)
            {
                while (header->initState.load (std::memory_order_acquire) == kInitInProgress)
                {
                    if (std::chrono::steady_clock::now() >= deadline)
                        return false;
                    std::this_thread::yield();
                }

                RingBuffer verified (memory, bytes);
                if (verified.isCompatible())
                    return true;
                if (std::chrono::steady_clock::now() >= deadline)
                    return false;
                ++attempts;
                continue;
            }

            if (expected == kInitReady)
            {
                RingBuffer verified (memory, bytes);
                if (verified.isCompatible())
                    return true;
            }

            // Transition uninitialized, incompatible/corrupt kInitReady, or bogus
            // state atomically to kInitInProgress so at most one caller initializes.
            if (header->initState.compare_exchange_strong (expected, kInitInProgress,
                                                           std::memory_order_acq_rel,
                                                           std::memory_order_acquire))
            {
                std::memset (memory + headerStorageBytes(), 0,
                             size_t (capacityFrames) * size_t (channels) * sizeof (float));
                header->magic.store (kProtocolMagic, std::memory_order_relaxed);
                header->version.store (kProtocolVersion, std::memory_order_relaxed);
                header->sampleRate.store (sampleRate, std::memory_order_relaxed);
                header->channels.store (channels, std::memory_order_relaxed);
                header->capacityFrames.store (capacityFrames, std::memory_order_relaxed);
                header->writePos.store (0, std::memory_order_relaxed);
                header->readPos.store (0, std::memory_order_relaxed);
                header->consumerHeartbeatNs.store (0, std::memory_order_relaxed);
                header->producerHeartbeatNs.store (0, std::memory_order_relaxed);
                header->initState.store (kInitReady, std::memory_order_release);
                return true;
            }

            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            ++attempts;
            std::this_thread::yield();
        }

        RingBuffer finalCheck (memory, bytes);
        return finalCheck.isCompatible();
    }

    bool isCompatible() const noexcept
    {
        if (header_ == nullptr)
            return false;

        if (header_->initState.load (std::memory_order_acquire) != kInitReady)
            return false;
        if (header_->magic.load (std::memory_order_relaxed) != kProtocolMagic)
            return false;
        if (header_->version.load (std::memory_order_relaxed) != kProtocolVersion)
            return false;
        if (header_->sampleRate.load (std::memory_order_relaxed) != kSampleRate)
            return false;
        if (header_->channels.load (std::memory_order_relaxed) != kChannels)
            return false;

        const uint32_t capacity = header_->capacityFrames.load (std::memory_order_relaxed);
        if (capacity == 0 || (capacity & (capacity - 1u)) != 0)
            return false;
        if (capacityFrames_ == 0 || capacity != capacityFrames_)
            return false;

        if (bytes_ < requiredSharedMemoryBytes(capacityFrames_, kChannels))
            return false;

        return true;
    }

    uint32_t availableToRead() const noexcept
    {
        if (! isCompatible())
            return 0;

        const uint64_t writePos = header_->writePos.load (std::memory_order_acquire);
        const uint64_t readPos = header_->readPos.load (std::memory_order_relaxed);
        if (writePos <= readPos)
            return 0;

        const uint64_t used = writePos - readPos;
        return used >= capacityFrames_ ? capacityFrames_ : static_cast<uint32_t> (used);
    }

    uint32_t availableToWrite() const noexcept
    {
        if (! isCompatible())
            return 0;

        const uint64_t writePos = header_->writePos.load (std::memory_order_relaxed);
        const uint64_t readPos = header_->readPos.load (std::memory_order_acquire);
        const uint64_t used = writePos >= readPos ? writePos - readPos : 0;
        if (used >= capacityFrames_)
            return 0;

        return capacityFrames_ - static_cast<uint32_t> (used);
    }

    uint32_t write (const float* interleaved, uint32_t frames) noexcept
    {
        if (interleaved == nullptr || frames == 0 || ! isCompatible())
            return 0;

        const uint64_t writePos = header_->writePos.load (std::memory_order_relaxed);
        const uint64_t readPos = header_->readPos.load (std::memory_order_acquire);
        const uint64_t used = writePos >= readPos ? writePos - readPos : 0;

        if (used >= capacityFrames_)
            return 0;

        const uint32_t freeFrames = capacityFrames_ - static_cast<uint32_t> (used);
        const uint32_t toWrite = frames < freeFrames ? frames : freeFrames;

        copyIntoRing(data_, kChannels, capacityFrames_, writePos, interleaved, toWrite);
        header_->writePos.store (writePos + toWrite, std::memory_order_release);
        return toWrite;
    }

    uint32_t read (float* interleaved, uint32_t frames) noexcept
    {
        if (interleaved == nullptr || frames == 0 || ! isCompatible())
            return 0;

        const uint64_t readPos = header_->readPos.load (std::memory_order_relaxed);
        const uint64_t writePos = header_->writePos.load (std::memory_order_acquire);
        if (writePos <= readPos)
            return 0;

        const uint64_t used = writePos - readPos;
        const uint32_t available = used >= capacityFrames_
            ? capacityFrames_ : static_cast<uint32_t> (used);
        const uint32_t toRead = frames < available ? frames : available;

        copyOutOfRing(data_, kChannels, capacityFrames_, readPos, interleaved, toRead);
        header_->readPos.store (readPos + toRead, std::memory_order_release);
        return toRead;
    }

    void discardAll() noexcept
    {
        if (header_ == nullptr)
            return;

        const uint64_t writePos = header_->writePos.load (std::memory_order_acquire);
        header_->readPos.store (writePos, std::memory_order_release);
    }

    void touchConsumer (uint64_t nowNs = steadyClockNs()) noexcept
    {
        if (header_ != nullptr)
            header_->consumerHeartbeatNs.store (nowNs, std::memory_order_release);
    }

    void touchProducer (uint64_t nowNs = steadyClockNs()) noexcept
    {
        if (header_ != nullptr)
            header_->producerHeartbeatNs.store (nowNs, std::memory_order_release);
    }

    bool isConsumerActive (uint64_t maxAgeMs = 1500,
                           uint64_t nowNs = steadyClockNs()) const noexcept
    {
        if (header_ == nullptr)
            return false;
        return isHeartbeatFresh (header_->consumerHeartbeatNs.load (std::memory_order_acquire),
                                 maxAgeMs, nowNs);
    }

    bool isProducerActive (uint64_t maxAgeMs = 1500,
                           uint64_t nowNs = steadyClockNs()) const noexcept
    {
        if (header_ == nullptr)
            return false;
        return isHeartbeatFresh (header_->producerHeartbeatNs.load (std::memory_order_acquire),
                                 maxAgeMs, nowNs);
    }

private:
    template <bool IntoRing>
    static void transferRingFrames (uint8_t* ringData, uint32_t channels, uint32_t capacity,
                                    uint64_t framePos, void* linearBuffer, uint32_t frames) noexcept
    {
        const uint32_t mask = capacity - 1u;
        const uint32_t start = static_cast<uint32_t> (framePos) & mask;
        const uint32_t first = frames < (capacity - start) ? frames : (capacity - start);
        const size_t stride = size_t (channels) * sizeof (float);
        const size_t firstBytes = size_t (first) * stride;
        const size_t restBytes = size_t (frames - first) * stride;
        auto* linearBytes = static_cast<uint8_t*> (linearBuffer);

        if constexpr (IntoRing)
        {
            std::memcpy (ringData + size_t (start) * stride, linearBytes, firstBytes);
            if (restBytes > 0)
                std::memcpy (ringData, linearBytes + firstBytes, restBytes);
        }
        else
        {
            std::memcpy (linearBytes, ringData + size_t (start) * stride, firstBytes);
            if (restBytes > 0)
                std::memcpy (linearBytes + firstBytes, ringData, restBytes);
        }
    }

    static void copyIntoRing (uint8_t* data, uint32_t channels, uint32_t capacity,
                              uint64_t framePos, const float* source, uint32_t frames) noexcept
    {
        transferRingFrames<true> (data, channels, capacity, framePos,
                                  const_cast<float*> (source), frames);
    }

    static void copyOutOfRing (const uint8_t* data, uint32_t channels, uint32_t capacity,
                               uint64_t framePos, float* destination, uint32_t frames) noexcept
    {
        transferRingFrames<false> (const_cast<uint8_t*> (data), channels, capacity, framePos,
                                   destination, frames);
    }

    static bool isHeartbeatFresh (uint64_t heartbeatNs, uint64_t maxAgeMs,
                                  uint64_t nowNs) noexcept
    {
        if (heartbeatNs == 0)
            return false;
        if (nowNs < heartbeatNs)
            return true;
        return (nowNs - heartbeatNs) <= maxAgeMs * 1000000ull;
    }

    uint8_t* memory_ = nullptr;
    size_t bytes_ = 0;
    RingHeader* header_ = nullptr;
    uint8_t* data_ = nullptr;
    uint32_t capacityFrames_ = 0;
};

} // namespace roomstream::obs
