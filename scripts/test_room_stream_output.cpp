// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2026 SonoRoom contributors
//
// Regression and concurrency tests for roomstream::Output cached async OBS plugin status
// and roomstream::Controls UI updates.

#include "../Source/RoomStreamOutput.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace
{
namespace fs = std::filesystem;
namespace obs = roomstream::obs;

int g_failures = 0;

bool check(bool condition, const char* label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        ++g_failures;
        return false;
    }
    std::cout << "PASS: " << label << '\n';
    return true;
}

class FakeAudioIODevice final : public juce::AudioIODevice
{
public:
    FakeAudioIODevice(double rate = 48000.0, int bufferSize = 256)
        : juce::AudioIODevice("FakeDevice", "FakeType"), sampleRate(rate), blockSize(bufferSize)
    {
    }

    juce::StringArray getOutputChannelNames() override { return {"L", "R"}; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return {sampleRate}; }
    juce::Array<int> getAvailableBufferSizes() override { return {blockSize}; }
    int getDefaultBufferSize() override { return blockSize; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start(juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return blockSize; }
    double getCurrentSampleRate() override { return sampleRate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override
    {
        juce::BigInteger ch;
        ch.setRange(0, 2, true);
        return ch;
    }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    double sampleRate;
    int blockSize;
};

juce::Button* findObsActionButton(roomstream::Controls& controls)
{
    for (int i = 0; i < controls.getNumChildComponents(); ++i) {
        if (auto* btn = dynamic_cast<roomstyle::RoomButton*>(controls.getChildComponent(i))) {
            const auto text = btn->getButtonText();
            if (text == TRANS("Install") || text == TRANS("Update") || text == TRANS("Uninstall"))
                return btn;
        }
    }
    return nullptr;
}

bool writeText(const fs::path& path, const std::string& content)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
        return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    return out.good();
}

struct TempDir {
    fs::path path;

