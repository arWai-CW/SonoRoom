// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include "RoomAudioGate.h"
#include "RoomThreadSafety.h"
#ifndef ROOM_SHARED_REVERB_HOST_CORE_ONLY
#include <juce_audio_processors/juce_audio_processors.h>
#endif
#include <atomic>
#include <memory>
#include <mutex>

namespace roomsharedreverb
{

// Hosts a single plugin instance without holding the audio-thread gate across
// prepareToPlay(), releaseResources(), reset(), or UI metadata queries.
// Control-plane mutations (swapPlugin, reprepare, resetIfPresent) are serialized
// by controlMutex so they cannot race, lose a concurrently installed plugin,
// destroy a plugin inside ScopedControlSwap, or split-brain metadata.
// Lock order: controlMutex -> audioGate / metaMutex. Audio thread never locks.
template <typename PluginT, typename StringT, typename MidiT, typename MetaExtractor>
class PluginHostCore
{
public:
    using PluginPtr = std::unique_ptr<PluginT>;
    struct Metadata
    {
        StringT name;
        StringT identifier;
        int latencySamples = 0;
    };

    PluginHostCore() = default;

    // Swaps in an already-prepared plugin (or nullptr to clear).
    // Returns the previous plugin so the caller can release/destroy it outside the gate and mutex.
    PluginPtr swapPlugin(PluginPtr replacement, int newBlockSize) ROOM_REQUIRES(!controlMutex, !metaMutex)
    {
        const bool nowPresent = replacement != nullptr;
        const Metadata meta = nowPresent ? MetaExtractor::extract(*replacement) : Metadata {};

        roomts::LockGuard controlGuard(controlMutex);
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            plugin.swap(replacement);
            blockSize = nowPresent ? newBlockSize : 0;
        }
        if (!nowPresent)
            present.store(false, std::memory_order_release);
        {
            roomts::LockGuard metaGuard(metaMutex);
            cachedName = meta.name;
            cachedIdentifier = meta.identifier;
        }
        latencySamples.store(meta.latencySamples, std::memory_order_release);
        if (nowPresent)
            present.store(true, std::memory_order_release);
        return replacement;
    }

    // Re-prepares the currently hosted plugin without holding the audio gate during
    // releaseResources() / prepareToPlay(). Returns true if a plugin was present.
    bool reprepare(double sampleRate, int newBlockSize) ROOM_REQUIRES(!controlMutex)
    {
        roomts::LockGuard controlGuard(controlMutex);
        PluginPtr detached;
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

    void resetIfPresent() ROOM_REQUIRES(!controlMutex)
    {
        roomts::LockGuard controlGuard(controlMutex);
        PluginPtr detached;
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

    // Message-thread only: returns raw pointer for creating a plugin editor window
    // or reading/writing plugin state on the message thread. Locking controlMutex
    // avoids observing a detached nullptr during concurrent reprepare()/resetIfPresent();
    // swapPlugin() itself must only run on the message thread so the returned pointer
    // remains valid for the duration of the message-thread call.
    PluginT* getForEditorOnMessageThread() const ROOM_REQUIRES(!controlMutex)
    {
        roomts::LockGuard controlGuard(controlMutex);
        return plugin.get();
    }

    bool hasPlugin() const noexcept
    {
        return present.load(std::memory_order_acquire);
    }

    StringT getName() const ROOM_REQUIRES(!metaMutex)
    {
        roomts::LockGuard metaGuard(metaMutex);
        return cachedName;
    }

    StringT getIdentifier() const ROOM_REQUIRES(!metaMutex)
    {
        roomts::LockGuard metaGuard(metaMutex);
        return cachedIdentifier;
    }

    int getLatencySamples() const noexcept
    {
        return latencySamples.load(std::memory_order_acquire);
    }

    // Audio-thread entry: lock-free try-enter. Calls `fn(plugin, blockSize, midi)`
    // if a prepared plugin is available; returns false if unavailable or paused.
    // Safety rationale: the audio thread acquires roomaudio::AudioGate::ScopedAudioTryEnter
    // instead of controlMutex. Every control-plane write to `plugin` or `blockSize` is
    // bracketed by ScopedControlSwap(audioGate), which guarantees mutual exclusion with
    // any entered audio block.
    template <typename Fn>
    bool tryProcessOnAudioThread(Fn&& fn) ROOM_NO_THREAD_SAFETY_ANALYSIS
    {
        roomaudio::AudioGate::ScopedAudioTryEnter guard(audioGate);
        if (!guard.isEntered() || !plugin || blockSize <= 0)
            return false;
        fn(*plugin, blockSize, midi);
        latencySamples.store(plugin->getLatencySamples(), std::memory_order_relaxed);
        return true;
    }

private:
    mutable roomts::Mutex controlMutex;
    roomaudio::AudioGate audioGate;
    PluginPtr plugin ROOM_GUARDED_BY(controlMutex);
    int blockSize ROOM_GUARDED_BY(controlMutex) = 0;
    MidiT midi;

    mutable roomts::Mutex metaMutex;
    StringT cachedName ROOM_GUARDED_BY(metaMutex);
    StringT cachedIdentifier ROOM_GUARDED_BY(metaMutex);
    std::atomic<bool> present { false };
    std::atomic<int> latencySamples { 0 };
};

#ifndef ROOM_SHARED_REVERB_HOST_CORE_ONLY
struct JucePluginMetadataExtractor
{
    struct Metadata
    {
        juce::String name;
        juce::String identifier;
        int latencySamples = 0;
    };

    static Metadata extract(const juce::AudioPluginInstance& instance)
    {
        return { instance.getName(),
                 instance.getPluginDescription().createIdentifierString(),
                 instance.getLatencySamples() };
    }
};

// Hosts the single stereo shared-reverb AudioPluginInstance without holding an
// audio-thread spinlock across prepareToPlay(), releaseResources(), or UI queries.
class PluginHost
{
public:
    PluginHost() = default;

    std::unique_ptr<juce::AudioPluginInstance> swapPlugin(
        std::unique_ptr<juce::AudioPluginInstance> replacement, int newBlockSize)
    {
        return core.swapPlugin(std::move(replacement), newBlockSize);
    }

    bool reprepare(double sampleRate, int newBlockSize)
    {
        return core.reprepare(sampleRate, newBlockSize);
    }

    void resetIfPresent()
    {
        core.resetIfPresent();
    }

    juce::AudioPluginInstance* getForEditorOnMessageThread() const
    {
        return core.getForEditorOnMessageThread();
    }

    bool hasPlugin() const noexcept
    {
        return core.hasPlugin();
    }

    juce::String getName() const
    {
        return core.getName();
    }

    juce::String getIdentifier() const
    {
        return core.getIdentifier();
    }

    int getLatencySamples() const noexcept
    {
        return core.getLatencySamples();
    }

    template <typename Fn>
    bool tryProcessOnAudioThread(Fn&& fn)
    {
        return core.tryProcessOnAudioThread(std::forward<Fn>(fn));
    }

private:
    struct Extractor
    {
        using Core = PluginHostCore<juce::AudioPluginInstance, juce::String, juce::MidiBuffer, Extractor>;
        static typename Core::Metadata extract(const juce::AudioPluginInstance& instance)
        {
            const auto meta = JucePluginMetadataExtractor::extract(instance);
            return { meta.name, meta.identifier, meta.latencySamples };
        }
    };

    PluginHostCore<juce::AudioPluginInstance, juce::String, juce::MidiBuffer, Extractor> core;
};
#endif

} // namespace roomsharedreverb
