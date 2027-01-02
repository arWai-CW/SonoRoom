// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: pure C++17 lock-free single-track backing track decode & playback core.
// Zero JUCE dependencies — safe to compile and unit-test standalone under
// ASan/UBSan, TSan, and Clang -Wthread-safety / -Wthread-safety-negative.
#pragma once

#include "RoomSafetyGuard.h"
#include "RoomThreadSafety.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace roombacking
{

inline constexpr std::size_t kDefaultRingCapacity = 262144; // ~5.46s @ 48kHz
inline constexpr int kDecodeChunkFrames = 2048;
inline constexpr int kDecodeIdleSleepMs = 5;
inline constexpr float kFadeRampSeconds = 0.005f; // 5 ms anti-click linear ramp

// Abstract stereo planar decode source (implemented by JUCE AudioFormatReader wrapper
// or synthetic test sources in standalone unit tests).
class IDecodeSource
{
public:
    virtual ~IDecodeSource() = default;
    virtual double sampleRate() const noexcept = 0;
    virtual int numChannels() const noexcept = 0;
    virtual int64_t totalLengthFrames() const noexcept = 0;
    // Reads up to numFrames starting at startFrame into planar outL / outR.
    // Returns number of frames actually decoded (0 on EOF or error).
    virtual int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) = 0;
};

// Lock-free Single-Producer Single-Consumer stereo planar float ring buffer.
// Producer (background decode thread): EXCLUSIVELY writes writePos_, discardUpTo_,
// eosWritePos_, streamStartFrame_.
// Consumer (real-time audio thread): EXCLUSIVELY writes readPos_.
// This strict ownership split guarantees zero data races on seek/reset without
// taking any mutex on the real-time audio thread.
class PlaybackRingBuffer
{
public:
    PlaybackRingBuffer() = default;

    void prepare(std::size_t capacitySamples = kDefaultRingCapacity)
    {
        capacity_ = std::max<std::size_t>(capacitySamples, 4096);
        storageL_.assign(capacity_, 0.0f);
        storageR_.assign(capacity_, 0.0f);
        writePos_.store(0, std::memory_order_relaxed);
        readPos_.store(0, std::memory_order_relaxed);
        discardUpTo_.store(0, std::memory_order_relaxed);
        eosWritePos_.store(kNoEos, std::memory_order_relaxed);
        streamStartFrame_.store(0, std::memory_order_relaxed);
    }

    std::size_t capacitySamples() const noexcept { return capacity_; }

    // Consumer-side available frames (after accounting for pending discard).
    std::size_t availableToRead() const noexcept
    {
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const uint64_t r =
            std::max(readPos_.load(std::memory_order_relaxed), discardUpTo_.load(std::memory_order_acquire));
        return (w >= r) ? static_cast<std::size_t>(w - r) : 0;
    }

    // Producer-side free space.
    std::size_t freeSpace() const noexcept
    {
        if (capacity_ == 0)
            return 0;
        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const std::size_t used = (w >= r) ? static_cast<std::size_t>(w - r) : 0;
        return (used < capacity_) ? (capacity_ - used) : 0;
    }

    // Producer-only: atomically mark all previously buffered samples as stale
    // and publish the new output frame origin for the upcoming stream.
    void publishDiscardAndStart(int64_t newStartOutputFrame) noexcept
    {
        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        eosWritePos_.store(kNoEos, std::memory_order_relaxed);
        streamStartFrame_.store(newStartOutputFrame, std::memory_order_relaxed);
        discardUpTo_.store(w, std::memory_order_release);
    }

    // Producer-only: mark current write position as end-of-stream.
    void publishEos() noexcept
    {
        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        eosWritePos_.store(w, std::memory_order_release);
    }

    // Producer-only: clear a previously published EOS marker (e.g. when looping
    // resumes decoding from frame 0 after EOF).
    void clearEos() noexcept { eosWritePos_.store(kNoEos, std::memory_order_release); }

