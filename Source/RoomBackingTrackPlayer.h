// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: JUCE AudioFormatManager-backed lock-free single-track backing track player.
// File opening, decoding, channel conversion, and resampling run off the audio thread;
// processBlock() is strictly lock-free, allocation-free, and syscall-free.
#pragma once

#include "RoomBackingTrackCore.h"
#include "RoomThreadSafety.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace roombacking
{

// JUCE AudioFormatReader adapter implementing IDecodeSource.
// Converts mono sources to stereo and extracts the first 2 channels for multichannel sources.
class JuceAudioFileDecodeSource final : public IDecodeSource
{
public:
    explicit JuceAudioFileDecodeSource(std::unique_ptr<juce::AudioFormatReader> readerIn) : reader_(std::move(readerIn))
    {
    }

    double sampleRate() const noexcept override { return reader_ ? reader_->sampleRate : 0.0; }
    int numChannels() const noexcept override { return reader_ ? static_cast<int>(reader_->numChannels) : 0; }
    int64_t totalLengthFrames() const noexcept override
    {
        return reader_ ? static_cast<int64_t>(reader_->lengthInSamples) : 0;
    }

    int readPlanar(float* outL, float* outR, int64_t startFrame, int numFrames) override
    {
        if (!reader_ || numFrames <= 0 || outL == nullptr || outR == nullptr)
            return 0;

        const int64_t total = static_cast<int64_t>(reader_->lengthInSamples);
        if (startFrame < 0 || startFrame >= total)
            return 0;

        const int toRead = static_cast<int>(std::min<int64_t>(numFrames, total - startFrame));
        if (toRead <= 0)
            return 0;

        const int srcCh = static_cast<int>(reader_->numChannels);
        if (srcCh <= 0)
            return 0;

        if (srcCh == 1) {
            float* destPtrs[1] = {outL};
            if (!reader_->read(destPtrs, 1, startFrame, toRead))
                return 0;
            std::memcpy(outR, outL, static_cast<std::size_t>(toRead) * sizeof(float));
            return toRead;
        }

        float* destPtrs[2] = {outL, outR};
        if (!reader_->read(destPtrs, 2, startFrame, toRead))
            return 0;
        return toRead;
    }

private:
    std::unique_ptr<juce::AudioFormatReader> reader_;
};

class RoomBackingTrackPlayer
{
public:
    RoomBackingTrackPlayer() { formatManager_.registerBasicFormats(); }

    ~RoomBackingTrackPlayer()
    {
        stopLoader();
        engine_.shutdown();
    }

    RoomBackingTrackPlayer(const RoomBackingTrackPlayer&) = delete;
    RoomBackingTrackPlayer& operator=(const RoomBackingTrackPlayer&) = delete;

    void prepare(double sampleRate, int maxBlockSize) { engine_.prepare(sampleRate, maxBlockSize); }

    void releaseResources() noexcept { engine_.releaseResources(); }

    // Queues an audio file for loading on the dedicated loader thread. The expensive
    // formatManager_.createReaderFor() call never runs on the Message Thread. A newer
    // request cancels any superseded in-flight load, and the previous track fades out
    // immediately so stale audio never leaks while the next file opens.
    // Returns false only for synchronously detectable failures (missing/unsupported file).
    bool loadFile(const juce::File& file) ROOM_REQUIRES(!metaMutex_) { return queueLoad(file, false); }

    // Same as loadFile(), but starts playback as soon as the new source is ready.
    bool loadFileAndPlay(const juce::File& file) ROOM_REQUIRES(!metaMutex_) { return queueLoad(file, true); }

    void clearTrack() ROOM_REQUIRES(!metaMutex_)
    {
        // Cancel any in-flight or queued load generation before dropping the source.
        const uint64_t cancelGen = loadRequestGen_.fetch_add(1, std::memory_order_acq_rel) + 1;
        loadCompletedGen_.store(cancelGen, std::memory_order_release);
        pendingPlay_.store(false, std::memory_order_release);
        engine_.clearSource();
        {
            roomts::LockGuard lock(metaMutex_);
            trackName_.clear();
            trackPath_.clear();
            errorMessage_.clear();
        }
    }

    juce::String getSupportedWildcardFilters() const { return formatManager_.getWildcardForAllFormats(); }

    static bool isSupportedAudioFileExtension(const juce::String& path)
    {
        const auto ext = juce::File(path).getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".aiff" || ext == ".aif" || ext == ".mp3" ||
               ext == ".m4a" || ext == ".aac";
    }

    void play() noexcept
    {
        pendingPlay_.store(true, std::memory_order_release);
        if (loadRequestGen_.load(std::memory_order_acquire) == loadCompletedGen_.load(std::memory_order_acquire)) {
            if (pendingPlay_.exchange(false, std::memory_order_acq_rel))
                engine_.play();
        }
    }

    void pause() noexcept
    {
        pendingPlay_.store(false, std::memory_order_release);
        engine_.pause();
    }

    void stop() noexcept
    {
        pendingPlay_.store(false, std::memory_order_release);
        engine_.stop();
    }

    void togglePlayPause() noexcept
    {
        if (engine_.isPlaying() || pendingPlay_.load(std::memory_order_acquire))
            pause();
        else
            play();
    }

    void seekToSeconds(double seconds) noexcept { engine_.seekToSeconds(seconds); }
    void seekToNormalized(double norm) noexcept { engine_.seekToNormalized(norm); }
    void setLooping(bool loop) noexcept { engine_.setLooping(loop); }

    bool isLooping() const noexcept { return engine_.isLooping(); }
    bool isPlaying() const noexcept { return engine_.isPlaying(); }
    bool hasTrack() const noexcept { return engine_.hasTrack(); }
    double getCurrentSeconds() const noexcept { return engine_.getCurrentSeconds(); }
    double getDurationSeconds() const noexcept { return engine_.getDurationSeconds(); }
    double getProgressNormalized() const noexcept { return engine_.getProgressNormalized(); }
    // Monotonic counter bumped only when processBlock() reaches true end-of-stream.
    uint64_t getEosGeneration() const noexcept { return engine_.eosGeneration(); }

    juce::String getTrackName() const ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        return trackName_;
    }

    juce::String getTrackPath() const ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        return trackPath_;
    }

    juce::String getErrorMessage() const ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        return errorMessage_;
    }

    // Real-time audio thread callback. Strictly lock-free, allocation-free, syscall-free.
    bool processBlock(juce::AudioBuffer<float>& stereoDst, int numSamples) noexcept
    {
        if (stereoDst.getNumChannels() < 2 || stereoDst.getNumSamples() < numSamples || numSamples <= 0)
            return false;
        return engine_.processBlock(stereoDst.getWritePointer(0), stereoDst.getWritePointer(1), numSamples);
    }

