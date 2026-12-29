// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: pure C++17 RT-safe multi-track lossless stem recording engine.
// Zero JUCE dependencies — safe to compile and unit-test standalone.
#pragma once

#include "RoomThreadSafety.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace roomrecorder
{

inline constexpr std::size_t kDefaultRingCapacity = 262144; // ~5.46s @ 48kHz
inline constexpr int kMaxPeerStems = 32;
inline constexpr int kDrainChunkSamples = 4096;
inline constexpr int kDefaultDrainIntervalMs = 15;
inline constexpr std::size_t kMaxStemNameLength = 64;

enum class BusStem : int { Master = 0, MixMinus, Self, SharedAux1, SharedAux2, Count };

inline constexpr int kNumBusStems = static_cast<int>(BusStem::Count);
inline constexpr int kTotalSlots = kNumBusStems + kMaxPeerStems;

enum class SlotState : uint8_t { Inactive = 0, PendingActivation, Active, Draining };

using WriteCallback = std::function<bool(const float* const* channels, int numChannels, int numSamples)>;
using CloseCallback = std::function<void()>;

inline std::size_t utf8SafeTruncateLength(std::string_view s, std::size_t maxBytes) noexcept
{
    if (s.size() <= maxBytes)
        return s.size();
    std::size_t len = maxBytes;
    while (len > 0 && (static_cast<unsigned char>(s[len]) & 0xC0u) == 0x80u)
        --len;
    return len;
}

inline std::string sanitizeStemName(std::string_view raw, std::string_view fallback = "Track")
{
    std::string out;
    out.reserve(std::min(raw.size(), kMaxStemNameLength));

    for (unsigned char ch : raw) {
        if (ch < 0x20u || ch == 0x7Fu)
            continue;
        switch (ch) {
        case '/':
        case '\\':
        case ':':
        case '*':
        case '?':
        case '"':
        case '<':
        case '>':
        case '|':
            if (out.empty() || out.back() != '_')
                out.push_back('_');
            break;
        default:
            out.push_back(static_cast<char>(ch));
            break;
        }
    }

    const auto isTrimChar = [](unsigned char ch) noexcept {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '.' || ch == '_';
    };

    while (!out.empty() && isTrimChar(static_cast<unsigned char>(out.front())))
        out.erase(out.begin());
    while (!out.empty() && isTrimChar(static_cast<unsigned char>(out.back())))
        out.pop_back();

    if (out.size() > kMaxStemNameLength)
        out.resize(utf8SafeTruncateLength(out, kMaxStemNameLength));

    while (!out.empty() && isTrimChar(static_cast<unsigned char>(out.back())))
        out.pop_back();

    if (out.empty())
        return std::string(fallback);

    return out;
}

inline std::string asciiLower(std::string_view input)
{
    std::string lower;
    lower.reserve(input.size());
    for (unsigned char ch : input)
        lower.push_back(static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch));
    return lower;
}

inline std::string deduplicateStemName(std::string_view baseName, std::unordered_set<std::string>& usedLowerNames)
{
    std::string candidate(baseName.empty() ? "Track" : baseName);
    std::string key = asciiLower(candidate);
    if (usedLowerNames.insert(key).second)
        return candidate;

    for (int suffix = 2;; ++suffix) {
        std::string numbered = candidate + "_" + std::to_string(suffix);
        std::string numberedKey = asciiLower(numbered);
        if (usedLowerNames.insert(numberedKey).second)
            return numbered;
    }
}

// Lock-free Single-Producer Single-Consumer planar float ring buffer.
// Producer (audio thread): pushPlanar / pushSilence — atomics + memcpy/memset only.
// Consumer (drain thread): popPlanar — atomics + memcpy only.
class StemRingBuffer
{
public:
    StemRingBuffer() = default;

    void prepare(int numChannels, std::size_t capacitySamples)
    {
        numChannels_ = std::max(0, numChannels);
        capacity_ = capacitySamples;
        storage_.assign(static_cast<std::size_t>(numChannels_) * capacity_, 0.0f);
        writePos_.store(0, std::memory_order_relaxed);
        readPos_.store(0, std::memory_order_relaxed);
        droppedSamples_.store(0, std::memory_order_relaxed);
    }

    void reset() noexcept
    {
        writePos_.store(0, std::memory_order_relaxed);
        readPos_.store(0, std::memory_order_relaxed);
        droppedSamples_.store(0, std::memory_order_relaxed);
    }