    // Producer-only: push stereo planar frames.
    int pushPlanar(const float* srcL, const float* srcR, int numSamples) noexcept
    {
        if (numSamples <= 0 || capacity_ == 0)
            return 0;

        const uint64_t w = writePos_.load(std::memory_order_relaxed);
        const uint64_t r = readPos_.load(std::memory_order_acquire);
        const std::size_t used = (w >= r) ? static_cast<std::size_t>(w - r) : 0;
        const std::size_t free = (used < capacity_) ? (capacity_ - used) : 0;
        const std::size_t toWrite = std::min(static_cast<std::size_t>(numSamples), free);
        if (toWrite == 0)
            return 0;

        const std::size_t start = static_cast<std::size_t>(w % capacity_);
        const std::size_t first = std::min(toWrite, capacity_ - start);
        const std::size_t second = toWrite - first;

        if (srcL != nullptr) {
            std::memcpy(storageL_.data() + start, srcL, first * sizeof(float));
            if (second > 0)
                std::memcpy(storageL_.data(), srcL + first, second * sizeof(float));
        } else {
            std::memset(storageL_.data() + start, 0, first * sizeof(float));
            if (second > 0)
                std::memset(storageL_.data(), 0, second * sizeof(float));
        }

        if (srcR != nullptr) {
            std::memcpy(storageR_.data() + start, srcR, first * sizeof(float));
            if (second > 0)
                std::memcpy(storageR_.data(), srcR + first, second * sizeof(float));
        } else {
            std::memset(storageR_.data() + start, 0, first * sizeof(float));
            if (second > 0)
                std::memset(storageR_.data(), 0, second * sizeof(float));
        }

        writePos_.store(w + toWrite, std::memory_order_release);
        return static_cast<int>(toWrite);
    }

    // Consumer-only: fast-forward readPos_ past any producer-published discard point.
    // Returns true if a discard occurred and sets outNewStartFrame.
    bool syncConsumerDiscard(int64_t& outNewStartFrame) noexcept
    {
        const uint64_t discard = discardUpTo_.load(std::memory_order_acquire);
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        if (r < discard) {
            outNewStartFrame = streamStartFrame_.load(std::memory_order_relaxed);
            readPos_.store(discard, std::memory_order_release);
            return true;
        }
        return false;
    }

    // Consumer-only: pop stereo planar frames.
    int popPlanar(float* dstL, float* dstR, int numSamples) noexcept
    {
        if (numSamples <= 0 || capacity_ == 0)
            return 0;

        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        const uint64_t w = writePos_.load(std::memory_order_acquire);
        const std::size_t avail = (w >= r) ? static_cast<std::size_t>(w - r) : 0;
        const std::size_t toRead = std::min(static_cast<std::size_t>(numSamples), avail);
        if (toRead == 0)
            return 0;

        const std::size_t start = static_cast<std::size_t>(r % capacity_);
        const std::size_t first = std::min(toRead, capacity_ - start);
        const std::size_t second = toRead - first;

        if (dstL != nullptr) {
            std::memcpy(dstL, storageL_.data() + start, first * sizeof(float));
            if (second > 0)
                std::memcpy(dstL + first, storageL_.data(), second * sizeof(float));
        }
        if (dstR != nullptr) {
            std::memcpy(dstR, storageR_.data() + start, first * sizeof(float));
            if (second > 0)
                std::memcpy(dstR + first, storageR_.data(), second * sizeof(float));
        }

        readPos_.store(r + toRead, std::memory_order_release);
        return static_cast<int>(toRead);
    }

    // Consumer-only: returns true when consumer has reached producer-published EOS.
    bool hasReachedEos() const noexcept
    {
        const uint64_t eos = eosWritePos_.load(std::memory_order_acquire);
        if (eos == kNoEos)
            return false;
        const uint64_t r = readPos_.load(std::memory_order_relaxed);
        return r >= eos;
    }

private:
    static constexpr uint64_t kNoEos = std::numeric_limits<uint64_t>::max();

    std::size_t capacity_ = 0;
    std::vector<float> storageL_;
    std::vector<float> storageR_;
    alignas(64) std::atomic<uint64_t> writePos_{0};
    alignas(64) std::atomic<uint64_t> readPos_{0};
    alignas(64) std::atomic<uint64_t> discardUpTo_{0};
    std::atomic<uint64_t> eosWritePos_{kNoEos};
    std::atomic<int64_t> streamStartFrame_{0};
};

// Zero-allocation streaming 4-point Hermite (Catmull-Rom) stereo resampler
// executed strictly on the background decode thread.
class StreamingResampler
{
public:
    void reset(double sourceRate, double targetRate) noexcept
    {
        srcRate_ = (sourceRate > 0.0) ? sourceRate : 48000.0;
        dstRate_ = (targetRate > 0.0) ? targetRate : 48000.0;
        ratio_ = srcRate_ / dstRate_;
        fracPos_ = 0.0;
        histL_.fill(0.0f);
        histR_.fill(0.0f);
        primed_ = false;
    }

    bool isBypass() const noexcept { return std::abs(srcRate_ - dstRate_) < 1e-6; }
    double ratio() const noexcept { return ratio_; }

