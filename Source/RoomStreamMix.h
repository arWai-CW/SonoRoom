#pragma once

#include <atomic>

namespace roomstream
{
// Lock contract: strictly lock-free and RT-safe (no mutexes, no allocations).
// Intended for a single audio callback thread handing off a frame count within
// the same processBlock() cycle (publish -> take). Atomic relaxed operations
// prevent torn reads/writes if reset() is invoked concurrently from teardown,
// without imposing ordering guarantees across arbitrary external buffers.
class FreshMix
{
public:
    void reset() noexcept { frames.store(0, std::memory_order_relaxed); }
    void publish(int count) noexcept { frames.store(count, std::memory_order_relaxed); }
    bool take(int count) noexcept
    {
        const int published = frames.exchange(0, std::memory_order_relaxed);
        return count > 0 && published == count;
    }

private:
    static_assert(std::atomic<int>::is_always_lock_free, "FreshMix requires lock-free int atomics for RT audio safety");
    std::atomic<int> frames { 0 };
};

// Pure ordering helper; callers hold whatever audio-thread context owns the buffers.
template <typename Capture, typename Monitor>
void captureWithMonitor(bool useSentCopy, Capture&& capture, Monitor&& monitor)
{
    if (useSentCopy)
        capture();
    monitor();
    if (!useSentCopy)
        capture();
}

// Pure routing helper; callers hold whatever audio-thread context owns the buffers.
template <typename AddStream, typename AddMonitor>
void routeSelf(bool muted, bool audition, AddStream&& addStream, AddMonitor&& addMonitor)
{
    if (!muted) {
        addStream();
        if (audition)
            addMonitor();
    }
}

// Pure, header-only, RT-safe dual-layer consumer demand gating for SelfStream & StreamMix.
struct StreamDemandInputs {
    bool streamMixBufferFits = false;
    bool selfStreamBufferFits = false;
    bool externalConsumerActive = false;
    bool masterTargetIsStreamMix = false;
    bool monitorStreamMixEnabled = false;
    bool micTestLoopback = false;
    bool selfStreamMuted = false;
    bool selfStreamAudition = false;
    bool sharedAux2WantsSelf = false;
};

struct StreamDemand {
    bool needStreamMix = false;
    bool needSelfStream = false;
};

constexpr StreamDemand evaluateStreamDemand(const StreamDemandInputs& in) noexcept
{
    const bool monitorStream = in.masterTargetIsStreamMix && in.monitorStreamMixEnabled && !in.micTestLoopback;
    const bool needStreamMix = in.streamMixBufferFits && (in.externalConsumerActive || monitorStream);
    const bool selfForStream = needStreamMix && !in.selfStreamMuted;
    const bool selfForAudition = !in.selfStreamMuted && in.selfStreamAudition && !in.micTestLoopback;
    const bool needSelfStream = in.selfStreamBufferFits && (selfForStream || selfForAudition || in.sharedAux2WantsSelf);
    return {needStreamMix, needSelfStream};
}

struct StreamDemandTransitions {
    bool selfStreamWokeUp = false;
    bool streamMixWokeUp = false;
};

class StreamDemandTracker
{
public:
    void reset() noexcept
    {
        prevNeedStreamMix_ = false;
        prevNeedSelfStream_ = false;
    }

    StreamDemandTransitions update(const StreamDemand& current) noexcept
    {
        const StreamDemandTransitions transitions{
            !prevNeedSelfStream_ && current.needSelfStream,
            !prevNeedStreamMix_ && current.needStreamMix,
        };
        prevNeedSelfStream_ = current.needSelfStream;
        prevNeedStreamMix_ = current.needStreamMix;
        return transitions;
    }

    bool wasStreamMixActive() const noexcept { return prevNeedStreamMix_; }
    bool wasSelfStreamActive() const noexcept { return prevNeedSelfStream_; }

private:
    bool prevNeedStreamMix_ = false;
    bool prevNeedSelfStream_ = false;
};
}
