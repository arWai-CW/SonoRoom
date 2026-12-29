// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include "RoomAudioGate.h"
#include <atomic>
#include <cstddef>
#include <vector>

namespace roomaudio
{

// Double-buffered lock-free peer pointer roster for real-time audio callbacks.
// - Audio thread calls withPeers(): single AudioGate try-enter CAS + acquire load,
//   zero mutex/RWLock blocking, zero allocations.
// - Control thread calls publish()/publishFrom(): populates the inactive buffer under
//   the control writer lock, then enters AudioGate::ScopedControlSwap ONLY for the
//   single-instruction activeIndex store. When publish() returns, every audio callback
//   that could have observed the previous snapshot has exited, so removed PeerT objects
//   may be destroyed immediately without use-after-free.
// - Control thread may also call withControlSwap() for O(1) in-place pointer swaps
//   (e.g., replacing a peer's AOO sink/source or sharedReverbSource) while guaranteeing
//   no audio callback is concurrently executing inside withPeers().
template <typename PeerT>
class PeerRoster
{
public:
    void publish(const std::vector<PeerT*>& nextPeers) { publishFrom(nextPeers); }

    template <typename Container>
    void publishFrom(const Container& container)
    {
        auto writerLock = gate.lockControl();
        const int currentIdx = activeIndex.load(std::memory_order_relaxed);
        const int nextIdx = 1 - currentIdx;

        auto& next = snapshots[nextIdx];
        next.clear();
        next.reserve(static_cast<size_t>(container.size()));
        for (auto* peer : container)
            next.push_back(peer);

        {
            AudioGate::ScopedControlSwap swap(gate);
            activeIndex.store(nextIdx, std::memory_order_release);
        }

        // Drop stale pointers from the retired buffer after all readers have moved on.
        snapshots[currentIdx].clear();
    }

    void clear()
    {
        static const std::vector<PeerT*> empty;
        publish(empty);
    }

    template <typename Fn>
    void withControlSwap(Fn&& fn)
    {
        AudioGate::ScopedControlSwap swap(gate);
        fn();
    }

    template <typename Fn>
    bool withPeers(Fn&& fn) const noexcept
    {
        AudioGate::ScopedAudioTryEnter enter(gate);
        if (!enter.isEntered())
            return false;

        const auto& peers = snapshots[activeIndex.load(std::memory_order_acquire)];
        fn(peers);
        return true;
    }

    size_t activeCount() const
    {
        auto writerLock = gate.lockControl();
        return snapshots[activeIndex.load(std::memory_order_relaxed)].size();
    }

private:
    mutable AudioGate gate;
    std::vector<PeerT*> snapshots[2];
    std::atomic<int> activeIndex { 0 };
};

} // namespace roomaudio