    // Converts available input frames into up to maxOutFrames output frames.
    // Returns output frames produced and sets outInputConsumed to input frames consumed.
    int process(const float* inL, const float* inR, int inFrames, int& outInputConsumed, float* outL, float* outR,
                int maxOutFrames) noexcept
    {
        outInputConsumed = 0;
        if (inFrames <= 0 || maxOutFrames <= 0)
            return 0;

        if (isBypass()) {
            const int n = std::min(inFrames, maxOutFrames);
            std::memcpy(outL, inL, static_cast<std::size_t>(n) * sizeof(float));
            std::memcpy(outR, inR, static_cast<std::size_t>(n) * sizeof(float));
            outInputConsumed = n;
            return n;
        }

        auto sampleAt = [&](const float* in, const std::array<float, 4>& hist, int idx) noexcept -> float {
            if (idx < 0) {
                const int hi = 4 + idx;
                return (hi >= 0 && hi < 4) ? hist[static_cast<std::size_t>(hi)] : hist[0];
            }
            return in[idx];
        };

        auto hermite = [](float y0, float y1, float y2, float y3, float t) noexcept -> float {
            const float c0 = y1;
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * t + c2) * t + c1) * t + c0;
        };

        if (!primed_) {
            histL_.fill(inL[0]);
            histR_.fill(inR[0]);
            primed_ = true;
        }

        int produced = 0;
        double pos = fracPos_;
        // We need i+2 < inFrames so 4-point stencil [i-1, i, i+1, i+2] is in bounds.
        while (produced < maxOutFrames) {
            const int i = static_cast<int>(std::floor(pos));
            if (i + 2 >= inFrames)
                break;

            const float t = static_cast<float>(pos - static_cast<double>(i));
            outL[produced] = hermite(sampleAt(inL, histL_, i - 1), sampleAt(inL, histL_, i),
                                     sampleAt(inL, histL_, i + 1), sampleAt(inL, histL_, i + 2), t);
            outR[produced] = hermite(sampleAt(inR, histR_, i - 1), sampleAt(inR, histR_, i),
                                     sampleAt(inR, histR_, i + 1), sampleAt(inR, histR_, i + 2), t);
            ++produced;
            pos += ratio_;
        }

        const int consumed = std::min(inFrames, std::max(0, static_cast<int>(std::floor(pos))));
        if (consumed > 0) {
            for (int k = 0; k < 4; ++k) {
                const int srcIdx = consumed - 4 + k;
                histL_[static_cast<std::size_t>(k)] = sampleAt(inL, histL_, srcIdx);
                histR_[static_cast<std::size_t>(k)] = sampleAt(inR, histR_, srcIdx);
            }
            pos -= static_cast<double>(consumed);
        }

        fracPos_ = pos;
        outInputConsumed = consumed;
        return produced;
    }

private:
    double srcRate_ = 48000.0;
    double dstRate_ = 48000.0;
    double ratio_ = 1.0;
    double fracPos_ = 0.0;
    std::array<float, 4> histL_{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<float, 4> histR_{0.0f, 0.0f, 0.0f, 0.0f};
    bool primed_ = false;
};

// Lock-free backing track playback engine with a dedicated background decode thread.
class BackingTrackEngine
{
public:
    BackingTrackEngine()
    {
        // The decode thread is started lazily by setSource() so an engine without a
        // loaded backing track allocates no thread or decode staging buffers.
        ring_.prepare(kDefaultRingCapacity);
    }

    ~BackingTrackEngine() { shutdown(); }

    BackingTrackEngine(const BackingTrackEngine&) = delete;
    BackingTrackEngine& operator=(const BackingTrackEngine&) = delete;

    void prepare(double outputSampleRate, int /*maxBlockSize*/) ROOM_REQUIRES(!stateMutex_)
    {
        const double sr = (outputSampleRate > 0.0) ? outputSampleRate : 48000.0;
        const double prevSr = outputSampleRate_.load(std::memory_order_acquire);
        if (std::abs(prevSr - sr) > 1e-6 && hasTrack_.load(std::memory_order_acquire)) {
            // Compute the playback timestamp with the PREVIOUS output sample rate BEFORE
            // exchanging it, otherwise the new rate would be applied to frames counted at
            // the old rate and the seek position would jump on device SR changes.
            const double dur = durationSeconds_.load(std::memory_order_acquire);
            const int64_t frame = currentOutputFrame_.load(std::memory_order_acquire);
            const double curSec =
                (prevSr > 0.0) ? std::clamp(static_cast<double>(frame) / prevSr, 0.0, std::max(0.0, dur)) : 0.0;
            outputSampleRate_.store(sr, std::memory_order_release);
            seekToSeconds(curSec);
        } else {
            outputSampleRate_.store(sr, std::memory_order_release);
        }
    }