private:
    bool queueLoad(const juce::File& file, bool playOnLoad) ROOM_REQUIRES(!metaMutex_)
    {
        if (!file.existsAsFile()) {
            setErrorMessage(TRANS("File not found"));
            return false;
        }
        if (!isSupportedAudioFileExtension(file.getFullPathName())) {
            setErrorMessage(TRANS("Unsupported or corrupt audio file"));
            return false;
        }

        const uint64_t gen = loadRequestGen_.fetch_add(1, std::memory_order_acq_rel) + 1;
        pendingPlay_.store(playOnLoad, std::memory_order_release);
        // Let the old track fade out at once instead of playing remnants while the next
        // file is opened on the loader thread.
        engine_.pause();
        {
            std::lock_guard<std::mutex> lock(loaderMutex_);
            if (!loaderThread_.joinable() && !loaderStop_)
                loaderThread_ = std::thread([this] { loaderLoop(); });
            pendingGen_ = gen;
            pendingPath_ = file.getFullPathName();
            pendingLoad_ = true;
        }
        loaderCv_.notify_one();
        return true;
    }

    void stopLoader()
    {
        {
            std::lock_guard<std::mutex> lock(loaderMutex_);
            loaderStop_ = true;
        }
        loaderCv_.notify_one();
        if (loaderThread_.joinable())
            loaderThread_.join();
    }

    void setErrorMessage(const juce::String& msg) ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        errorMessage_ = msg;
    }

    // A failed load must not leave the previous track active / playable as a remnant.
    void setLoadFailed(const juce::String& msg) ROOM_REQUIRES(!metaMutex_)
    {
        engine_.clearSource();
        roomts::LockGuard lock(metaMutex_);
        trackName_.clear();
        trackPath_.clear();
        errorMessage_ = msg;
    }

    void setTrackMeta(const juce::String& name, const juce::String& path) ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        trackName_ = name;
        trackPath_ = path;
        errorMessage_.clear();
    }

    void loaderLoop() ROOM_REQUIRES(!metaMutex_)
    {
        for (;;) {
            uint64_t gen = 0;
            juce::String path;
            {
                std::unique_lock<std::mutex> lock(loaderMutex_);
                loaderCv_.wait(lock, [this] { return loaderStop_ || pendingLoad_; });
                if (loaderStop_)
                    break;
                pendingLoad_ = false;
                gen = pendingGen_;
                path = pendingPath_;
            }

            if (gen != loadRequestGen_.load(std::memory_order_acquire))
                continue; // Superseded before loading started.

            // File open / reader creation happens off the Message Thread.
            std::unique_ptr<juce::AudioFormatReader> reader(formatManager_.createReaderFor(juce::File(path)));

            if (gen != loadRequestGen_.load(std::memory_order_acquire))
                continue; // Superseded while opening; reader closes on this loader thread.

            if (!reader) {
                setLoadFailed(TRANS("Unsupported or corrupt audio file"));
                pendingPlay_.store(false, std::memory_order_release);
                loadCompletedGen_.store(gen, std::memory_order_release);
                continue;
            }
            if (reader->sampleRate <= 0.0 || reader->numChannels == 0 || reader->lengthInSamples <= 0) {
                setLoadFailed(TRANS("Audio file contains no playable samples"));
                pendingPlay_.store(false, std::memory_order_release);
                loadCompletedGen_.store(gen, std::memory_order_release);
                continue;
            }

            auto source = std::make_shared<JuceAudioFileDecodeSource>(std::move(reader));
            const bool ok = engine_.setSource(std::move(source));
            if (ok) {
                const juce::File file(path);
                setTrackMeta(file.getFileName(), file.getFullPathName());
            } else {
                setLoadFailed(TRANS("Failed to initialize backing track decoder"));
            }

            loadCompletedGen_.store(gen, std::memory_order_release);
            const bool shouldPlay = pendingPlay_.exchange(false, std::memory_order_acq_rel);
            if (ok && shouldPlay)
                engine_.play();
        }
    }

    juce::AudioFormatManager formatManager_;
    BackingTrackEngine engine_;
    mutable roomts::Mutex metaMutex_;
    juce::String trackName_ ROOM_GUARDED_BY(metaMutex_);
    juce::String trackPath_ ROOM_GUARDED_BY(metaMutex_);
    juce::String errorMessage_ ROOM_GUARDED_BY(metaMutex_);

    std::mutex loaderMutex_;
    std::condition_variable loaderCv_;
    bool loaderStop_ = false;
    bool pendingLoad_ = false;
    uint64_t pendingGen_ = 0;
    juce::String pendingPath_;
    std::thread loaderThread_;
    std::atomic<uint64_t> loadRequestGen_{0};
    std::atomic<uint64_t> loadCompletedGen_{0};
    std::atomic<bool> pendingPlay_{false};
};

} // namespace roombacking