    int numChannels() const noexcept { return numChannels_; }
    std::size_t capacitySamples() const noexcept { return capacity_; }

    std::size_t availableToRead() const noexcept
    {
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        return (w >= r) ? static_cast<std::size_t>(w - r) : 0;
    }

    int pushPlanar(const float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (numSamples <= 0 || numChannels_ <= 0 || capacity_ == 0)
            return 0;

        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const std::size_t used = static_cast<std::size_t>(w - r);
        const std::size_t freeSpace = (used < capacity_) ? (capacity_ - used) : 0;
        const std::size_t requested = static_cast<std::size_t>(numSamples);
        const std::size_t toWrite = std::min(requested, freeSpace);

        if (toWrite < requested)
            droppedSamples_.fetch_add(static_cast<uint64_t>(requested - toWrite), std::memory_order_relaxed);

        if (toWrite == 0)
            return 0;

        const std::size_t start = static_cast<std::size_t>(w % capacity_);
        const std::size_t first = std::min(toWrite, capacity_ - start);
        const std::size_t second = toWrite - first;

        for (int ch = 0; ch < numChannels_; ++ch) {
            float* dstBase = storage_.data() + static_cast<std::size_t>(ch) * capacity_;
            const float* src = (channels != nullptr && ch < numChannels) ? channels[ch] : nullptr;
            if (src != nullptr) {
                std::memcpy(dstBase + start, src, first * sizeof(float));
                if (second > 0)
                    std::memcpy(dstBase, src + first, second * sizeof(float));
            } else {
                std::memset(dstBase + start, 0, first * sizeof(float));
                if (second > 0)
                    std::memset(dstBase, 0, second * sizeof(float));
            }
        }

        writePos_.store(w + toWrite, std::memory_order_release);
        return static_cast<int>(toWrite);
    }

    int pushSilence(int numSamples) noexcept
    {
        if (numSamples <= 0 || numChannels_ <= 0 || capacity_ == 0)
            return 0;

        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const std::size_t used = static_cast<std::size_t>(w - r);
        const std::size_t freeSpace = (used < capacity_) ? (capacity_ - used) : 0;
        const std::size_t requested = static_cast<std::size_t>(numSamples);
        const std::size_t toWrite = std::min(requested, freeSpace);

        if (toWrite < requested)
            droppedSamples_.fetch_add(static_cast<uint64_t>(requested - toWrite), std::memory_order_relaxed);

        if (toWrite == 0)
            return 0;

        const std::size_t start = static_cast<std::size_t>(w % capacity_);
        const std::size_t first = std::min(toWrite, capacity_ - start);
        const std::size_t second = toWrite - first;

        for (int ch = 0; ch < numChannels_; ++ch) {
            float* dstBase = storage_.data() + static_cast<std::size_t>(ch) * capacity_;
            std::memset(dstBase + start, 0, first * sizeof(float));
            if (second > 0)
                std::memset(dstBase, 0, second * sizeof(float));
        }

        writePos_.store(w + toWrite, std::memory_order_release);
        return static_cast<int>(toWrite);
    }

    int popPlanar(float* const* destChannels, int numChannels, int maxSamples) noexcept
    {
        if (maxSamples <= 0 || numChannels_ <= 0 || capacity_ == 0)
            return 0;

        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const std::size_t avail = (w >= r) ? static_cast<std::size_t>(w - r) : 0;
        const std::size_t toRead = std::min(static_cast<std::size_t>(maxSamples), avail);

        if (toRead == 0)
            return 0;

        const std::size_t start = static_cast<std::size_t>(r % capacity_);
        const std::size_t first = std::min(toRead, capacity_ - start);
        const std::size_t second = toRead - first;
        const int copyChans = std::min(numChannels, numChannels_);

        if (destChannels != nullptr) {
            for (int ch = 0; ch < copyChans; ++ch) {
                float* dst = destChannels[ch];
                if (dst == nullptr)
                    continue;
                const float* srcBase = storage_.data() + static_cast<std::size_t>(ch) * capacity_;
                std::memcpy(dst, srcBase + start, first * sizeof(float));
                if (second > 0)
                    std::memcpy(dst + first, srcBase, second * sizeof(float));
            }
        }

        readPos_.store(r + toRead, std::memory_order_release);
        return static_cast<int>(toRead);
    }