    void releaseResources() noexcept { playing_.store(false, std::memory_order_release); }

    // Loads a validated decode source off the audio thread.
    // Returns false if source is invalid without interrupting any existing track.
    bool setSource(std::shared_ptr<IDecodeSource> source) ROOM_REQUIRES(!stateMutex_)
    {
        if (!source || source->sampleRate() <= 0.0 || source->numChannels() <= 0 || source->totalLengthFrames() <= 0)
            return false;

        // Lazily start the background decode thread only once a source is actually loaded.
        startThread();

        const double dur = static_cast<double>(source->totalLengthFrames()) / source->sampleRate();
        // Swap the active source and publish all wakeup-relevant state under stateMutex_,
        // but keep ownership of the previous source locally so its reader / file handle is
        // closed AFTER the lock is released.
        std::shared_ptr<IDecodeSource> retiredSource;
        {
            roomts::LockGuard lock(stateMutex_);
            retiredSource = std::move(activeSource_);
            activeSource_ = std::move(source);
            playing_.store(false, std::memory_order_release);
            atEnd_.store(false, std::memory_order_release);
            durationSeconds_.store(dur, std::memory_order_release);
            hasTrack_.store(true, std::memory_order_release);
            seekTargetSeconds_.store(0.0, std::memory_order_release);
            currentOutputFrame_.store(0, std::memory_order_release);
            requestedGen_.fetch_add(1, std::memory_order_acq_rel);
        }
        retiredSource.reset();
        wakeCv_.notify_one();
        return true;
    }

    void clearSource() ROOM_REQUIRES(!stateMutex_)
    {
        std::shared_ptr<IDecodeSource> retiredSource;
        bool wasRunning = false;
        {
            roomts::LockGuard lock(stateMutex_);
            playing_.store(false, std::memory_order_release);
            hasTrack_.store(false, std::memory_order_release);
            atEnd_.store(false, std::memory_order_release);
            durationSeconds_.store(0.0, std::memory_order_release);
            currentOutputFrame_.store(0, std::memory_order_release);
            retiredSource = std::move(activeSource_);
            wasRunning = threadRunning_;
            if (wasRunning)
                requestedGen_.fetch_add(1, std::memory_order_acq_rel);
        }
        retiredSource.reset();
        if (wasRunning)
            wakeCv_.notify_one();
    }

    void play() ROOM_REQUIRES(!stateMutex_)
    {
        if (!hasTrack_.load(std::memory_order_acquire))
            return;
        {
            roomts::LockGuard lock(stateMutex_);
            if (atEnd_.exchange(false, std::memory_order_acq_rel)) {
                seekTargetSeconds_.store(0.0, std::memory_order_release);
                currentOutputFrame_.store(0, std::memory_order_release);
                requestedGen_.fetch_add(1, std::memory_order_acq_rel);
            }
            playing_.store(true, std::memory_order_release);
        }
        wakeCv_.notify_one();
    }

    void pause() noexcept { playing_.store(false, std::memory_order_release); }

    void stop() ROOM_REQUIRES(!stateMutex_)
    {
        bool hadTrack = false;
        {
            roomts::LockGuard lock(stateMutex_);
            hadTrack = hasTrack_.load(std::memory_order_acquire);
            playing_.store(false, std::memory_order_release);
            atEnd_.store(false, std::memory_order_release);
            if (hadTrack) {
                seekTargetSeconds_.store(0.0, std::memory_order_release);
                currentOutputFrame_.store(0, std::memory_order_release);
                requestedGen_.fetch_add(1, std::memory_order_acq_rel);
            }
        }
        if (hadTrack)
            wakeCv_.notify_one();
    }

    void togglePlayPause() ROOM_REQUIRES(!stateMutex_)
    {
        if (isPlaying())
            pause();
        else
            play();
    }

    void seekToSeconds(double seconds) ROOM_REQUIRES(!stateMutex_)
    {
        if (!hasTrack_.load(std::memory_order_acquire))
            return;
        const double dur = durationSeconds_.load(std::memory_order_acquire);
        const double clamped = std::clamp(seconds, 0.0, std::max(0.0, dur));
        const double outSr = outputSampleRate_.load(std::memory_order_acquire);
        {
            roomts::LockGuard lock(stateMutex_);
            atEnd_.store(false, std::memory_order_release);
            seekTargetSeconds_.store(clamped, std::memory_order_release);
            currentOutputFrame_.store(static_cast<int64_t>(std::llround(clamped * outSr)), std::memory_order_release);
            requestedGen_.fetch_add(1, std::memory_order_acq_rel);
        }
        wakeCv_.notify_one();
    }

