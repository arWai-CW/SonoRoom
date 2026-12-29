#pragma once

#include <atomic>

namespace roomsharedreverb
{

class DestinationDirtyFlag
{
public:
    explicit DestinationDirtyFlag(bool initiallyDirty = true) noexcept
        : dirty(initiallyDirty)
    {}

    void markDirty() noexcept
    {
        dirty.store(true, std::memory_order_release);
    }

    bool isDirty() const noexcept
    {
        return dirty.load(std::memory_order_acquire);
    }

    bool consumeDirty() noexcept
    {
        if (!dirty.load(std::memory_order_acquire))
            return false;
        return dirty.exchange(false, std::memory_order_acq_rel);
    }

    template <typename Fn>
    bool syncIfDirty(Fn&& reconcile)
    {
        if (!consumeDirty())
            return false;
        reconcile();
        return true;
    }

private:
    std::atomic<bool> dirty { true };
};

} // namespace roomsharedreverb
