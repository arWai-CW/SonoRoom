#include "../Source/RoomPersistentState.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

using namespace roompersistentstate;

static void testDirtyTrackerLayers()
{
    DirtyTracker tracker;
    assert(!tracker.isDirty());
    assert(!tracker.hasPluginsDirty());
    assert(tracker.peek() == DirtyLayer::None);
    assert(tracker.revision() == 0);

    // Lightweight parameter change marks only Params, not Plugins.
    const auto rev1 = tracker.mark(DirtyLayer::Params);
    assert(rev1 == 1);
    assert(tracker.isDirty());
    assert(hasLayer(tracker.peek(), DirtyLayer::Params));
    assert(!tracker.hasPluginsDirty());

    // Consuming Params leaves tracker clean.
    const auto consumed1 = tracker.consume(DirtyLayer::Params);
    assert(consumed1 == DirtyLayer::Params);
    assert(!tracker.isDirty());
    assert(!tracker.hasPluginsDirty());

    // Plugin change marks Plugins layer.
    const auto rev2 = tracker.mark(DirtyLayer::Plugins);
    assert(rev2 == 2);
    assert(tracker.isDirty());
    assert(tracker.hasPluginsDirty());
    assert(!hasLayer(tracker.peek(), DirtyLayer::Params));

    // Consuming only Params preserves Plugins bit.
    const auto consumedParamsOnly = tracker.consume(DirtyLayer::Params);
    assert(consumedParamsOnly == DirtyLayer::None);
    assert(tracker.hasPluginsDirty());

    // Marking Params while Plugins is dirty yields All.
    tracker.mark(DirtyLayer::Params);
    assert(tracker.peek() == DirtyLayer::All);

    // Consuming All returns All and clears everything.
    const auto consumedAll = tracker.consume(DirtyLayer::All);
    assert(consumedAll == DirtyLayer::All);
    assert(!tracker.isDirty());
    assert(!tracker.hasPluginsDirty());
}

static void testCoalescingAsyncWriter()
{
    std::mutex gateMutex;
    std::condition_variable gateCv;
    bool allowFirstWrite = false;
    bool firstWriteStarted = false;

    std::mutex logMutex;
    std::vector<int> writtenValues;
    std::vector<std::uint64_t> writtenRevisions;

    CoalescingAsyncWriter<int> writer([&](int&& value, std::uint64_t rev) {
        if (value == 1) {
            std::unique_lock<std::mutex> lock(gateMutex);
            firstWriteStarted = true;
            gateCv.notify_all();
            gateCv.wait(lock, [&] { return allowFirstWrite; });
        }
        std::lock_guard<std::mutex> lock(logMutex);
        writtenValues.push_back(value);
        writtenRevisions.push_back(rev);
    });

    // Submit value 1 and wait until the worker picks it up and blocks on the gate.
    const auto r1 = writer.submit(1);
    assert(r1 == 1);
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        gateCv.wait(lock, [&] { return firstWriteStarted; });
    }

    // Rapidly submit values 2..20 while write 1 is in flight; 2..19 must coalesce into 20.
    std::uint64_t lastRev = 0;
    for (int v = 2; v <= 20; ++v)
        lastRev = writer.submit(v);
    assert(lastRev == 20);

    // Release gate and wait until idle.
    {
        std::lock_guard<std::mutex> lock(gateMutex);
        allowFirstWrite = true;
    }
    gateCv.notify_all();
    writer.waitUntilIdle();

    assert(writer.getSubmittedCount() == 20);
    assert(writer.getExecutedCount() == 2);
    assert(writer.getCoalescedCount() == 18);
    assert(writer.getCompletedRevision() == 20);
    {
        std::lock_guard<std::mutex> lock(logMutex);
        assert(writtenValues.size() == 2);
        assert(writtenValues[0] == 1);
        assert(writtenValues[1] == 20);
        assert(writtenRevisions[0] == 1);
        assert(writtenRevisions[1] == 20);
    }

    writer.shutdown();
    // Submitting after shutdown is a safe no-op.
    assert(writer.submit(99) == 20);
}

static void testDiscardPendingAndWait()
{
    std::mutex gateMutex;
    std::condition_variable gateCv;
    bool firstStarted = false;
    bool releaseFirst = false;

    std::atomic<int> lastWritten{0};
    CoalescingAsyncWriter<int> writer([&](int&& value, std::uint64_t) {
        if (value == 100) {
            std::unique_lock<std::mutex> lock(gateMutex);
            firstStarted = true;
            gateCv.notify_all();
            gateCv.wait(lock, [&] { return releaseFirst; });
        }
        lastWritten.store(value, std::memory_order_release);
    });

    writer.submit(100);
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        gateCv.wait(lock, [&] { return firstStarted; });
    }
    // Queue a stale pending write that should be discarded before synchronous overwrite.
    writer.submit(200);

    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            releaseFirst = true;
        }
        gateCv.notify_all();
    });

    writer.discardPendingAndWait();
    releaser.join();

    // Only 100 executed; 200 was discarded.
    assert(lastWritten.load(std::memory_order_acquire) == 100);
    assert(writer.getExecutedCount() == 1);
    assert(writer.getCoalescedCount() == 1);
}

int main()
{
    testDirtyTrackerLayers();
    testCoalescingAsyncWriter();
    testDiscardPendingAndWait();
    std::cout << "test_room_persistent_state: all checks passed.\n";
    return 0;
}