    void seekToNormalized(double norm) ROOM_REQUIRES(!stateMutex_)
    {
        const double dur = durationSeconds_.load(std::memory_order_acquire);
        seekToSeconds(std::clamp(norm, 0.0, 1.0) * dur);
    }

    void setLooping(bool loop) ROOM_REQUIRES(!stateMutex_)
    {
        {
            roomts::LockGuard lock(stateMutex_);
            looping_.store(loop, std::memory_order_release);
        }
        wakeCv_.notify_one();
    }

    bool isLooping() const noexcept { return looping_.load(std::memory_order_acquire); }
    bool isPlaying() const noexcept { return playing_.load(std::memory_order_acquire); }
    bool hasTrack() const noexcept { return hasTrack_.load(std::memory_order_acquire); }
    double getDurationSeconds() const noexcept { return durationSeconds_.load(std::memory_order_acquire); }
    double getOutputSampleRate() const noexcept { return outputSampleRate_.load(std::memory_order_acquire); }

    double getCurrentSeconds() const noexcept
    {
        const double sr = outputSampleRate_.load(std::memory_order_acquire);
        if (sr <= 0.0)
            return 0.0;
        const double dur = durationSeconds_.load(std::memory_order_acquire);
        const int64_t frame = currentOutputFrame_.load(std::memory_order_acquire);
        return std::clamp(static_cast<double>(frame) / sr, 0.0, std::max(0.0, dur));
    }

    double getProgressNormalized() const noexcept
    {
        const double dur = durationSeconds_.load(std::memory_order_acquire);
        if (dur <= 0.0)
            return 0.0;
        return std::clamp(getCurrentSeconds() / dur, 0.0, 1.0);
    }

    uint64_t acknowledgedGeneration() const noexcept { return ackedGen_.load(std::memory_order_acquire); }
    uint64_t requestedGeneration() const noexcept { return requestedGen_.load(std::memory_order_acquire); }
    // Monotonic count of true end-of-stream events observed by processBlock().
    uint64_t eosGeneration() const noexcept { return eosGeneration_.load(std::memory_order_acquire); }
    std::size_t bufferedSamples() const noexcept { return ring_.availableToRead(); }