    uint64_t getDroppedSamples() const noexcept { return droppedSamples_.load(std::memory_order_relaxed); }

private:
    int numChannels_ = 0;
    std::size_t capacity_ = 0;
    std::vector<float> storage_;
    std::atomic<uint64_t> writePos_{0};
    std::atomic<uint64_t> readPos_{0};
    std::atomic<uint64_t> droppedSamples_{0};
};

struct StemConfig {
    int numChannels = 2;
    std::size_t ringCapacitySamples = kDefaultRingCapacity;
    WriteCallback writeCallback;
    CloseCallback closeCallback;
};

// Fixed-slot sample-accurate multitrack recorder engine.
//
// Threading contract:
// - Audio thread calls beginBlock(), isBusActive()/isPeerActive(),
//   writeBus()/writePeer(), commitBlock(numSamples). Zero locks, zero allocs,
//   zero syscalls, zero condition variables.
// - Control thread calls registerBusStem(), registerPeerStem(),
//   unregisterPeerStem(), beginSession(), endSession().
// - Background drain thread drains all Active/Draining slots periodically and
//   invokes writeCallback / closeCallback off the audio thread.
class MultitrackRecorderEngine
{
public:
    MultitrackRecorderEngine() = default;

    ~MultitrackRecorderEngine() { endSession(); }

    MultitrackRecorderEngine(const MultitrackRecorderEngine&) = delete;
    MultitrackRecorderEngine& operator=(const MultitrackRecorderEngine&) = delete;

    // RAII guard pairing beginBlock() and commitBlock(numSamples) on the audio thread.
    // Prevents unpaired beginBlock() calls on early returns so endSession() never spins.
    class BlockGuard
    {
    public:
        BlockGuard(MultitrackRecorderEngine& engine, int numSamples) noexcept
            : engine_(engine), numSamples_(numSamples), active_(engine.beginBlock())
        {
        }

        ~BlockGuard() noexcept { commit(); }

        BlockGuard(const BlockGuard&) = delete;
        BlockGuard& operator=(const BlockGuard&) = delete;
        BlockGuard(BlockGuard&&) = delete;
        BlockGuard& operator=(BlockGuard&&) = delete;

        bool isActive() const noexcept { return active_; }
        explicit operator bool() const noexcept { return active_; }

        // Idempotent early commit; no-op if inactive or already committed.
        void commit() noexcept
        {
            if (active_) {
                engine_.commitBlock(numSamples_);
                active_ = false;
            }
        }

        void setNumSamples(int numSamples) noexcept { numSamples_ = numSamples; }

    private:
        MultitrackRecorderEngine& engine_;
        int numSamples_ = 0;
        bool active_ = false;
    };

    bool registerBusStem(BusStem stem, StemConfig config) ROOM_REQUIRES(!controlMutex_)
    {
        const int idx = static_cast<int>(stem);
        if (idx < 0 || idx >= kNumBusStems)
            return false;
        if (config.numChannels <= 0 || config.ringCapacitySamples == 0 || !config.writeCallback)
            return false;

        roomts::LockGuard lock(controlMutex_);
        if (active_.load(std::memory_order_acquire))
            return false;

        auto& slot = slots_[idx];
        if (slot.state.load(std::memory_order_acquire) != SlotState::Inactive)
            return false;

        configureSlot(slot, 0, std::move(config));
        return true;
    }

    bool registerPeerStem(uint64_t peerKey, StemConfig config) ROOM_REQUIRES(!controlMutex_)
    {
        if (peerKey == 0 || config.numChannels <= 0 || config.ringCapacitySamples == 0 || !config.writeCallback)
            return false;

        roomts::LockGuard lock(controlMutex_);

        // Reject duplicate live peer keys.
        for (int i = kNumBusStems; i < kTotalSlots; ++i) {
            const auto st = slots_[i].state.load(std::memory_order_acquire);
            if (st != SlotState::Inactive && st != SlotState::Draining &&
                slots_[i].peerKey.load(std::memory_order_relaxed) == peerKey) {
                return false;
            }
        }

        for (int i = kNumBusStems; i < kTotalSlots; ++i) {
            if (slots_[i].state.load(std::memory_order_acquire) == SlotState::Inactive) {
                configureSlot(slots_[i], peerKey, std::move(config));
                return true;
            }
        }
        return false;
    }