    TempDir()
    {
        std::error_code ec;
        const auto unique =
            std::to_string(static_cast<long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
        path = fs::temp_directory_path(ec) / ("sonoroom-stream-output-test-" + unique);
        if (!ec)
            fs::create_directories(path, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto mainThreadId = std::this_thread::get_id();
    juce::AudioDeviceManager deviceManager;
    FakeAudioIODevice fakeSourceDevice(48000.0, 256);

    // 1. Steady-state zero-polling regression test (UI thread calls = 0)
    {
        std::atomic<int> inspectCount{0};
        std::atomic<int> uiThreadInspectCount{0};
        std::atomic<int> stateValue{static_cast<int>(obs::InstallState::installed)};

        roomstream::Output output([&] {
            ++inspectCount;
            if (std::this_thread::get_id() == mainThreadId)
                ++uiThreadInspectCount;
            obs::InstallStatus st;
            st.state = static_cast<obs::InstallState>(stateValue.load(std::memory_order_acquire));
            return st;
        });

        output.sourceStarted(&fakeSourceDevice);
        output.select(roomstream::Output::obsDirectDestination(), nullptr);
        check(output.waitForObsPluginStatusIdle(), "steady-state: initial select refresh completes");
        check(inspectCount.load() == 1, "steady-state: select(OBS Direct) triggers 1 background inspect");
        check(uiThreadInspectCount.load() == 0, "steady-state: inspect runs off the UI thread");

        for (int i = 0; i < 100; ++i) {
            output.service(deviceManager);
            const auto st = output.obsPluginStatus();
            (void)st;
        }

        check(inspectCount.load() == 1,
              "steady-state: 100x Output::service() + obsPluginStatus() triggers 0 extra inspects");
        check(uiThreadInspectCount.load() == 0, "steady-state: UI thread inspect count remains 0");
        check(output.status() == TRANS("Ready: add SonoRoom Audio in OBS."),
              "steady-state: installed state reports Ready message");

        // Verify status message mapping for each InstallState after explicit refresh.
        stateValue.store(static_cast<int>(obs::InstallState::notInstalled), std::memory_order_release);
        output.requestObsPluginStatusRefresh();
        check(output.waitForObsPluginStatusIdle(), "steady-state: notInstalled refresh completes");
        output.service(deviceManager);
        check(output.status() == TRANS("Plugin not installed. Click Install."),
              "steady-state: notInstalled state reports Install prompt");

        stateValue.store(static_cast<int>(obs::InstallState::updateAvailable), std::memory_order_release);
        output.requestObsPluginStatusRefresh();
        check(output.waitForObsPluginStatusIdle(), "steady-state: updateAvailable refresh completes");
        output.service(deviceManager);
        check(output.status() == TRANS("Plugin update available."),
              "steady-state: updateAvailable state reports Update prompt");

        stateValue.store(static_cast<int>(obs::InstallState::payloadMissing), std::memory_order_release);
        output.requestObsPluginStatusRefresh();
        check(output.waitForObsPluginStatusIdle(), "steady-state: payloadMissing refresh completes");
        output.service(deviceManager);
        check(output.status() == TRANS("OBS plugin not bundled."),
              "steady-state: payloadMissing state reports missing payload");
        check(inspectCount.load() == 4, "steady-state: total inspect count equals 4 explicit refreshes");
        check(uiThreadInspectCount.load() == 0, "steady-state: all 4 refreshes ran off UI thread");
    }

    // 2. Non-blocking reads and safe default before first background inspection finishes
    {
        std::mutex gateMutex;
        std::condition_variable gateCv;
        bool entered = false;
        bool release = false;

        roomstream::Output output([&] {
            {
                std::lock_guard<std::mutex> lock(gateMutex);
                entered = true;
            }
            gateCv.notify_all();

            std::unique_lock<std::mutex> lock(gateMutex);
            gateCv.wait(lock, [&] { return release; });

            obs::InstallStatus st;
            st.state = obs::InstallState::payloadMissing;
            return st;
        });

        output.sourceStarted(&fakeSourceDevice);
        output.select(roomstream::Output::obsDirectDestination(), nullptr);

        {
            std::unique_lock<std::mutex> lock(gateMutex);
            const bool didEnter = gateCv.wait_for(lock, std::chrono::milliseconds(2000), [&] { return entered; });
            check(didEnter, "non-blocking: background inspector entered in-flight");
        }

        // While worker is blocked inside inspect, UI thread reads must not block or report payloadMissing.
        const auto snapshot = output.obsPluginStatusSnapshot();
        check(!snapshot.initialized, "non-blocking: snapshot.initialized is false before first completion");
        check(snapshot.generation == 0, "non-blocking: generation is 0 before first completion");
        check(snapshot.status.state != obs::InstallState::payloadMissing,
              "non-blocking: default status does not misreport payloadMissing");
        output.service(deviceManager);
        check(output.status() == TRANS("Ready: add SonoRoom Audio in OBS."),
              "non-blocking: service() returns neutral Ready message before first completion");

        {
            std::lock_guard<std::mutex> lock(gateMutex);
            release = true;
        }
        gateCv.notify_all();

        check(output.waitForObsPluginStatusIdle(), "non-blocking: first inspection finishes after gate release");
        const auto afterSnapshot = output.obsPluginStatusSnapshot();
        check(afterSnapshot.initialized, "non-blocking: snapshot.initialized becomes true");
        check(afterSnapshot.generation == 1, "non-blocking: generation increments to 1");
        check(afterSnapshot.status.state == obs::InstallState::payloadMissing,
              "non-blocking: cached state updated to payloadMissing after completion");
        output.service(deviceManager);
        check(output.status() == TRANS("OBS plugin not bundled."),
              "non-blocking: service() reflects updated cached status");
    }

    // 3. Coalescing burst refresh requests while an inspection is in-flight
    {
        std::mutex gateMutex;
        std::condition_variable gateCv;
        bool firstEntered = false;
        bool releaseFirst = false;
        std::atomic<int> inspectCount{0};

        roomstream::Output output([&] {
            const int callNum = ++inspectCount;
            if (callNum == 1) {
                {
                    std::lock_guard<std::mutex> lock(gateMutex);
                    firstEntered = true;
                }
                gateCv.notify_all();

                std::unique_lock<std::mutex> lock(gateMutex);
                gateCv.wait(lock, [&] { return releaseFirst; });
            }
            obs::InstallStatus st;
            st.state = obs::InstallState::installed;
            return st;
        });

        output.requestObsPluginStatusRefresh();
        {
            std::unique_lock<std::mutex> lock(gateMutex);
            const bool didEnter = gateCv.wait_for(lock, std::chrono::milliseconds(2000), [&] { return firstEntered; });
            check(didEnter, "coalescing: first inspection started in-flight");
        }

        for (int i = 0; i < 20; ++i)
            output.requestObsPluginStatusRefresh();

        {
            std::lock_guard<std::mutex> lock(gateMutex);
            releaseFirst = true;
        }
        gateCv.notify_all();

        check(output.waitForObsPluginStatusIdle(), "coalescing: worker settles after burst");
        check(inspectCount.load() == 2,
              "coalescing: 20 duplicate requests during in-flight inspect coalesce into 1 follow-up (total 2)");
    }

    // 4. Explicit lifecycle triggers: restore(), select(), retry(), installObsPluginTo()
    {
        std::atomic<int> inspectCount{0};
        TempDir temp;
        const fs::path payloadDir = temp.path / "obs-plugin";
        const fs::path targetDir = temp.path / "target" / "sonoroom-obs-source";
        writeText(payloadDir / "sonoroom-obs-source.so", "dummy-plugin-binary");

        roomstream::Output output([&] {
            ++inspectCount;
            return obs::inspect(payloadDir, targetDir);
        });

        juce::PropertySet nonObsProps;
        nonObsProps.setValue("streamOutputType", "ALSA");
        nonObsProps.setValue("streamOutputDevice", "Dummy");
        nonObsProps.setValue("streamOutputDeviceId", "dummy");
        output.restore(nonObsProps);
        check(output.waitForObsPluginStatusIdle(), "lifecycle: restore(non-OBS) settles");
        check(inspectCount.load() == 0, "lifecycle: restore(non-OBS) triggers 0 inspects");

        juce::PropertySet obsProps;
        obsProps.setValue("streamOutputType", roomstream::Output::kObsDirectType);
        obsProps.setValue("streamOutputDevice", "OBS Direct");
        obsProps.setValue("streamOutputDeviceId", "obs-direct");
        output.restore(obsProps);
        check(output.waitForObsPluginStatusIdle(), "lifecycle: restore(OBS Direct) settles");
        check(inspectCount.load() == 1, "lifecycle: restore(OBS Direct) triggers 1 inspect");
        check(output.obsPluginStatus().state == obs::InstallState::notInstalled,
              "lifecycle: initial inspect detects notInstalled");

        output.retry();
        check(output.waitForObsPluginStatusIdle(), "lifecycle: retry(OBS Direct) settles");
        check(inspectCount.load() == 2, "lifecycle: retry(OBS Direct) triggers 1 inspect");

        const auto installRes = output.installObsPluginTo(targetDir);
        check(installRes.ok, "lifecycle: installObsPluginTo() succeeds");
        check(output.waitForObsPluginStatusIdle(), "lifecycle: post-install refresh settles");
        // installObsPluginTo calls inspectObsPluginNow() once (to resolve payloadPath) + 1 async refresh.
        check(inspectCount.load() == 4, "lifecycle: installObsPluginTo() resolves payload and refreshes cache");
        check(output.obsPluginStatus().state == obs::InstallState::installed,
              "lifecycle: post-install cached state updates to installed");
    }

    // 5. Controls construction trigger, steady-state timer zero-polling, and UI button state updates
    {
        std::atomic<int> inspectCount{0};
        std::atomic<int> uiThreadInspectCount{0};
        std::atomic<int> stateValue{static_cast<int>(obs::InstallState::notInstalled)};

        roomstream::Output output([&] {
            ++inspectCount;
            if (std::this_thread::get_id() == mainThreadId)
                ++uiThreadInspectCount;
            obs::InstallStatus st;
            st.state = static_cast<obs::InstallState>(stateValue.load(std::memory_order_acquire));
            return st;
        });

        output.sourceStarted(&fakeSourceDevice);
        output.select(roomstream::Output::obsDirectDestination(), nullptr);
        check(output.waitForObsPluginStatusIdle(), "controls: select(OBS Direct) refresh settles");
        check(inspectCount.load() == 1, "controls: 1 inspect after select");

        roomstream::Controls controls(output, deviceManager, nullptr);
        controls.setBounds(0, 0, 520, 120);
        check(output.waitForObsPluginStatusIdle(), "controls: constructor refresh settles");
        check(inspectCount.load() == 2, "controls: Controls constructor triggers 1 async refresh");

        auto* pluginBtn = findObsActionButton(controls);
        check(pluginBtn != nullptr, "controls: found OBS plugin action button");
        if (pluginBtn != nullptr) {
            auto* mm = juce::MessageManager::getInstance();
            juce::Timer::callAfterDelay(1150, [&] {
                check(inspectCount.load() == 2,
                      "controls: steady-state Controls::timerCallback() triggers 0 extra inspects over 1.15s");
                check(uiThreadInspectCount.load() == 0, "controls: 0 inspects ran on UI thread");
                check(pluginBtn->isVisible() && pluginBtn->getButtonText() == TRANS("Install"),
                      "controls: notInstalled shows Install button");

                stateValue.store(static_cast<int>(obs::InstallState::updateAvailable), std::memory_order_release);
                output.requestObsPluginStatusRefresh();
                check(output.waitForObsPluginStatusIdle(), "controls: updateAvailable refresh settles");

                juce::Timer::callAfterDelay(600, [&] {
                    check(pluginBtn->isVisible() && pluginBtn->getButtonText() == TRANS("Update"),
                          "controls: updateAvailable updates button text to Update");

                    stateValue.store(static_cast<int>(obs::InstallState::installed), std::memory_order_release);
                    output.requestObsPluginStatusRefresh();
                    check(output.waitForObsPluginStatusIdle(), "controls: installed refresh settles");

                    juce::Timer::callAfterDelay(600, [&] {
                        check(pluginBtn->isVisible() && pluginBtn->getButtonText() == TRANS("Uninstall"),
                              "controls: installed updates button text to Uninstall");

                        stateValue.store(static_cast<int>(obs::InstallState::payloadMissing),
                                         std::memory_order_release);
                        output.requestObsPluginStatusRefresh();
                        check(output.waitForObsPluginStatusIdle(), "controls: payloadMissing refresh settles");

                        juce::Timer::callAfterDelay(600, [&] {
                            check(!pluginBtn->isVisible(), "controls: payloadMissing hides plugin button");
                            mm->stopDispatchLoop();
                        });
                    });
                });
            });
            mm->runDispatchLoop();
        }
        check(uiThreadInspectCount.load() == 0,
              "controls: UI thread inspect count remained 0 across all state updates");
    }

    // 6. Rapid create/destroy stress test for Output and Controls (including mid-flight destruction)
    {
        std::atomic<int> uiThreadInspectCount{0};
        for (int iter = 0; iter < 40; ++iter) {
            roomstream::Output output([&, iter] {
                if (std::this_thread::get_id() == mainThreadId)
                    ++uiThreadInspectCount;
                if ((iter % 3) == 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                obs::InstallStatus st;
                st.state = (iter % 2 == 0) ? obs::InstallState::installed : obs::InstallState::notInstalled;
                return st;
            });

            output.select(roomstream::Output::obsDirectDestination(), nullptr);
            {
                roomstream::Controls controls(output, deviceManager, nullptr);
                controls.setBounds(0, 0, 520, 120);
                output.requestObsPluginStatusRefresh();
                (void)output.obsPluginStatus();
            }
            // Destroy Output immediately, potentially while background inspect is still in-flight.
        }
        check(uiThreadInspectCount.load() == 0,
              "stress: 40 rapid Output/Controls create-destroy cycles completed safely with 0 UI-thread inspects");
    }

    if (g_failures != 0) {
        std::cerr << g_failures << " test(s) FAILED.\n";
        return 1;
    }

    std::cout << "All room_stream_output tests PASSED.\n";
    return 0;
}