    // Real-time audio thread callback.
    // STRICTLY LOCK-FREE, ZERO ALLOCATIONS, ZERO SYSCALLS.
    // Writes stereo samples into outL / outR and returns true if non-silent audio was rendered.
    bool processBlock(float* outL, float* outR, int numSamples) noexcept
    {
        if (outL == nullptr || outR == nullptr || numSamples <= 0)
            return false;

        const float sr = static_cast<float>(outputSampleRate_.load(std::memory_order_relaxed));
        const int fadeSamples = std::max(1, static_cast<int>(std::lround(sr * kFadeRampSeconds)));
        const float rampStep = 1.0f / static_cast<float>(fadeSamples);

        auto armDeclick = [&](float fromL, float fromR) noexcept {
            if (std::abs(fromL) > 1e-6f || std::abs(fromR) > 1e-6f) {
                declickL_ = fromL;
                declickR_ = fromR;
                declickTotal_ = fadeSamples;
                declickRemaining_ = fadeSamples;
            }
        };

        auto applyDeclickRange = [&](int startIdx, int count) noexcept {
            if (declickRemaining_ <= 0 || count <= 0)
                return;
            const int n = std::min(count, declickRemaining_);
            const float invTotal = 1.0f / static_cast<float>(std::max(1, declickTotal_));
            for (int i = 0; i < n; ++i) {
                --declickRemaining_;
                const float w = static_cast<float>(declickRemaining_) * invTotal;
                outL[startIdx + i] += declickL_ * w;
                outR[startIdx + i] += declickR_ * w;
            }
        };

        int64_t newStartFrame = 0;
        const bool discarded = ring_.syncConsumerDiscard(newStartFrame);
        if (discarded) {
            audioOutputFrame_ = newStartFrame;
            currentOutputFrame_.store(audioOutputFrame_, std::memory_order_release);
            // Smoothly ramp out the previous sample before fading in the new seek/track position.
            armDeclick(lastSampleL_, lastSampleR_);
            rampGain_ = 0.0f;
        }

        // Generation gate: never read from the playback ring until the decode thread has
        // acknowledged the latest requested generation (which also publishes the matching
        // ring discard point). While unaligned, fade out the previous signal to silence
        // without popping anything, so rapid loadFile(next)+play() cannot leak old-track
        // remnants or hard-cut.
        const uint64_t ackedGen = ackedGen_.load(std::memory_order_acquire);
        const uint64_t requestedGen = requestedGen_.load(std::memory_order_acquire);
        if (ackedGen != requestedGen) {
            std::memset(outL, 0, static_cast<std::size_t>(numSamples) * sizeof(float));
            std::memset(outR, 0, static_cast<std::size_t>(numSamples) * sizeof(float));
            if (declickRemaining_ <= 0 && (std::abs(lastSampleL_) > 1e-6f || std::abs(lastSampleR_) > 1e-6f))
                armDeclick(lastSampleL_, lastSampleR_);
            const bool renderedDeclickTail = declickRemaining_ > 0;
            applyDeclickRange(0, numSamples);
            rampGain_ = 0.0f;
            lastSampleL_ = outL[numSamples - 1];
            lastSampleR_ = outR[numSamples - 1];
            float* gatePtrs[2] = {outL, outR};
            RoomSafetyGuard::sanitizeBlock(gatePtrs, 2, numSamples);
            return renderedDeclickTail || (std::abs(lastSampleL_) > 1e-6f) || (std::abs(lastSampleR_) > 1e-6f);
        }

        const bool wantPlay = playing_.load(std::memory_order_acquire) && hasTrack_.load(std::memory_order_acquire);

        if (!wantPlay && rampGain_ <= 0.0f) {
            std::memset(outL, 0, static_cast<std::size_t>(numSamples) * sizeof(float));
            std::memset(outR, 0, static_cast<std::size_t>(numSamples) * sizeof(float));
            if (declickRemaining_ > 0) {
                applyDeclickRange(0, numSamples);
                lastSampleL_ = outL[numSamples - 1];
                lastSampleR_ = outR[numSamples - 1];
                float* ptrs[2] = {outL, outR};
                RoomSafetyGuard::sanitizeBlock(ptrs, 2, numSamples);
                return true;
            }
            lastSampleL_ = 0.0f;
            lastSampleR_ = 0.0f;
            return false;
        }

        const int got = ring_.popPlanar(outL, outR, numSamples);
        if (got < numSamples) {
            std::memset(outL + got, 0, static_cast<std::size_t>(numSamples - got) * sizeof(float));
            std::memset(outR + got, 0, static_cast<std::size_t>(numSamples - got) * sizeof(float));
        }

        if (got > 0) {
            audioOutputFrame_ += got;
            const double dur = durationSeconds_.load(std::memory_order_relaxed);
            const int64_t maxFrames = static_cast<int64_t>(std::llround(dur * static_cast<double>(sr)));
            if (maxFrames > 0 && looping_.load(std::memory_order_relaxed))
                audioOutputFrame_ %= maxFrames;
            currentOutputFrame_.store(audioOutputFrame_, std::memory_order_release);
        }

        // Apply 5 ms anti-click linear fade-in / fade-out envelope to decoded samples [0, got).
        if (wantPlay) {
            if (rampGain_ < 1.0f) {
                for (int i = 0; i < got; ++i) {
                    outL[i] *= rampGain_;
                    outR[i] *= rampGain_;
                    rampGain_ = std::min(1.0f, rampGain_ + rampStep);
                }
            }
        } else {
            for (int i = 0; i < got; ++i) {
                outL[i] *= rampGain_;
                outR[i] *= rampGain_;
                rampGain_ = std::max(0.0f, rampGain_ - rampStep);
            }
        }

        // Mix any active seek/track-change de-click tail across [0, got).
        applyDeclickRange(0, got);

        if (got > 0) {
            lastSampleL_ = outL[got - 1];
            lastSampleR_ = outR[got - 1];
        }

        // Handle EOF or underrun tail [got, numSamples): ramp out from lastSample to zero without a hard cut.
        if (got < numSamples) {
            if (declickRemaining_ <= 0)
                armDeclick(lastSampleL_, lastSampleR_);
            applyDeclickRange(got, numSamples - got);
            rampGain_ = 0.0f;
            lastSampleL_ = outL[numSamples - 1];
            lastSampleR_ = outR[numSamples - 1];
        }

        // Check end-of-stream once buffered tail is drained. The monotonic EOS counter is
        // bumped ONLY here on a true playback EOF - never on pause, stop or releaseResources.
        if (wantPlay && got < numSamples && ring_.hasReachedEos()) {
            playing_.store(false, std::memory_order_release);
            atEnd_.store(true, std::memory_order_release);
            rampGain_ = 0.0f;
            eosGeneration_.fetch_add(1, std::memory_order_acq_rel);
        }

        float* ptrs[2] = {outL, outR};
        RoomSafetyGuard::sanitizeBlock(ptrs, 2, numSamples);
        return (got > 0) || (rampGain_ > 0.0f) || (declickRemaining_ > 0) || (std::abs(lastSampleL_) > 1e-6f) ||
               (std::abs(lastSampleR_) > 1e-6f);
    }

