// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: JUCE AudioFormatManager-backed lock-free single-track backing track player.
// File opening, decoding, channel conversion, and resampling run off the audio thread;
// processBlock() is strictly lock-free, allocation-free, and syscall-free.
#pragma once

#include "RoomBackingTrackCore.h"
#include "RoomThreadSafety.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <memory>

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

    ~RoomBackingTrackPlayer() { engine_.shutdown(); }

    RoomBackingTrackPlayer(const RoomBackingTrackPlayer&) = delete;
    RoomBackingTrackPlayer& operator=(const RoomBackingTrackPlayer&) = delete;

    void prepare(double sampleRate, int maxBlockSize) { engine_.prepare(sampleRate, maxBlockSize); }

    void releaseResources() noexcept { engine_.releaseResources(); }

    // Loads an audio file off the audio thread.
    // On failure, records a human-readable error message and leaves any existing
    // playback/audio stream undisturbed.
    bool loadFile(const juce::File& file) ROOM_REQUIRES(!metaMutex_)
    {
        if (!file.existsAsFile()) {
            setErrorMessage(TRANS("File not found"));
            return false;
        }

        std::unique_ptr<juce::AudioFormatReader> reader(formatManager_.createReaderFor(file));
        if (!reader) {
            setErrorMessage(TRANS("Unsupported or corrupt audio file"));
            return false;
        }

        if (reader->sampleRate <= 0.0 || reader->numChannels == 0 || reader->lengthInSamples <= 0) {
            setErrorMessage(TRANS("Audio file contains no playable samples"));
            return false;
        }

        auto source = std::make_shared<JuceAudioFileDecodeSource>(std::move(reader));
        if (!engine_.setSource(std::move(source))) {
            setErrorMessage(TRANS("Failed to initialize backing track decoder"));
            return false;
        }

        {
            roomts::LockGuard lock(metaMutex_);
            trackName_ = file.getFileName();
            trackPath_ = file.getFullPathName();
            errorMessage_.clear();
        }
        return true;
    }

    void clearTrack() ROOM_REQUIRES(!metaMutex_)
    {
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

    void play() noexcept { engine_.play(); }
    void pause() noexcept { engine_.pause(); }
    void stop() noexcept { engine_.stop(); }
    void togglePlayPause() noexcept { engine_.togglePlayPause(); }
    void seekToSeconds(double seconds) noexcept { engine_.seekToSeconds(seconds); }
    void seekToNormalized(double norm) noexcept { engine_.seekToNormalized(norm); }
    void setLooping(bool loop) noexcept { engine_.setLooping(loop); }

    bool isLooping() const noexcept { return engine_.isLooping(); }
    bool isPlaying() const noexcept { return engine_.isPlaying(); }
    bool hasTrack() const noexcept { return engine_.hasTrack(); }
    double getCurrentSeconds() const noexcept { return engine_.getCurrentSeconds(); }
    double getDurationSeconds() const noexcept { return engine_.getDurationSeconds(); }
    double getProgressNormalized() const noexcept { return engine_.getProgressNormalized(); }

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
    void setErrorMessage(const juce::String& msg) ROOM_REQUIRES(!metaMutex_)
    {
        roomts::LockGuard lock(metaMutex_);
        errorMessage_ = msg;
    }

    juce::AudioFormatManager formatManager_;
    BackingTrackEngine engine_;
    mutable roomts::Mutex metaMutex_;
    juce::String trackName_ ROOM_GUARDED_BY(metaMutex_);
    juce::String trackPath_ ROOM_GUARDED_BY(metaMutex_);
    juce::String errorMessage_ ROOM_GUARDED_BY(metaMutex_);
};

} // namespace roombacking
