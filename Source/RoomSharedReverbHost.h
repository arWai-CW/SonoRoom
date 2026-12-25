// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include "RoomAudioGate.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <mutex>

namespace roomsharedreverb
{

// Hosts the single stereo shared-reverb AudioPluginInstance without holding an
// audio-thread spinlock across prepareToPlay(), releaseResources(), or UI queries.
class PluginHost
{
public:
    PluginHost() = default;

    // Swaps in an already-prepared stereo plugin (or nullptr to clear).
    // Returns the previous plugin so the caller can release/destroy it outside the gate.
    std::unique_ptr<juce::AudioPluginInstance> swapPlugin(
        std::unique_ptr<juce::AudioPluginInstance> replacement, int newBlockSize)
    {
        const bool nowPresent = replacement != nullptr;
        const juce::String newName = nowPresent ? replacement->getName() : juce::String();
        const juce::String newId = nowPresent
            ? replacement->getPluginDescription().createIdentifierString()
            : juce::String();
        const int newLatency = nowPresent ? replacement->getLatencySamples() : 0;

        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            plugin.swap(replacement);
            blockSize = nowPresent ? newBlockSize : 0;
        }
        {
            std::lock_guard<std::mutex> metaGuard(metaMutex);
            cachedName = newName;
            cachedIdentifier = newId;
        }
        present.store(nowPresent, std::memory_order_release);
        latencySamples.store(newLatency, std::memory_order_release);
        return replacement;
    }

    // Re-prepares the currently hosted plugin without holding the audio gate during
    // releaseResources() / prepareToPlay(). Returns true if a plugin was present.
    bool reprepare(double sampleRate, int newBlockSize)
    {
        std::unique_ptr<juce::AudioPluginInstance> detached;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            detached = std::move(plugin);
            blockSize = 0;
        }
        if (!detached)
            return false;

        detached->releaseResources();
        detached->setRateAndBufferSizeDetails(sampleRate, newBlockSize);
        detached->prepareToPlay(sampleRate, newBlockSize);
        const int newLatency = detached->getLatencySamples();

        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            plugin = std::move(detached);
            blockSize = newBlockSize;
        }
        latencySamples.store(newLatency, std::memory_order_release);
        return true;
    }

    void resetIfPresent()
    {
        std::unique_ptr<juce::AudioPluginInstance> detached;
        int savedBlockSize = 0;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            detached = std::move(plugin);
            savedBlockSize = blockSize;
            blockSize = 0;
        }
        if (!detached)
            return;

        detached->reset();

        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            plugin = std::move(detached);
            blockSize = savedBlockSize;
        }
    }

    // Message-thread only: returns raw pointer for creating a plugin editor window.
    juce::AudioPluginInstance* getForEditorOnMessageThread() const noexcept
    {
        return plugin.get();
    }

    bool hasPlugin() const noexcept
    {
        return present.load(std::memory_order_acquire);
    }

    juce::String getName() const
    {
        std::lock_guard<std::mutex> metaGuard(metaMutex);
        return cachedName;
    }

    juce::String getIdentifier() const
    {
        std::lock_guard<std::mutex> metaGuard(metaMutex);
        return cachedIdentifier;
    }

    int getLatencySamples() const noexcept
    {
        return latencySamples.load(std::memory_order_acquire);
    }

    // Audio-thread entry: lock-free try-enter. Calls `fillAndProcess(plugin, blockSize, midi)`
    // if a prepared plugin is available; returns false if unavailable or paused.
    template <typename Fn>
    bool tryProcessOnAudioThread(Fn&& fn)
    {
        roomaudio::AudioGate::ScopedAudioTryEnter guard(audioGate);
        if (!guard.isEntered() || !plugin || blockSize <= 0)
            return false;
        fn(*plugin, blockSize, midi);
        latencySamples.store(plugin->getLatencySamples(), std::memory_order_relaxed);
        return true;
    }

private:
    roomaudio::AudioGate audioGate;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    int blockSize = 0;
    juce::MidiBuffer midi;

    mutable std::mutex metaMutex;
    juce::String cachedName;
    juce::String cachedIdentifier;
    std::atomic<bool> present { false };
    std::atomic<int> latencySamples { 0 };
};

} // namespace roomsharedreverb
