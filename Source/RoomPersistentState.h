// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace roompersistentstate
{

// Layered dirty bitmask distinguishing lightweight mixer/room parameter edits
// from plugin chain or plugin internal state mutations.
enum class DirtyLayer : std::uint32_t { None = 0u, Params = 1u << 0, Plugins = 1u << 1, All = Params | Plugins };

constexpr DirtyLayer operator|(DirtyLayer a, DirtyLayer b) noexcept
{
    return static_cast<DirtyLayer>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

constexpr DirtyLayer operator&(DirtyLayer a, DirtyLayer b) noexcept
{
    return static_cast<DirtyLayer>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}

constexpr bool hasLayer(DirtyLayer mask, DirtyLayer flag) noexcept
{
    return (static_cast<std::uint32_t>(mask) & static_cast<std::uint32_t>(flag)) != 0u;
}

// Thread-safe layered dirty tracker with monotonic revision counter.
class DirtyTracker
{
public:
    std::uint64_t mark(DirtyLayer layer) noexcept
    {
        const auto bits = static_cast<std::uint32_t>(layer);
        if (bits != 0u)
            dirtyMask.fetch_or(bits, std::memory_order_release);
        return revisionCounter.fetch_add(1, std::memory_order_acq_rel) + 1;
    }

    DirtyLayer peek() const noexcept { return static_cast<DirtyLayer>(dirtyMask.load(std::memory_order_acquire)); }

    bool isDirty() const noexcept { return dirtyMask.load(std::memory_order_acquire) != 0u; }

    bool hasPluginsDirty() const noexcept { return hasLayer(peek(), DirtyLayer::Plugins); }

    DirtyLayer consume(DirtyLayer mask = DirtyLayer::All) noexcept
    {
        const auto bits = static_cast<std::uint32_t>(mask);
        const auto previous = dirtyMask.fetch_and(~bits, std::memory_order_acq_rel);
        return static_cast<DirtyLayer>(previous & bits);
    }

    void clear(DirtyLayer mask = DirtyLayer::All) noexcept
    {
        dirtyMask.fetch_and(~static_cast<std::uint32_t>(mask), std::memory_order_acq_rel);
    }

    std::uint64_t revision() const noexcept { return revisionCounter.load(std::memory_order_acquire); }

private:
    std::atomic<std::uint32_t> dirtyMask{0u};
    std::atomic<std::uint64_t> revisionCounter{0u};
};

// Single background worker thread that coalesces rapid state save requests so
// only the latest revision is serialized and flushed to disk.
template <typename Payload> class CoalescingAsyncWriter
{
public:
    using WriteCallback = std::function<void(Payload&&, std::uint64_t)>;

    explicit CoalescingAsyncWriter(WriteCallback callback) : writeCallback(std::move(callback))
    {
        worker = std::thread([this] { runLoop(); });
    }

    ~CoalescingAsyncWriter() { shutdown(); }

    CoalescingAsyncWriter(const CoalescingAsyncWriter&) = delete;
    CoalescingAsyncWriter& operator=(const CoalescingAsyncWriter&) = delete;

    std::uint64_t submit(Payload payload)
    {
        std::uint64_t rev = 0;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopRequested)
                return latestSubmittedRevision;
            rev = ++latestSubmittedRevision;
            ++submittedCount;
            if (pendingPayload.has_value())
                ++coalescedCount;
            pendingPayload.emplace(std::move(payload));
            pendingRevision = rev;
        }
        workCv.notify_one();
        return rev;
    }

    void waitUntilIdle()
    {
        std::unique_lock<std::mutex> lock(mutex);
        idleCv.wait(lock, [this] { return !pendingPayload.has_value() && !inFlight; });
    }

    // Drops any unstarted stale pending payload and waits for any currently
    // executing write to finish (used before a forced synchronous full save or reset).
    void discardPendingAndWait()
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (pendingPayload.has_value()) {
            pendingPayload.reset();
            ++coalescedCount;
        }
        idleCv.wait(lock, [this] { return !pendingPayload.has_value() && !inFlight; });
    }

    void shutdown()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopRequested)
                return;
            stopRequested = true;
        }
        workCv.notify_all();
        if (worker.joinable())
            worker.join();
    }

    std::uint64_t getSubmittedCount() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return submittedCount;
    }

    std::uint64_t getExecutedCount() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return executedCount;
    }

    std::uint64_t getCoalescedCount() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return coalescedCount;
    }

    std::uint64_t getCompletedRevision() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return completedRevision;
    }

private:
    void runLoop()
    {
        for (;;) {
            std::optional<Payload> payload;
            std::uint64_t revision = 0;
            {
                std::unique_lock<std::mutex> lock(mutex);
                workCv.wait(lock, [this] { return stopRequested || pendingPayload.has_value(); });
                if (!pendingPayload.has_value()) {
                    if (stopRequested)
                        break;
                    continue;
                }
                payload = std::move(pendingPayload);
                pendingPayload.reset();
                revision = pendingRevision;
                inFlight = true;
            }

            if (writeCallback && payload.has_value())
                writeCallback(std::move(*payload), revision);

            {
                std::lock_guard<std::mutex> lock(mutex);
                ++executedCount;
                completedRevision = revision;
                inFlight = false;
            }
            idleCv.notify_all();
        }
    }

    WriteCallback writeCallback;
    mutable std::mutex mutex;
    std::condition_variable workCv;
    std::condition_variable idleCv;
    std::optional<Payload> pendingPayload;
    std::uint64_t pendingRevision = 0;
    std::uint64_t latestSubmittedRevision = 0;
    std::uint64_t completedRevision = 0;
    std::uint64_t submittedCount = 0;
    std::uint64_t executedCount = 0;
    std::uint64_t coalescedCount = 0;
    bool inFlight = false;
    bool stopRequested = false;
    std::thread worker;
};

} // namespace roompersistentstate