    bool unregisterPeerStem(uint64_t peerKey) ROOM_REQUIRES(!controlMutex_)
    {
        if (peerKey == 0)
            return false;

        CloseCallback closeCbToRun;
        bool deactivated = false;
        {
            roomts::LockGuard lock(controlMutex_);
            for (int i = kNumBusStems; i < kTotalSlots; ++i) {
                auto& slot = slots_[i];
                if (slot.peerKey.load(std::memory_order_relaxed) != peerKey)
                    continue;

                const SlotState st = slot.state.load(std::memory_order_acquire);
                if (st == SlotState::Active) {
                    slot.state.store(SlotState::Draining, std::memory_order_seq_cst);
                    slot.drainAfterBlock.store(startedBlocks_.load(std::memory_order_seq_cst),
                                               std::memory_order_release);
                    return true;
                }
                if (st == SlotState::PendingActivation) {
                    if (!active_.load(std::memory_order_acquire)) {
                        closedDroppedSamples_.fetch_add(slot.ring.getDroppedSamples(), std::memory_order_relaxed);
                        slot.ring.reset();
                        closeCbToRun = std::move(slot.closeCallback);
                        slot.writeCallback = nullptr;
                        slot.leadingSilenceInitialized = false;
                        slot.leadingSilenceRemaining = 0;
                        slot.peerKey.store(0, std::memory_order_relaxed);
                        slot.state.store(SlotState::Inactive, std::memory_order_release);
                        deactivated = true;
                        break;
                    }
                    SlotState expected = SlotState::PendingActivation;
                    if (slot.state.compare_exchange_strong(expected, SlotState::Draining, std::memory_order_seq_cst)) {
                        const int64_t silenceSamples = active_.load(std::memory_order_acquire)
                                                           ? elapsedSamples_.load(std::memory_order_acquire)
                                                           : 0;
                        slot.leadingSilenceSamples.store(silenceSamples, std::memory_order_release);
                        slot.drainAfterBlock.store(startedBlocks_.load(std::memory_order_seq_cst),
                                                   std::memory_order_release);
                        return true;
                    }
                    if (expected == SlotState::Active) {
                        slot.state.store(SlotState::Draining, std::memory_order_seq_cst);
                        slot.drainAfterBlock.store(startedBlocks_.load(std::memory_order_seq_cst),
                                                   std::memory_order_release);
                        return true;
                    }
                }
            }
        }
        if (deactivated) {
            if (closeCbToRun)
                closeCbToRun();
            return true;
        }
        return false;
    }

    bool hasPeerStem(uint64_t peerKey) const noexcept
    {
        if (peerKey == 0)
            return false;
        for (int i = kNumBusStems; i < kTotalSlots; ++i) {
            const SlotState st = slots_[i].state.load(std::memory_order_acquire);
            if ((st == SlotState::PendingActivation || st == SlotState::Active) &&
                slots_[i].peerKey.load(std::memory_order_relaxed) == peerKey) {
                return true;
            }
        }
        return false;
    }

    bool beginSession(int drainIntervalMs = kDefaultDrainIntervalMs) ROOM_REQUIRES(!controlMutex_)
    {
        roomts::LockGuard lock(controlMutex_);
        if (active_.load(std::memory_order_acquire))
            return false;

        // Wait for any previous drain thread to finish joining before resetting.
        if (drainThread_.joinable())
            drainThread_.join();

        bool anyRegistered = false;
        for (auto& slot : slots_) {
            if (slot.state.load(std::memory_order_acquire) == SlotState::PendingActivation) {
                slot.leadingSilenceSamples.store(0, std::memory_order_release);
                slot.writtenThisBlock = false;
                slot.state.store(SlotState::Active, std::memory_order_release);
                anyRegistered = true;
            }
        }
        if (!anyRegistered)
            return false;

        elapsedSamples_.store(0, std::memory_order_release);
        startedBlocks_.store(0, std::memory_order_release);
        completedBlocks_.store(0, std::memory_order_release);
        closedDroppedSamples_.store(0, std::memory_order_release);
        overflowEvents_.store(0, std::memory_order_release);
        writeError_.store(false, std::memory_order_release);
        const int intervalMs = std::max(1, drainIntervalMs);
        drainIntervalMs_ = intervalMs;
        drainStopRequested_.store(false, std::memory_order_release);
        active_.store(true, std::memory_order_release);

        drainThread_ = std::thread([this, intervalMs] { runDrainLoop(intervalMs); });
        return true;
    }

