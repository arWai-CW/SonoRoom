#pragma once

#include "RoomPeerReceiveAudio.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace roompeerreceive
{
class Insert
{
public:
    using Plugin = std::shared_ptr<juce::AudioPluginInstance>;
    struct Playback
    {
        double rate;
        int blockSize;
    };

    void prepare(double newRate, int newBlockSize)
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        releasePlugin();
        {
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            rate = newRate;
            blockSize = newBlockSize;
        }
        preparePlugin();
    }

    void release()
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        releasePlugin();
        const juce::SpinLock::ScopedLockType stateGuard(stateLock);
        rate = 0;
        blockSize = 0;
    }

    bool install(std::unique_ptr<juce::AudioPluginInstance> candidate)
    {
        if (!candidate || candidate->getBusCount(true) == 0 || candidate->getBusCount(false) == 0)
            return false;

        const int channels = receiveChannels.load();
        if (channels != 1 && channels != 2)
            return false;

        auto layout = candidate->getBusesLayout();
        for (auto& bus : layout.inputBuses)
            bus = juce::AudioChannelSet::disabled();
        for (auto& bus : layout.outputBuses)
            bus = juce::AudioChannelSet::disabled();
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.inputBuses.getReference(0) = layout.outputBuses.getReference(0) = set;
        if (!candidate->setBusesLayout(layout))
            return false;

        Plugin replacement(candidate.release(), [](juce::AudioPluginInstance* instance)
        {
            auto* messageManager = juce::MessageManager::getInstanceWithoutCreating();
            if (messageManager && !messageManager->isThisTheMessageThread()) {
                auto owner = std::shared_ptr<juce::AudioPluginInstance>(instance);
                juce::MessageManager::callAsync([owner] { juce::ignoreUnused(owner); });
            } else {
                delete instance;
            }
        });
        {
            const juce::SpinLock::ScopedLockType guard(lock);
            releasePlugin();
            {
                const juce::SpinLock::ScopedLockType stateGuard(stateLock);
                plugin.swap(replacement);
                pluginChannels = channels;
            }
            bypassed = false;
            preparePlugin();
        }
        return true;
    }

    void remove()
    {
        Plugin previous;
        {
            const juce::SpinLock::ScopedLockType guard(lock);
            releasePlugin();
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            plugin.swap(previous);
        }
    }

    Plugin getPlugin() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return plugin;
    }

    Playback getPlayback() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return { rate, blockSize };
    }

    void setReceiveChannels(int channels) { receiveChannels = channels; }
    int getReceiveChannels() const { return receiveChannels.load(); }
    int getPluginChannels() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return pluginChannels;
    }
    void setBypassed(bool shouldBypass) { bypassed = shouldBypass; }
    bool isBypassed() const { return bypassed.load(); }
    int getLatencySamples() const { return latencySamples.load(); }

    template <typename UseAudio>
    void withLocalAudio(juce::AudioBuffer<float>& networkAudio, int channels, int samples, UseAudio&& use)
    {
        const juce::SpinLock::ScopedTryLockType guard(lock);
        if (!guard.isLocked() || !prepared || bypassed.load() || channels != pluginChannels
            || networkAudio.getNumChannels() > maxChannels || samples > blockSize || plugin->isSuspended()) {
            use(networkAudio);
            return;
        }

        juce::AudioBuffer<float> localBlock(scratch.getArrayOfWritePointers(), networkAudio.getNumChannels(), samples);
        use(localAudio(networkAudio, localBlock, channels, samples, [this](auto& audio, int chans, int count)
        {
            juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), chans, count);
            midi.clear();
            plugin->processBlock(block, midi);
            latencySamples.store(plugin->getLatencySamples());
        }));
    }

    ~Insert()
    {
        if (!prepared)
            return;
        auto* messageManager = juce::MessageManager::getInstanceWithoutCreating();
        if (messageManager && !messageManager->isThisTheMessageThread()
            && juce::MessageManager::callAsync([instance = plugin] { instance->releaseResources(); }))
            return;
        plugin->releaseResources();
    }

private:
    void releasePlugin()
    {
        if (prepared) {
            plugin->releaseResources();
            prepared = false;
        }
    }

    void preparePlugin()
    {
        if (plugin && rate > 0 && blockSize > 0) {
            scratch.setSize(maxChannels, blockSize);
            midi.ensureSize(2048);
            plugin->setRateAndBufferSizeDetails(rate, blockSize);
            plugin->prepareToPlay(rate, blockSize);
            latencySamples.store(plugin->getLatencySamples());
            prepared = true;
        }
    }

    // JUCE's non-owning AudioBuffer allocates its channel pointer table at 32 channels.
    static constexpr int maxChannels = 31;
    juce::SpinLock lock;
    mutable juce::SpinLock stateLock;
    Plugin plugin;
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    std::atomic<int> receiveChannels { 0 };
    std::atomic<int> latencySamples { 0 };
    std::atomic<bool> bypassed { false };
    double rate = 0;
    int blockSize = 0, pluginChannels = 0;
    bool prepared = false;
};
}
