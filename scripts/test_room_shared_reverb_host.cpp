// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#define ROOM_SHARED_REVERB_HOST_CORE_ONLY
#include "../Source/RoomSharedReverbHost.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{

struct FakeMidi
{
};

struct FakePlugin
{
    FakePlugin(std::string nameIn, std::string idIn, int latencyIn,
               std::atomic<int>* aliveCount = nullptr,
               std::atomic<int>* activeReprepareCount = nullptr)
        : name(std::move(nameIn)),
          identifier(std::move(idIn)),
          latency(latencyIn),
          alive(aliveCount),
          activeReprepare(activeReprepareCount)
    {
        if (alive)
            alive->fetch_add(1, std::memory_order_relaxed);
    }

    ~FakePlugin()
    {
        destroyed.store(true, std::memory_order_release);
        if (alive)
            alive->fetch_sub(1, std::memory_order_relaxed);
    }

    void releaseResources()
    {
        releasedCount.fetch_add(1, std::memory_order_relaxed);
        if (activeReprepare)
            activeReprepare->fetch_add(1, std::memory_order_acq_rel);
        if (sleepUs > 0)
            std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
        if (onRelease)
            onRelease();
    }

    void setRateAndBufferSizeDetails(double rate, int bs)
    {
        lastRate.store(rate, std::memory_order_relaxed);
        lastBlockSize.store(bs, std::memory_order_relaxed);
    }

    void prepareToPlay(double rate, int bs)
    {
        preparedCount.fetch_add(1, std::memory_order_relaxed);
        lastRate.store(rate, std::memory_order_relaxed);
        lastBlockSize.store(bs, std::memory_order_relaxed);
        if (sleepUs > 0)
            std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
        latency.store(preparedLatency.load(std::memory_order_relaxed), std::memory_order_relaxed);
        if (activeReprepare)
            activeReprepare->fetch_sub(1, std::memory_order_acq_rel);
    }

    void reset()
    {
        resetCount.fetch_add(1, std::memory_order_relaxed);
        if (sleepUs > 0)
            std::this_thread::sleep_for(std::chrono::microseconds(sleepUs));
    }

    int getLatencySamples() const noexcept
    {
        return latency.load(std::memory_order_relaxed);
    }

    std::string name;
    std::string identifier;
    std::atomic<int> latency { 0 };
    std::atomic<int> preparedLatency { 0 };
    std::atomic<int> releasedCount { 0 };
    std::atomic<int> preparedCount { 0 };
    std::atomic<int> resetCount { 0 };
    std::atomic<double> lastRate { 0.0 };
    std::atomic<int> lastBlockSize { 0 };
    std::atomic<bool> destroyed { false };
    int sleepUs = 0;
    std::function<void()> onRelease;
    std::atomic<int>* alive = nullptr;
    std::atomic<int>* activeReprepare = nullptr;
};

struct FakeExtractor
{
    using Core = roomsharedreverb::PluginHostCore<FakePlugin, std::string, FakeMidi, FakeExtractor>;
    static typename Core::Metadata extract(const FakePlugin& p)
    {
        return { p.name, p.identifier, p.getLatencySamples() };
    }
};

using Host = roomsharedreverb::PluginHostCore<FakePlugin, std::string, FakeMidi, FakeExtractor>;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void testBasicLifecycleAndMetadata()
{
    Host host;
    require(!host.hasPlugin(), "empty host reports no plugin");
    require(host.getName().empty(), "empty host name is empty");
    require(host.getIdentifier().empty(), "empty host id is empty");
    require(host.getLatencySamples() == 0, "empty host latency is 0");
    require(!host.reprepare(48000.0, 256), "reprepare on empty host returns false");
    host.resetIfPresent();

    auto p1 = std::make_unique<FakePlugin>("VerbA", "id-a", 16);
    p1->preparedLatency.store(32, std::memory_order_relaxed);
    auto* p1Raw = p1.get();
    auto prev = host.swapPlugin(std::move(p1), 256);
    require(!prev, "first swap returns null");
    require(host.hasPlugin(), "host reports plugin present");
    require(host.getName() == "VerbA", "host name matches");
    require(host.getIdentifier() == "id-a", "host id matches");
    require(host.getLatencySamples() == 16, "host latency matches");
    require(host.getForEditorOnMessageThread() == p1Raw, "editor pointer matches");

    require(host.reprepare(44100.0, 512), "reprepare succeeds with plugin");
    require(p1Raw->releasedCount.load() == 1, "reprepare calls releaseResources");
    require(p1Raw->preparedCount.load() == 1, "reprepare calls prepareToPlay");
    require(p1Raw->lastBlockSize.load() == 512, "reprepare updates block size");
    require(host.getLatencySamples() == 32, "reprepare updates latency");

    host.resetIfPresent();
    require(p1Raw->resetCount.load() == 1, "resetIfPresent calls reset");

    bool processed = false;
    int seenBlockSize = 0;
    require(host.tryProcessOnAudioThread([&](FakePlugin& p, int bs, FakeMidi&) {
        processed = (&p == p1Raw);
        seenBlockSize = bs;
    }), "audio thread processes installed plugin");
    require(processed && seenBlockSize == 512, "audio thread sees updated block size");

    auto cleared = host.swapPlugin(nullptr, 0);
    require(cleared.get() == p1Raw, "clear returns previous plugin");
    require(!host.hasPlugin(), "cleared host reports no plugin");
    require(host.getName().empty(), "cleared host name is empty");
    require(host.getIdentifier().empty(), "cleared host id is empty");
    require(host.getLatencySamples() == 0, "cleared host latency is 0");
    require(host.getForEditorOnMessageThread() == nullptr, "cleared editor pointer is null");
}