    void endSession() ROOM_REQUIRES(!controlMutex_)
    {
        std::thread threadToJoin;
        {
            roomts::LockGuard lock(controlMutex_);

            // Stop audio thread from entering any new recording block.
            active_.store(false, std::memory_order_seq_cst);

            // Wait for any in-flight audio block to finish commitBlock().
            for (;;) {
                const uint64_t started = startedBlocks_.load(std::memory_order_seq_cst);
                const uint64_t completed = completedBlocks_.load(std::memory_order_acquire);
                if (completed >= started)
                    break;
                std::this_thread::yield();
            }

            const uint64_t finalBlock = startedBlocks_.load(std::memory_order_seq_cst);
            const int64_t finalElapsed = elapsedSamples_.load(std::memory_order_acquire);

            for (auto& slot : slots_) {
                const SlotState st = slot.state.load(std::memory_order_acquire);
                if (st == SlotState::Active) {
                    slot.drainAfterBlock.store(finalBlock, std::memory_order_release);
                    slot.state.store(SlotState::Draining, std::memory_order_release);
                } else if (st == SlotState::PendingActivation) {
                    slot.leadingSilenceSamples.store(finalElapsed, std::memory_order_release);
                    slot.drainAfterBlock.store(finalBlock, std::memory_order_release);
                    slot.state.store(SlotState::Draining, std::memory_order_release);
                }
            }

            drainStopRequested_.store(true, std::memory_order_release);
            if (drainThread_.joinable())
                threadToJoin = std::move(drainThread_);
        }

        if (threadToJoin.joinable()) {
            threadToJoin.join();
        } else {
            // No drain thread was started (e.g., stems registered then endSession() called).
            drainAllSlots(true);
        }
    }

    bool isActive() const noexcept { return active_.load(std::memory_order_acquire); }

    int64_t getElapsedSamples() const noexcept { return elapsedSamples_.load(std::memory_order_acquire); }

    uint64_t getTotalDroppedSamples() const noexcept
    {
        uint64_t total = closedDroppedSamples_.load(std::memory_order_relaxed);
        for (const auto& slot : slots_) {
            const SlotState st = slot.state.load(std::memory_order_acquire);
            if (st != SlotState::Inactive)
                total += slot.ring.getDroppedSamples();
        }
        return total;
    }

    uint64_t getOverflowEvents() const noexcept { return overflowEvents_.load(std::memory_order_relaxed); }

    bool hasWriteError() const noexcept { return writeError_.load(std::memory_order_acquire); }

    int getActiveStemCount() const noexcept
    {
        int count = 0;
        for (const auto& slot : slots_) {
            const SlotState st = slot.state.load(std::memory_order_acquire);
            if (st == SlotState::PendingActivation || st == SlotState::Active)
                ++count;
        }
        return count;
    }

    // ---- Audio thread (strictly RT-safe) ----

    bool beginBlock() noexcept
    {
        startedBlocks_.fetch_add(1, std::memory_order_seq_cst);
        if (!active_.load(std::memory_order_seq_cst)) {
            completedBlocks_.fetch_add(1, std::memory_order_release);
            return false;
        }

        const int64_t elapsed = elapsedSamples_.load(std::memory_order_relaxed);
        for (auto& slot : slots_) {
            SlotState st = slot.state.load(std::memory_order_seq_cst);
            if (st == SlotState::PendingActivation) {
                slot.leadingSilenceSamples.store(elapsed, std::memory_order_relaxed);
                if (slot.state.compare_exchange_strong(st, SlotState::Active, std::memory_order_seq_cst))
                    slot.writtenThisBlock = false;
            } else if (st == SlotState::Active) {
                slot.writtenThisBlock = false;
            }
        }
        return true;
    }

    bool isBusActive(BusStem stem) const noexcept
    {
        const int idx = static_cast<int>(stem);
        if (idx < 0 || idx >= kNumBusStems)
            return false;
        return slots_[idx].state.load(std::memory_order_seq_cst) == SlotState::Active;
    }

    bool isPeerActive(uint64_t peerKey) const noexcept
    {
        if (peerKey == 0)
            return false;
        for (int i = kNumBusStems; i < kTotalSlots; ++i) {
            if (slots_[i].state.load(std::memory_order_seq_cst) == SlotState::Active &&
                slots_[i].peerKey.load(std::memory_order_relaxed) == peerKey) {
                return true;
            }
        }
        return false;
    }