    void shutdown() ROOM_REQUIRES(!stateMutex_)
    {
        std::shared_ptr<IDecodeSource> retiredSource;
        {
            roomts::LockGuard lock(stateMutex_);
            playing_.store(false, std::memory_order_release);
            if (!threadRunning_)
                return;
            stopRequested_.store(true, std::memory_order_release);
            retiredSource = std::move(activeSource_);
        }
        retiredSource.reset();
        wakeCv_.notify_one();
        if (decodeThread_.joinable())
            decodeThread_.join();
        {
            roomts::LockGuard lock(stateMutex_);
            threadRunning_ = false;
            stopRequested_.store(false, std::memory_order_release);
        }
    }

private:
    void startThread() ROOM_REQUIRES(!stateMutex_)
    {
        roomts::LockGuard lock(stateMutex_);
        if (threadRunning_)
            return;
        stopRequested_.store(false, std::memory_order_release);
        threadRunning_ = true;
        decodeThread_ = std::thread([this] { decodeLoop(); });
    }

    void decodeLoop() ROOM_REQUIRES(!stateMutex_)
    {
        std::vector<float> srcBufL(kDecodeChunkFrames * 2, 0.0f);
        std::vector<float> srcBufR(kDecodeChunkFrames * 2, 0.0f);
        std::vector<float> outBufL(kDecodeChunkFrames * 2, 0.0f);
        std::vector<float> outBufR(kDecodeChunkFrames * 2, 0.0f);

        StreamingResampler resampler;
        std::shared_ptr<IDecodeSource> localSource;
        uint64_t currentGen = 0;
        int64_t srcReadFrame = 0;
        int srcBuffered = 0;
        bool reachedEof = false;

        for (;;) {
            // Check shutdown or new generation command.
            bool shouldStop = false;
            const uint64_t reqGen = requestedGen_.load(std::memory_order_acquire);
            if (reqGen != currentGen) {
                {
                    roomts::LockGuard lock(stateMutex_);
                    shouldStop = stopRequested_.load(std::memory_order_acquire);
                    localSource = activeSource_;
                }
                if (shouldStop)
                    break;

                currentGen = reqGen;
                srcBuffered = 0;
                reachedEof = false;

                const double outSr = outputSampleRate_.load(std::memory_order_acquire);
                const double seekSec = seekTargetSeconds_.load(std::memory_order_acquire);
                if (localSource) {
                    const double srcSr = localSource->sampleRate();
                    const int64_t totalSrc = localSource->totalLengthFrames();
                    srcReadFrame =
                        std::clamp(static_cast<int64_t>(std::llround(seekSec * srcSr)), int64_t{0}, totalSrc);
                    const int64_t startOutFrame = static_cast<int64_t>(std::llround(seekSec * outSr));
                    resampler.reset(srcSr, outSr);
                    ring_.publishDiscardAndStart(startOutFrame);
                } else {
                    srcReadFrame = 0;
                    ring_.publishDiscardAndStart(0);
                    reachedEof = true;
                }
                ackedGen_.store(currentGen, std::memory_order_release);
            } else if (stopRequested_.load(std::memory_order_acquire)) {
                break;
            }

            // If looping was turned ON after hitting EOF, resume decoding from frame 0.
            if (localSource && reachedEof && looping_.load(std::memory_order_acquire)) {
                srcReadFrame = 0;
                srcBuffered = 0;
                reachedEof = false;
                ring_.clearEos();
                resampler.reset(localSource->sampleRate(), outputSampleRate_.load(std::memory_order_acquire));
            }

            // Sleep if no source, EOF reached, or ring buffer already well-stocked.
            const bool hasSource = localSource != nullptr;
            const bool playingNow = playing_.load(std::memory_order_acquire);
            const std::size_t free = ring_.freeSpace();
            const bool needMore = hasSource && !reachedEof && free >= static_cast<std::size_t>(kDecodeChunkFrames);
            if (!needMore) {
                roomts::UniqueLock lock(stateMutex_);
                const auto canWake = [this, currentGen, hasSource, reachedEof]() {
                    return stopRequested_.load(std::memory_order_acquire) ||
                           requestedGen_.load(std::memory_order_acquire) != currentGen ||
                           (hasSource && reachedEof && looping_.load(std::memory_order_acquire)) ||
                           (hasSource && !reachedEof && playing_.load(std::memory_order_acquire));
                };
                if (hasSource && !reachedEof && playingNow) {
                    // Playing while the ring is full: the lock-free RT consumer cannot notify,
                    // so keep a short bounded wait until it frees space.
                    wakeCv_.wait_for(lock, std::chrono::milliseconds(kDecodeIdleSleepMs), canWake);
                } else {
                    // Idle (no source, EOF, or full ring while paused): block until a
                    // control-thread event arrives instead of polling every 5 ms.
                    wakeCv_.wait(lock, canWake);
                }
                continue;
            }

            // Refill source staging buffer.
            const int maxSrc = static_cast<int>(srcBufL.size());
            const int64_t totalSrc = localSource->totalLengthFrames();
            while (srcBuffered < kDecodeChunkFrames && !reachedEof) {
                const int64_t remaining = totalSrc - srcReadFrame;
                if (remaining <= 0) {
                    if (looping_.load(std::memory_order_acquire)) {
                        srcReadFrame = 0;
                        continue;
                    }
                    reachedEof = true;
                    break;
                }
                const int toRead =
                    static_cast<int>(std::min<int64_t>(remaining, static_cast<int64_t>(maxSrc - srcBuffered)));
                const int got = localSource->readPlanar(srcBufL.data() + srcBuffered, srcBufR.data() + srcBuffered,
                                                        srcReadFrame, toRead);
                if (got <= 0) {
                    reachedEof = true;
                    break;
                }
                srcReadFrame += got;
                srcBuffered += got;
            }

            // If at EOF and we have a small tail (< 4 samples needed by cubic stencil), pad with zeros so tail flushes.
            if (reachedEof && srcBuffered > 0 && srcBuffered < 4 && !resampler.isBypass()) {
                for (int i = srcBuffered; i < 4; ++i) {
                    srcBufL[static_cast<std::size_t>(i)] = 0.0f;
                    srcBufR[static_cast<std::size_t>(i)] = 0.0f;
                }
                srcBuffered = 4;
            }

            if (srcBuffered > 0) {
                const int maxOut = static_cast<int>(std::min<std::size_t>(outBufL.size(), ring_.freeSpace()));
                if (maxOut > 0) {
                    int consumed = 0;
                    const int produced = resampler.process(srcBufL.data(), srcBufR.data(), srcBuffered, consumed,
                                                           outBufL.data(), outBufR.data(), maxOut);
                    if (produced > 0)
                        ring_.pushPlanar(outBufL.data(), outBufR.data(), produced);

                    if (consumed > 0 && consumed < srcBuffered) {
                        const int leftover = srcBuffered - consumed;
                        std::memmove(srcBufL.data(), srcBufL.data() + consumed,
                                     static_cast<std::size_t>(leftover) * sizeof(float));
                        std::memmove(srcBufR.data(), srcBufR.data() + consumed,
                                     static_cast<std::size_t>(leftover) * sizeof(float));
                        srcBuffered = leftover;
                    } else if (consumed >= srcBuffered) {
                        srcBuffered = 0;
                    } else if (reachedEof) {
                        srcBuffered = 0;
                    }
                }
            }

            if (reachedEof && srcBuffered == 0 && !looping_.load(std::memory_order_acquire)) {
                ring_.publishEos();
            }
        }
    }