void testSwapAndReprepareSerialization()
{
    Host host;
    std::atomic<int> alive { 0 };
    std::atomic<int> activeReprepare { 0 };

    // Deterministic barrier test: swapPlugin MUST wait for an in-flight reprepare
    // to finish, so the replacement plugin is never lost or destroyed and metadata
    // always matches the live plugin pointer.
    std::atomic<bool> reprepareEntered { false };
    std::atomic<bool> allowReprepareExit { false };

    auto p1 = std::make_unique<FakePlugin>("Verb1", "id-1", 10, &alive, &activeReprepare);
    p1->preparedLatency.store(20, std::memory_order_relaxed);
    p1->onRelease = [&] {
        reprepareEntered.store(true, std::memory_order_release);
        while (!allowReprepareExit.load(std::memory_order_acquire))
            std::this_thread::yield();
    };
    auto* p1Raw = p1.get();
    (void)host.swapPlugin(std::move(p1), 128);

    std::atomic<bool> swapFinished { false };
    FakePlugin* returnedPrev = nullptr;
    auto p2 = std::make_unique<FakePlugin>("Verb2", "id-2", 48, &alive, &activeReprepare);
    auto* p2Raw = p2.get();

    std::thread reprepareThread([&] {
        require(host.reprepare(48000.0, 256), "reprepare reports plugin present");
    });

    while (!reprepareEntered.load(std::memory_order_acquire))
        std::this_thread::yield();

    std::thread swapThread([&] {
        auto prev = host.swapPlugin(std::move(p2), 512);
        returnedPrev = prev.get();
        swapFinished.store(true, std::memory_order_release);
    });

    // Give swapThread a chance to contend on controlMutex; it must stay blocked.
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    require(!swapFinished.load(std::memory_order_acquire),
            "swapPlugin serializes behind in-flight reprepare");

    allowReprepareExit.store(true, std::memory_order_release);
    reprepareThread.join();
    swapThread.join();

    require(swapFinished.load(std::memory_order_acquire), "swapPlugin completed");
    require(returnedPrev == p1Raw, "swapPlugin returned original p1 instead of losing it");
    require(host.getForEditorOnMessageThread() == p2Raw, "live plugin is p2");
    require(host.hasPlugin(), "host still has plugin");
    require(host.getName() == "Verb2", "metadata name matches p2");
    require(host.getIdentifier() == "id-2", "metadata id matches p2");
    require(host.getLatencySamples() == 48, "metadata latency matches p2");

    auto last = host.swapPlugin(nullptr, 0);
    require(last.get() == p2Raw, "final clear returns p2");
    last.reset();
    require(alive.load() == 0, "no plugin leaked");
}

void testConcurrentStress()
{
    Host host;
    std::atomic<int> alive { 0 };
    std::atomic<bool> stop { false };

    std::thread audioThread([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            host.tryProcessOnAudioThread([](FakePlugin& p, int bs, FakeMidi&) {
                require(bs > 0, "audio thread blockSize positive");
                (void)p.getLatencySamples();
            });
        }
    });

    std::thread reprepareThread([&] {
        int i = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            host.reprepare(48000.0, (i++ & 1) ? 256 : 512);
            host.resetIfPresent();
        }
    });

    for (int i = 0; i < 400; ++i) {
        const std::string tag = std::to_string(i);
        auto replacement = std::make_unique<FakePlugin>("Verb" + tag, "id-" + tag, i, &alive);
        replacement->preparedLatency.store(i, std::memory_order_relaxed);
        replacement->sleepUs = 20;
        auto prev = host.swapPlugin(std::move(replacement), 256);
        prev.reset();

        require(host.hasPlugin(), "host always has plugin after non-null swap");
        require(host.getName() == "Verb" + tag, "name matches just-installed plugin");
        require(host.getIdentifier() == "id-" + tag, "id matches just-installed plugin");
        require(host.getLatencySamples() == i, "latency matches just-installed plugin");
        auto* live = host.getForEditorOnMessageThread();
        require(live != nullptr && live->identifier == "id-" + tag,
                "editor pointer matches metadata after swap");
    }

    stop.store(true, std::memory_order_relaxed);
    reprepareThread.join();
    audioThread.join();

    auto prev = host.swapPlugin(nullptr, 0);
    prev.reset();
    require(alive.load() == 0, "all plugins destroyed cleanly after stress test");
}

} // namespace

int main()
{
    testBasicLifecycleAndMetadata();
    testSwapAndReprepareSerialization();
    testConcurrentStress();
    std::cout << "RoomSharedReverbHost tests passed\n";
    return 0;
}
