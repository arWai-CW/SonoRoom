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
        rate.store(newRate, std::memory_order_release);
        blockSize.store(newBlockSize, std::memory_order_release);
        deviceActive.store(newRate > 0 && newBlockSize > 0, std::memory_order_release);
        if (newRate > 0 && newBlockSize > 0) {
            scratch.setSize(maxChannels, std::max(scratch.getNumSamples(), newBlockSize), false, false, true);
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
        // Keep the last valid rate/blockSize: scratch stays sized for them,
        // and withLocalAudio() on the audio thread reads blockSize to guard
        // its bounds. Only the active flag changes, so a later prepare() or
        // the processor-side resync can re-activate the chain.
        deviceActive.store(false, std::memory_order_release);
    }

    bool isDeviceActive() const { return deviceActive.load(std::memory_order_acquire); }

    bool install(int index, std::unique_ptr<juce::AudioPluginInstance> candidate,
                 bool bypassed = false, const juce::MemoryBlock* state = nullptr)
    {
        if (index < 0 || index >= capacity || !candidate || candidate->getBusCount(true) == 0 || candidate->getBusCount(false) == 0)
            return false;

        const int channels = receiveChannels.load();
        if (channels != 0 && channels != 1 && channels != 2)
            return false;

        if (rate.load() <= 0 || blockSize.load() <= 0)
            return false;

        auto layout = candidate->getBusesLayout();
        for (auto& bus : layout.inputBuses)
            bus = juce::AudioChannelSet::disabled();
        for (auto& bus : layout.outputBuses)
            bus = juce::AudioChannelSet::disabled();
        // While the peer format is unknown (0), optimistically prepare as
        // stereo; the slot stays inactive until setReceiveChannels() reports
        // the real layout, and mono peers trigger a re-layout there.
        const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        layout.inputBuses.getReference(0) = layout.outputBuses.getReference(0) = set;
        if (!candidate->setBusesLayout(layout))
            return false;

        if (state && state->getSize() > 0)
            candidate->setStateInformation(state->getData(), (int)state->getSize());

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
                slot.bypassed = bypassed;
            }
            preparePlugin(slot);
        }
        return true;
    }

    void clear()
    {
        std::array<Plugin, capacity> previous;
        {
            const juce::SpinLock::ScopedLockType guard(lock);
            for (int i = 0; i < capacity; ++i)
                releasePlugin(slots[i]);
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            for (int i = 0; i < capacity; ++i) {
                slots[i].plugin.swap(previous[i]);
                slots[i].channels = 0;
                slots[i].bypassed = false;
                latency[i].store(0);
            }
        }
    }

    void remove(int index)
    {
        if (index < 0 || index >= capacity)
            return;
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
        if (index < 0 || index >= capacity || destination < 0 || destination >= capacity)
            return;
        const juce::SpinLock::ScopedLockType guard(lock);
        const juce::SpinLock::ScopedLockType stateGuard(stateLock);
        if (!slots[index].plugin)
            return;
        int lastOccupied = -1;
        for (int i = 0; i < capacity; ++i)
            if (slots[i].plugin)
                lastOccupied = i;
        if (lastOccupied < 0)
            return;
        destination = std::clamp(destination, 0, lastOccupied);
        if (index == destination)
            return;
        reorderRange(lastOccupied + 1, index, destination, [&](int a, int b) {
            swapSlots(a, b);
        });
    }

    int occupiedCount() const
    {
        const juce::SpinLock::ScopedLockType guard(stateLock);
        int count = 0;
        for (const auto& slot : slots)
            if (slot.plugin)
                ++count;
        return count;
    }

    Plugin getPlugin(int index) const
    {
        if (index < 0 || index >= capacity)
            return {};
        const juce::SpinLock::ScopedLockType guard(stateLock);
        return slots[index].plugin;
    }

    Playback getPlayback() const
    {
        return { rate.load(std::memory_order_acquire), blockSize.load(std::memory_order_acquire) };
    }

    void setReceiveChannels(int channels)
    {
        if (receiveChannels.exchange(channels) == channels)
            return;
        // slots installed optimistically while the format was still unknown
        // (slot.channels == 0) now get their real layout, if possible.
        if (channels != 1 && channels != 2)
            return;
        const juce::SpinLock::ScopedLockType guard(lock);
        const auto wanted = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        for (auto& slot : slots) {
            if (!slot.plugin || slot.channels != 0)
                continue;
            releasePlugin(slot);
            bool layoutOk = true;
            if (slot.plugin->getBusesLayout().getMainInputChannelSet() != wanted) {
                auto layout = slot.plugin->getBusesLayout();
                layout.inputBuses.getReference(0) = layout.outputBuses.getReference(0) = wanted;
                layoutOk = slot.plugin->setBusesLayout(layout);
            }
            if (layoutOk)
                preparePlugin(slot);
            const juce::SpinLock::ScopedLockType stateGuard(stateLock);
            slot.channels = channels; // re-laid out when possible; otherwise stays inactive
        }
    }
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
        if (index < 0 || index >= capacity)
            return;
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
        if (!guard.isLocked() || networkAudio.getNumChannels() > maxChannels
            || samples > blockSize.load(std::memory_order_acquire)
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
        const double r = rate.load(std::memory_order_acquire);
        const int bs = blockSize.load(std::memory_order_acquire);
        if (slot.plugin && r > 0 && bs > 0 && deviceActive.load(std::memory_order_acquire)) {
            slot.plugin->setRateAndBufferSizeDetails(r, bs);
            slot.plugin->prepareToPlay(r, bs);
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
    std::atomic<double> rate { 0 };
    std::atomic<int> blockSize { 0 };
    std::atomic<bool> deviceActive { false };
};
}