    PlaybackRingBuffer ring_;
    roomts::Mutex stateMutex_;
    std::condition_variable_any wakeCv_;
    std::shared_ptr<IDecodeSource> activeSource_ ROOM_GUARDED_BY(stateMutex_);
    bool threadRunning_ ROOM_GUARDED_BY(stateMutex_) = false;
    std::atomic<bool> stopRequested_{false};
    std::thread decodeThread_;

    std::atomic<double> outputSampleRate_{48000.0};
    std::atomic<double> durationSeconds_{0.0};
    std::atomic<double> seekTargetSeconds_{0.0};
    std::atomic<int64_t> currentOutputFrame_{0};
    std::atomic<uint64_t> requestedGen_{0};
    std::atomic<uint64_t> ackedGen_{0};
    std::atomic<bool> hasTrack_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> looping_{false};
    std::atomic<bool> atEnd_{false};
    std::atomic<uint64_t> eosGeneration_{0};

    // Audio-thread-only state (never touched by UI or decode thread).
    int64_t audioOutputFrame_ = 0;
    float rampGain_ = 0.0f;
    float lastSampleL_ = 0.0f;
    float lastSampleR_ = 0.0f;
    float declickL_ = 0.0f;
    float declickR_ = 0.0f;
    int declickRemaining_ = 0;
    int declickTotal_ = 1;
};

} // namespace roombacking
