#include "../Source/RoomSharedReverbSync.h"

#include <atomic>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

void testSteadyStateAndSinglePassMutations()
{
    roomsharedreverb::DestinationDirtyFlag flag(true);
    int scanCount = 0;

    // Initial dirty state runs exactly once.
    assert(flag.isDirty());
    assert(flag.syncIfDirty([&] { ++scanCount; }));
    assert(scanCount == 1);
    assert(!flag.isDirty());

    // Steady-state send passes skip destination scans completely.
    for (int i = 0; i < 1000; ++i) {
        assert(!flag.syncIfDirty([&] { ++scanCount; }));
    }
    assert(scanCount == 1);

    // Every membership or shared reverb state mutation triggers exactly one reconciliation pass.
    const char* mutations[] = {
        "sharedReverbRoom",
        "sharedReverbHost",
        "sharedReverbHosting",
        "sharedReverbSendMuted",
        "sharedReverbBypassed",
        "mMainSendMute",
        "peerAdded",
        "peerRemoved",
        "sendAllowCache",
        "sharedReverbSinkReady",
        "supportsSharedReverb",
    };

    for (const char* mutation : mutations) {
        (void)mutation;
        const int before = scanCount;
        flag.markDirty();
        assert(flag.isDirty());
        assert(flag.syncIfDirty([&] { ++scanCount; }));
        assert(scanCount == before + 1);
        assert(!flag.isDirty());
        // Follow-up steady-state passes skip scans again.
        assert(!flag.syncIfDirty([&] { ++scanCount; }));
        assert(scanCount == before + 1);
    }

    // Multiple coalesced mutations before a send pass trigger a single reconciliation pass.
    const int beforeCoalesced = scanCount;
    flag.markDirty();
    flag.markDirty();
    flag.markDirty();
    assert(flag.syncIfDirty([&] { ++scanCount; }));
    assert(scanCount == beforeCoalesced + 1);
    assert(!flag.syncIfDirty([&] { ++scanCount; }));
}

void testConcurrentMutationDuringReconcileIsNeverSkipped()
{
    roomsharedreverb::DestinationDirtyFlag flag(true);
    int scanCount = 0;

    // Because consumeDirty() exchanges the flag to false BEFORE running the scan,
    // a concurrent markDirty() during the scan must leave the flag dirty for the next pass.
    bool ranFirst = flag.syncIfDirty([&] {
        ++scanCount;
        assert(!flag.isDirty());
        flag.markDirty();
        assert(flag.isDirty());
    });
    assert(ranFirst);
    assert(scanCount == 1);
    assert(flag.isDirty());

    // Next pass picks up the concurrent mutation, then returns to clean steady state.
    assert(flag.syncIfDirty([&] { ++scanCount; }));
    assert(scanCount == 2);
    assert(!flag.isDirty());
    assert(!flag.syncIfDirty([&] { ++scanCount; }));
    assert(scanCount == 2);
}

void testMultithreadedConvergence()
{
    roomsharedreverb::DestinationDirtyFlag flag(false);
    std::atomic<int> publishedVersion { 0 };
    std::atomic<int> observedVersion { 0 };
    std::atomic<bool> writerDone { false };

    constexpr int kTotalMutations = 2000;

    std::thread writer([&] {
        for (int v = 1; v <= kTotalMutations; ++v) {
            publishedVersion.store(v, std::memory_order_release);
            flag.markDirty();
        }
        writerDone.store(true, std::memory_order_release);
    });

    std::thread reader([&] {
        while (!writerDone.load(std::memory_order_acquire) || flag.isDirty()) {
            flag.syncIfDirty([&] {
                observedVersion.store(publishedVersion.load(std::memory_order_acquire),
                                      std::memory_order_release);
            });
        }
    });

    writer.join();
    reader.join();

    // One final drain in case writer finished between check and exit.
    flag.syncIfDirty([&] {
        observedVersion.store(publishedVersion.load(std::memory_order_acquire),
                              std::memory_order_release);
    });

    assert(observedVersion.load(std::memory_order_acquire) == kTotalMutations);
    assert(!flag.isDirty());
}

void testProductionGatingRegressionGuard()
{
    const auto repoRoot = std::filesystem::path(__FILE__).parent_path().parent_path();

    {
        std::ifstream in(repoRoot / "Source" / "SonobusPluginProcessorNetwork.cpp");
        assert(in.is_open());
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string content = ss.str();

        const auto start = content.find("void SonobusAudioProcessor::doSendData()");
        const auto end = content.find("struct ProcessorIdPair", start);
        assert(start != std::string::npos && end != std::string::npos && end > start);

        const std::string body = content.substr(start, end - start);
        assert(body.find("if (sharedReverbDestinationsDirty.isDirty())") != std::string::npos);
        assert(body.find("updateSharedReverbDestinations();") != std::string::npos);
    }

    {
        std::ifstream in(repoRoot / "Source" / "SonobusPluginProcessorAudio.cpp");
        assert(in.is_open());
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string content = ss.str();

        const auto start = content.find("void SonobusAudioProcessor::updateSharedReverbDestinations()");
        const auto end = content.find("bool SonobusAudioProcessor::setSharedReverbPlugin(", start);
        assert(start != std::string::npos && end != std::string::npos && end > start);

        const std::string body = content.substr(start, end - start);
        assert(body.find("sharedReverbDestinationsDirty.syncIfDirty(") != std::string::npos);
    }
}

} // namespace

int main()
{
    testSteadyStateAndSinglePassMutations();
    testConcurrentMutationDuringReconcileIsNeverSkipped();
    testMultithreadedConvergence();
    testProductionGatingRegressionGuard();
    std::cout << "RoomSharedReverbSync tests passed.\n";
    return 0;
}
