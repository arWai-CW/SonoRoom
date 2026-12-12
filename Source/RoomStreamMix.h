#pragma once

#include <atomic>

namespace roomstream
{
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
    std::atomic<int> frames { 0 };
};

template <typename Capture, typename Monitor>
void captureWithMonitor(bool useSentCopy, Capture&& capture, Monitor&& monitor)
{
    if (useSentCopy)
        capture();
    monitor();
    if (!useSentCopy)
        capture();
}

template <typename AddStream, typename AddMonitor>
void routeSelf(bool muted, bool audition, AddStream&& addStream, AddMonitor&& addMonitor)
{
    if (!muted) {
        addStream();
        if (audition)
            addMonitor();
    }
}
}