    bool writeBus(BusStem stem, const float* const* channels, int numChannels, int numSamples) noexcept
    {
        const int idx = static_cast<int>(stem);
        if (idx < 0 || idx >= kNumBusStems || numSamples <= 0)
            return false;
        auto& slot = slots_[idx];
        if (slot.state.load(std::memory_order_seq_cst) != SlotState::Active)
            return false;
        const int written = slot.ring.pushPlanar(channels, numChannels, numSamples);
        slot.writtenThisBlock = true;
        if (written < numSamples) {
            overflowEvents_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }

    bool writePeer(uint64_t peerKey, const float* const* channels, int numChannels, int numSamples) noexcept
    {
        if (peerKey == 0 || numSamples <= 0)
            return false;
        for (int i = kNumBusStems; i < kTotalSlots; ++i) {
            auto& slot = slots_[i];
            if (slot.state.load(std::memory_order_seq_cst) == SlotState::Active &&
                slot.peerKey.load(std::memory_order_relaxed) == peerKey) {
                const int written = slot.ring.pushPlanar(channels, numChannels, numSamples);
                slot.writtenThisBlock = true;
                if (written < numSamples) {
                    overflowEvents_.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
                return true;
            }
        }
        return false;
    }

    void commitBlock(int numSamples) noexcept
    {
        if (numSamples > 0) {
            for (auto& slot : slots_) {
                if (slot.state.load(std::memory_order_seq_cst) == SlotState::Active && !slot.writtenThisBlock) {
                    const int written = slot.ring.pushSilence(numSamples);
                    if (written < numSamples)
                        overflowEvents_.fetch_add(1, std::memory_order_relaxed);
                    slot.writtenThisBlock = true;
                }
            }
            elapsedSamples_.fetch_add(numSamples, std::memory_order_release);
        }
        completedBlocks_.fetch_add(1, std::memory_order_release);
    }

private:
    struct Slot {
        std::atomic<SlotState> state{SlotState::Inactive};
        std::atomic<uint64_t> peerKey{0};
        std::atomic<int64_t> leadingSilenceSamples{0};
        std::atomic<uint64_t> drainAfterBlock{0};

        // Owned by audio thread while Active.
        bool writtenThisBlock = false;

        // Owned by background drain thread while Active/Draining.
        bool leadingSilenceInitialized = false;
        int64_t leadingSilenceRemaining = 0;

        StemRingBuffer ring;
        WriteCallback writeCallback;
        CloseCallback closeCallback;
    };

    static void configureSlot(Slot& slot, uint64_t peerKey, StemConfig config)
    {
        slot.ring.prepare(config.numChannels, config.ringCapacitySamples);
        slot.writeCallback = std::move(config.writeCallback);
        slot.closeCallback = std::move(config.closeCallback);
        slot.peerKey.store(peerKey, std::memory_order_relaxed);
        slot.leadingSilenceSamples.store(0, std::memory_order_relaxed);
        slot.drainAfterBlock.store(0, std::memory_order_relaxed);
        slot.writtenThisBlock = false;
        slot.leadingSilenceInitialized = false;
        slot.leadingSilenceRemaining = 0;
        slot.state.store(SlotState::PendingActivation, std::memory_order_release);
    }

    void ensureScratchCapacity(int numChannels)
    {
        if (numChannels <= scratchChannels_ && scratchPtrs_.size() >= static_cast<std::size_t>(numChannels))
            return;
        scratchChannels_ = numChannels;
        scratchStorage_.assign(static_cast<std::size_t>(numChannels) * kDrainChunkSamples, 0.0f);
        zeroStorage_.assign(static_cast<std::size_t>(numChannels) * kDrainChunkSamples, 0.0f);
        scratchPtrs_.resize(static_cast<std::size_t>(numChannels));
        zeroPtrs_.resize(static_cast<std::size_t>(numChannels));
        for (int ch = 0; ch < numChannels; ++ch) {
            scratchPtrs_[static_cast<std::size_t>(ch)] =
                scratchStorage_.data() + static_cast<std::size_t>(ch) * kDrainChunkSamples;
            zeroPtrs_[static_cast<std::size_t>(ch)] =
                zeroStorage_.data() + static_cast<std::size_t>(ch) * kDrainChunkSamples;
        }
    }

    void drainSlot(Slot& slot, bool forceCloseWhenEmpty)
    {
        const SlotState st = slot.state.load(std::memory_order_acquire);
        if (st != SlotState::Active && st != SlotState::Draining)
            return;

        if (!slot.leadingSilenceInitialized) {
            slot.leadingSilenceRemaining = slot.leadingSilenceSamples.load(std::memory_order_acquire);
            slot.leadingSilenceInitialized = true;
        }

        const int numCh = slot.ring.numChannels();
        if (numCh <= 0)
            return;
        ensureScratchCapacity(numCh);

        while (slot.leadingSilenceRemaining > 0) {
            const int chunk = static_cast<int>(std::min<int64_t>(slot.leadingSilenceRemaining, kDrainChunkSamples));
            if (slot.writeCallback) {
                const bool ok = slot.writeCallback(const_cast<const float* const*>(zeroPtrs_.data()), numCh, chunk);
                if (!ok)
                    writeError_.store(true, std::memory_order_release);
            }
            slot.leadingSilenceRemaining -= chunk;
        }

        for (;;) {
            const int popped = slot.ring.popPlanar(scratchPtrs_.data(), numCh, kDrainChunkSamples);
            if (popped <= 0)
                break;
            if (slot.writeCallback) {
                const bool ok = slot.writeCallback(const_cast<const float* const*>(scratchPtrs_.data()), numCh, popped);
                if (!ok)
                    writeError_.store(true, std::memory_order_release);
            }
        }

        if (st == SlotState::Draining || forceCloseWhenEmpty) {
            const uint64_t requiredBlock = slot.drainAfterBlock.load(std::memory_order_acquire);
            const uint64_t completedBlock = completedBlocks_.load(std::memory_order_acquire);
            const bool audioDone = completedBlock >= requiredBlock;
            if (audioDone && slot.leadingSilenceRemaining == 0 && slot.ring.availableToRead() == 0) {
                closedDroppedSamples_.fetch_add(slot.ring.getDroppedSamples(), std::memory_order_relaxed);
                slot.ring.reset();
                auto closeCb = std::move(slot.closeCallback);
                slot.writeCallback = nullptr;
                slot.leadingSilenceInitialized = false;
                slot.leadingSilenceRemaining = 0;
                slot.peerKey.store(0, std::memory_order_relaxed);
                slot.state.store(SlotState::Inactive, std::memory_order_release);
                if (closeCb)
                    closeCb();
            }
        }
    }

    void drainAllSlots(bool forceCloseWhenEmpty)
    {
        for (auto& slot : slots_)
            drainSlot(slot, forceCloseWhenEmpty);
    }

    void runDrainLoop(int drainIntervalMs)
    {
        while (!drainStopRequested_.load(std::memory_order_acquire)) {
            drainAllSlots(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(drainIntervalMs));
        }

        // Final exhaustive drain until every Draining slot reaches Inactive.
        for (;;) {
            drainAllSlots(true);
            bool anyRemaining = false;
            for (const auto& slot : slots_) {
                if (slot.state.load(std::memory_order_acquire) != SlotState::Inactive) {
                    anyRemaining = true;
                    break;
                }
            }
            if (!anyRemaining)
                break;
            std::this_thread::yield();
        }
    }

    std::array<Slot, kTotalSlots> slots_{};
    mutable roomts::Mutex controlMutex_;
    std::thread drainThread_ ROOM_GUARDED_BY(controlMutex_);

    std::atomic<bool> active_{false};
    std::atomic<bool> drainStopRequested_{false};
    std::atomic<bool> writeError_{false};
    std::atomic<int64_t> elapsedSamples_{0};
    std::atomic<uint64_t> startedBlocks_{0};
    std::atomic<uint64_t> completedBlocks_{0};
    std::atomic<uint64_t> closedDroppedSamples_{0};
    std::atomic<uint64_t> overflowEvents_{0};
    int drainIntervalMs_ ROOM_GUARDED_BY(controlMutex_) = kDefaultDrainIntervalMs;

    // Drain-thread scratch buffers.
    int scratchChannels_ = 0;
    std::vector<float> scratchStorage_;
    std::vector<float> zeroStorage_;
    std::vector<float*> scratchPtrs_;
    std::vector<float*> zeroPtrs_;
};

} // namespace roomrecorder
