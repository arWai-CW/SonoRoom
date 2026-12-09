#pragma once

#include "RoomPeerReceiveAudio.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

namespace roompeerreceive
{
class Insert
{
public:
    static constexpr int capacity = 8;
    using Plugin = std::shared_ptr<juce::AudioPluginInstance>;
    struct Playback
    {
        double rate;
        int blockSize;
    };

    void prepare(double newRate, int newBlockSize)
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        for (auto& slot : slots)
            releasePlugin(slot);
        {
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            rate = newRate;
            blockSize = newBlockSize;
        }
        if (rate > 0 && blockSize > 0) {
            scratch.setSize(maxChannels, blockSize);
            midi.ensureSize(2048);
            for (auto& slot : slots)
                preparePlugin(slot);
        }
    }

    void release()
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        for (auto& slot : slots)
            releasePlugin(slot);
        const juce::SpinLock::ScopedLockType stateGuard(stateLock);
        rate = 0;
        blockSize = 0;
    }

    bool install(int index, std::unique_ptr<juce::AudioPluginInstance> candidate)
    {
        if (index < 0 || index >= capacity || !candidate || candidate->getBusCount(true) == 0 || candidate->getBusCount(false) == 0)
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
            auto& slot = slots[index];
            releasePlugin(slot);
            {
                const juce::SpinLock::ScopedLockType stateGuard(stateLock);
                slot.plugin.swap(replacement);
                slot.channels = channels;
                slot.bypassed = false;
            }
            preparePlugin(slot);
        }
        return true;
    }

    void remove(int index)
    {
        Plugin previous;
        {
            const juce::SpinLock::ScopedLockType guard(lock);
            releasePlugin(slots[index]);
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            slots[index].plugin.swap(previous);
            for (int next = index + 1; next < capacity; ++next)
                swapSlots(next - 1, next);
        }
    }

    void move(int index, int destination)
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        const juce::SpinLock::ScopedLockType stateGuard(stateLock);
        if (slots[index].plugin && slots[destination].plugin)
            swapSlots(index, destination);
    }

    Plugin getPlugin(int index) const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return slots[index].plugin;
    }

    Playback getPlayback() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return { rate, blockSize };
    }

    void setReceiveChannels(int channels) { receiveChannels = channels; }
    int getReceiveChannels() const { return receiveChannels.load(); }
    struct SlotStatus
    {
        Plugin plugin;
        int channels;
        bool bypassed;
        int latencySamples;
    };

    std::array<SlotStatus, capacity> getSlots() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        std::array<SlotStatus, capacity> result;
        for (int i = 0; i < capacity; ++i) {
            const auto& slot = slots[i];
            result[i] = { slot.plugin, slot.channels, slot.bypassed, latency[i].load() };
        }
        return result;
    }

    void setBypassed(int index, bool shouldBypass)
    {
        const juce::SpinLock::ScopedLockType guard(lock);
        const juce::SpinLock::ScopedLockType stateGuard(stateLock);
        slots[index].bypassed = shouldBypass;
    }

    template <typename UseAudio>
    void withLocalAudio(juce::AudioBuffer<float>& networkAudio, int channels, int samples, UseAudio&& use)
    {
        const juce::SpinLock::ScopedTryLockType guard(lock);
        const auto enabled = [channels](const Slot& slot) {
            return slot.prepared && !slot.bypassed && slot.channels == channels && !slot.plugin->isSuspended();
        };
        if (!guard.isLocked() || networkAudio.getNumChannels() > maxChannels || samples > blockSize
            || std::none_of(slots.begin(), slots.end(), enabled)) {
            use(networkAudio);
            return;
        }

        juce::AudioBuffer<float> localBlock(scratch.getArrayOfWritePointers(), networkAudio.getNumChannels(), samples);
        use(localAudio(networkAudio, localBlock, channels, samples, [&](auto& audio, int chans, int count)
        {
            juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), chans, count);
            processChain(slots, enabled, [&](auto& slot) {
                midi.clear();
                slot.plugin->processBlock(block, midi);
                latency[&slot - slots.data()].store(slot.plugin->getLatencySamples());
            });
        }));
    }

    ~Insert()
    {
        auto* messageManager = juce::MessageManager::getInstanceWithoutCreating();
        for (auto& slot : slots) {
            if (slot.prepared && messageManager && !messageManager->isThisTheMessageThread()
                && juce::MessageManager::callAsync([instance = slot.plugin] { instance->releaseResources(); }))
                continue;
            releasePlugin(slot);
        }
    }

private:
    void swapSlots(int first, int second)
    {
        std::swap(slots[first], slots[second]);
        latency[first].store(latency[second].exchange(latency[first].load()));
    }

    struct Slot
    {
        Plugin plugin;
        int channels = 0;
        bool bypassed = false, prepared = false;
    };

    void releasePlugin(Slot& slot)
    {
        if (slot.prepared) {
            slot.plugin->releaseResources();
            slot.prepared = false;
        }
    }

    void preparePlugin(Slot& slot)
    {
        if (slot.plugin && rate > 0 && blockSize > 0) {
            slot.plugin->setRateAndBufferSizeDetails(rate, blockSize);
            slot.plugin->prepareToPlay(rate, blockSize);
            latency[&slot - slots.data()].store(slot.plugin->getLatencySamples());
            slot.prepared = true;
        }
    }

    // JUCE's non-owning AudioBuffer allocates its channel pointer table at 32 channels.
    static constexpr int maxChannels = 31;
    juce::SpinLock lock;
    mutable juce::SpinLock stateLock;
    std::array<Slot, capacity> slots;
    std::array<std::atomic<int>, capacity> latency {};
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    std::atomic<int> receiveChannels { 0 };
    double rate = 0;
    int blockSize = 0;
};
}
