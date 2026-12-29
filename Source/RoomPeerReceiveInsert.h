#pragma once

#include "RoomAudioGate.h"
#include "RoomPeerReceiveAudio.h"
#include "RoomThreadSafety.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <mutex>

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

    void prepare(double newRate, int newBlockSize) ROOM_REQUIRES(!stateMutex)
    {
        auto controlLock = audioGate.lockControl();
        std::array<Plugin, capacity> toRelease;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                if (slots[i].prepared) {
                    toRelease[i] = slots[i].plugin;
                    slots[i].prepared = false;
                }
            }
            rate.store(newRate, std::memory_order_release);
            blockSize.store(newBlockSize, std::memory_order_release);
            deviceActive.store(newRate > 0 && newBlockSize > 0, std::memory_order_release);
            if (newRate > 0 && newBlockSize > 0) {
                scratch.setSize(maxChannels, std::max(scratch.getNumSamples(), newBlockSize), false, false, true);
                midi.ensureSize(2048);
            }
        }
        // Release & prepare outside the audio gate so the audio thread never waits on heavy plugin calls.
        for (auto& plugin : toRelease)
            if (plugin)
                plugin->releaseResources();

        if (newRate > 0 && newBlockSize > 0) {
            std::array<Plugin, capacity> toPrepare;
            {
                roomts::LockGuard stateGuard(stateMutex);
                for (int i = 0; i < capacity; ++i)
                    toPrepare[i] = slots[i].plugin;
            }
            std::array<int, capacity> newLatencies {};
            for (int i = 0; i < capacity; ++i) {
                if (toPrepare[i]) {
                    toPrepare[i]->setRateAndBufferSizeDetails(newRate, newBlockSize);
                    toPrepare[i]->prepareToPlay(newRate, newBlockSize);
                    newLatencies[i] = toPrepare[i]->getLatencySamples();
                }
            }
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                if (toPrepare[i] && slots[i].plugin == toPrepare[i]) {
                    latency[i].store(newLatencies[i], std::memory_order_release);
                    slots[i].prepared = true;
                }
            }
        }
    }

    void release() ROOM_REQUIRES(!stateMutex)
    {
        auto controlLock = audioGate.lockControl();
        std::array<Plugin, capacity> toRelease;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                if (slots[i].prepared) {
                    toRelease[i] = slots[i].plugin;
                    slots[i].prepared = false;
                }
            }
            // Keep the last valid rate/blockSize: scratch stays sized for them,
            // and withLocalAudio() on the audio thread reads blockSize to guard
            // its bounds. Only the active flag changes, so a later prepare() or
            // the processor-side resync can re-activate the chain.
            deviceActive.store(false, std::memory_order_release);
        }
        for (auto& plugin : toRelease)
            if (plugin)
                plugin->releaseResources();
    }

    bool isDeviceActive() const { return deviceActive.load(std::memory_order_acquire); }

    bool install(int index, std::unique_ptr<juce::AudioPluginInstance> candidate, bool bypassed = false,
                 const juce::MemoryBlock* state = nullptr) ROOM_REQUIRES(!stateMutex)
    {
        if (index < 0 || index >= capacity || !candidate || candidate->getBusCount(true) == 0 || candidate->getBusCount(false) == 0)
            return false;

        const int channels = receiveChannels.load();
        if (channels != 0 && channels != 1 && channels != 2)
            return false;

        const double r = rate.load(std::memory_order_acquire);
        const int bs = blockSize.load(std::memory_order_acquire);
        if (r <= 0 || bs <= 0)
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

        const bool shouldPrepare = deviceActive.load(std::memory_order_acquire);
        int initialLatency = 0;
        if (shouldPrepare) {
            candidate->setRateAndBufferSizeDetails(r, bs);
            candidate->prepareToPlay(r, bs);
            initialLatency = candidate->getLatencySamples();
        }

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

        Plugin previous;
        bool previousWasPrepared = false;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            auto& slot = slots[index];
            previousWasPrepared = slot.prepared;
            slot.prepared = shouldPrepare;
            latency[index].store(initialLatency, std::memory_order_release);
            slot.plugin.swap(replacement);
            slot.channels = channels;
            slot.bypassed = bypassed;
            refreshAnySlotFlagLocked();
            previous = std::move(replacement);
        }
        if (previous && previousWasPrepared)
            previous->releaseResources();
        return true;
    }

    void clear() ROOM_REQUIRES(!stateMutex)
    {
        std::array<Plugin, capacity> previous;
        std::array<bool, capacity> wasPrepared {};
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                wasPrepared[i] = slots[i].prepared;
                slots[i].prepared = false;
                slots[i].plugin.swap(previous[i]);
                slots[i].channels = 0;
                slots[i].bypassed = false;
                latency[i].store(0, std::memory_order_release);
            }
            refreshAnySlotFlagLocked();
        }
        for (int i = 0; i < capacity; ++i)
            if (previous[i] && wasPrepared[i])
                previous[i]->releaseResources();
    }

    void remove(int index) ROOM_REQUIRES(!stateMutex)
    {
        if (index < 0 || index >= capacity)
            return;
        Plugin previous;
        bool wasPrepared = false;
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            wasPrepared = slots[index].prepared;
            slots[index].prepared = false;
            slots[index].plugin.swap(previous);
            slots[index].channels = 0;
            slots[index].bypassed = false;
            latency[index].store(0, std::memory_order_release);
            for (int next = index + 1; next < capacity; ++next)
                swapSlots(next - 1, next);
            refreshAnySlotFlagLocked();
        }
        if (previous && wasPrepared)
            previous->releaseResources();
    }

    void move(int index, int destination) ROOM_REQUIRES(!stateMutex)
    {
        if (index < 0 || index >= capacity || destination < 0 || destination >= capacity)
            return;
        roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
        roomts::LockGuard stateGuard(stateMutex);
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
        // Synchronous callback executed while stateGuard is held above.
        reorderRange(lastOccupied + 1, index, destination,
                     [&](int a, int b) ROOM_NO_THREAD_SAFETY_ANALYSIS { swapSlots(a, b); });
    }

    bool hasAnySlot() const noexcept { return anyPluginInstalled.load(std::memory_order_acquire); }

    int occupiedCount() const ROOM_REQUIRES(!stateMutex)
    {
        roomts::LockGuard guard(stateMutex);
        int count = 0;
        for (const auto& slot : slots)
            if (slot.plugin)
                ++count;
        return count;
    }

    Plugin getPlugin(int index) const ROOM_REQUIRES(!stateMutex)
    {
        if (index < 0 || index >= capacity)
            return {};
        roomts::LockGuard guard(stateMutex);
        return slots[index].plugin;
    }

    Playback getPlayback() const
    {
        return { rate.load(std::memory_order_acquire), blockSize.load(std::memory_order_acquire) };
    }

    void setReceiveChannels(int channels) ROOM_REQUIRES(!stateMutex)
    {
        if (receiveChannels.exchange(channels) == channels)
            return;
        // slots installed optimistically while the format was still unknown
        // (slot.channels == 0) now get their real layout, if possible.
        if (channels != 1 && channels != 2)
            return;

        auto controlLock = audioGate.lockControl();
        std::array<Plugin, capacity> candidates;
        std::array<bool, capacity> wasPrepared {};
        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                if (slots[i].plugin && slots[i].channels == 0) {
                    candidates[i] = slots[i].plugin;
                    wasPrepared[i] = slots[i].prepared;
                    slots[i].prepared = false;
                }
            }
        }

        const auto wanted = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
        const double r = rate.load(std::memory_order_acquire);
        const int bs = blockSize.load(std::memory_order_acquire);
        const bool active = deviceActive.load(std::memory_order_acquire) && r > 0 && bs > 0;
        std::array<bool, capacity> rePrepared {};
        std::array<int, capacity> newLatencies {};

        for (int i = 0; i < capacity; ++i) {
            if (!candidates[i])
                continue;
            if (wasPrepared[i])
                candidates[i]->releaseResources();
            bool layoutOk = true;
            if (candidates[i]->getBusesLayout().getMainInputChannelSet() != wanted) {
                auto layout = candidates[i]->getBusesLayout();
                layout.inputBuses.getReference(0) = layout.outputBuses.getReference(0) = wanted;
                layoutOk = candidates[i]->setBusesLayout(layout);
            }
            if (layoutOk && active) {
                candidates[i]->setRateAndBufferSizeDetails(r, bs);
                candidates[i]->prepareToPlay(r, bs);
                newLatencies[i] = candidates[i]->getLatencySamples();
                rePrepared[i] = true;
            }
        }

        {
            roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
            roomts::LockGuard stateGuard(stateMutex);
            for (int i = 0; i < capacity; ++i) {
                if (candidates[i] && slots[i].plugin == candidates[i]) {
                    slots[i].channels = channels;
                    slots[i].prepared = rePrepared[i];
                    if (rePrepared[i])
                        latency[i].store(newLatencies[i], std::memory_order_release);
                }
            }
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

    std::array<SlotStatus, capacity> getSlots() const ROOM_REQUIRES(!stateMutex)
    {
        roomts::LockGuard guard(stateMutex);
        std::array<SlotStatus, capacity> result;
        for (int i = 0; i < capacity; ++i) {
            const auto& slot = slots[i];
            result[i] = { slot.plugin, slot.channels, slot.bypassed, latency[i].load(std::memory_order_acquire) };
        }
        return result;
    }

    void setBypassed(int index, bool shouldBypass) ROOM_REQUIRES(!stateMutex)
    {
        if (index < 0 || index >= capacity)
            return;
        roomaudio::AudioGate::ScopedControlSwap swap(audioGate);
        roomts::LockGuard stateGuard(stateMutex);
        slots[index].bypassed = shouldBypass;
    }

    // Safety rationale: the audio thread acquires roomaudio::AudioGate::ScopedAudioTryEnter
    // instead of stateMutex. Every control-plane mutation of `slots` is bracketed by
    // ScopedControlSwap(audioGate), ensuring mutual exclusion with any entered audio block.
    template <typename UseAudio>
    void withLocalAudio(juce::AudioBuffer<float>& networkAudio, int channels, int samples,
                        UseAudio&& use) ROOM_NO_THREAD_SAFETY_ANALYSIS
    {
        // Fast path: skip audioGate CAS, 8-slot scan, and virtual isSuspended() when no plugins exist.
        // Relaxed is safe because when true, ScopedAudioTryEnter synchronizes with ScopedControlSwap.
        if (!anyPluginInstalled.load(std::memory_order_relaxed)) {
            use(networkAudio);
            return;
        }
        roomaudio::AudioGate::ScopedAudioTryEnter guard(audioGate);
        const auto enabled = [channels](const Slot& slot) {
            return slot.prepared && !slot.bypassed && slot.channels == channels && !slot.plugin->isSuspended();
        };
        if (!guard.isEntered() || networkAudio.getNumChannels() > maxChannels
            || samples > blockSize.load(std::memory_order_acquire)
            || std::none_of(slots.begin(), slots.end(), enabled)) {
            use(networkAudio);
            return;
        }

        juce::AudioBuffer<float> localBlock(scratch.getArrayOfWritePointers(), networkAudio.getNumChannels(), samples);
        use(localAudio(networkAudio, localBlock, channels, samples,
                       [&](auto& audio, int chans, int count) ROOM_NO_THREAD_SAFETY_ANALYSIS {
                           juce::AudioBuffer<float> block(audio.getArrayOfWritePointers(), chans, count);
                           processChain(slots, enabled, [&](auto& slot) ROOM_NO_THREAD_SAFETY_ANALYSIS {
                               midi.clear();
                               slot.plugin->processBlock(block, midi);
                               latency[&slot - slots.data()].store(slot.plugin->getLatencySamples(),
                                                                   std::memory_order_relaxed);
                           });
                       }));
    }

    // Destructor runs after all external callers and audio callbacks have stopped.
    ~Insert() ROOM_NO_THREAD_SAFETY_ANALYSIS
    {
        auto* messageManager = juce::MessageManager::getInstanceWithoutCreating();
        for (auto& slot : slots) {
            if (slot.prepared && messageManager && !messageManager->isThisTheMessageThread()
                && juce::MessageManager::callAsync([instance = slot.plugin] { instance->releaseResources(); }))
                continue;
            if (slot.prepared && slot.plugin) {
                slot.plugin->releaseResources();
                slot.prepared = false;
            }
        }
    }

private:
    void refreshAnySlotFlagLocked() noexcept ROOM_REQUIRES(stateMutex)
    {
        bool found = false;
        for (const auto& s : slots) {
            if (s.plugin) {
                found = true;
                break;
            }
        }
        anyPluginInstalled.store(found, std::memory_order_release);
    }

    void swapSlots(int first, int second) ROOM_REQUIRES(stateMutex)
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

    // JUCE's non-owning AudioBuffer allocates its channel pointer table at 32 channels.
    static constexpr int maxChannels = 31;
    roomaudio::AudioGate audioGate;
    mutable roomts::Mutex stateMutex;
    std::array<Slot, capacity> slots ROOM_GUARDED_BY(stateMutex);
    std::array<std::atomic<int>, capacity> latency {};
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    std::atomic<int> receiveChannels { 0 };
    std::atomic<double> rate { 0 };
    std::atomic<int> blockSize { 0 };
    std::atomic<bool> deviceActive { false };
    std::atomic<bool> anyPluginInstalled{false};
};
}
