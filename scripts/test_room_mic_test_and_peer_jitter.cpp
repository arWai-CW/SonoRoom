// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomMicTest.h"
#include "../Source/RoomPeerNetworkStats.h"
#include "../Source/SonobusPluginProcessor.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>

namespace
{

void saveComponentPng(juce::Component& comp, const juce::File& file, juce::Colour background)
{
    const int w = juce::jmax(1, comp.getWidth());
    const int h = juce::jmax(1, comp.getHeight());
    juce::Image img(juce::Image::ARGB, w, h, true);
    {
        juce::Graphics g(img);
        g.fillAll(background);
        comp.paintEntireComponent(g, false);
    }
    juce::PNGImageFormat png;
    if (auto stream = std::unique_ptr<juce::FileOutputStream>(file.createOutputStream())) {
        stream->setPosition(0);
        stream->truncate();
        png.writeImageToStream(img, *stream);
    }
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;
    auto processor = std::make_unique<SonobusAudioProcessor>();
    processor->setRateAndBufferSizeDetails(48000.0, 128);
    processor->prepareToPlay(48000.0, 128);

    const bool writeScreenshots = std::getenv("SONOROOM_WRITE_SCREENSHOTS") != nullptr;

    // 1. RoomMicTest degraded mode (plugin mode: deviceManager == nullptr)
    {
        RoomMicTest micTest(*processor, nullptr, {});
        ok &= check(!micTest.isStandaloneDeviceMode(), "degraded mode has standalone=false");
        ok &= check(!micTest.getInputDeviceBox().isVisible(), "degraded mode hides input device ComboBox");
        ok &= check(!micTest.getOutputDeviceBox().isVisible(), "degraded mode hides output device ComboBox");
        ok &= check(!micTest.getTestSoundButton().isVisible(), "degraded mode hides test sound button");
        ok &= check(!micTest.getAudioSettingsButton().isVisible(), "degraded mode hides audio settings button");
        const auto summary = micTest.getLatencySummary();
        ok &= check(summary.available && !summary.driverReported, "degraded mode shows host buffer latency");
        ok &= check(summary.health == sonoroom::DriverLatencyHealth::Good, "128 @ 48kHz est round-trip is Good");

        // Loopback cleanup on visibility change and destruction
        processor->setMicTestLoopback(true);
        micTest.setVisible(false);
        micTest.visibilityChanged();
        ok &= check(!processor->getMicTestLoopback(), "hiding RoomMicTest turns off loopback");

        if (writeScreenshots) {
            micTest.setVisible(true);
            micTest.setSize(420, micTest.getPreferredHeight());
            micTest.resized();
            saveComponentPng(micTest, juce::File("/tmp/mic_test_plugin_mode.png"), juce::Colour(0xff17141f));
        }
    }
    ok &= check(!processor->getMicTestLoopback(), "destroying RoomMicTest leaves loopback off");

    // 2. RoomMicTest standalone mode (deviceManager != nullptr)
    {
        juce::AudioDeviceManager adm;
        bool settingsOpened = false;
        RoomMicTest micTest(*processor, &adm, [&settingsOpened] { settingsOpened = true; });
        ok &= check(micTest.isStandaloneDeviceMode(), "standalone mode has standalone=true");
        ok &= check(micTest.getInputDeviceBox().isVisible(), "standalone mode shows input device ComboBox");
        ok &= check(micTest.getOutputDeviceBox().isVisible(), "standalone mode shows output device ComboBox");
        ok &= check(micTest.getTestSoundButton().isVisible(), "standalone mode shows test sound button");
        ok &= check(micTest.getAudioSettingsButton().isVisible(), "standalone mode shows audio settings button");
        ok &= check(!micTest.canPlayTestSound(), "uninitialized AudioDeviceManager has no active output device");
        ok &= check(!micTest.getTestSoundButton().isEnabled(), "test sound button disabled when no output device");
        ok &= check(micTest.getTestSoundHint().getText().isNotEmpty(), "disabled test sound displays hint");
        ok &= check(micTest.getAudioSettingsButton().getWantsKeyboardFocus(),
                    "audio settings button wants keyboard focus");

        // Trigger live localization refresh
        micTest.refreshLocalizedText();
        ok &= check(micTest.getTestSoundButton().getButtonText().isNotEmpty(),
                    "refreshLocalizedText keeps test sound label");

        if (writeScreenshots) {
            micTest.setSize(420, micTest.getPreferredHeight());
            micTest.resized();
            saveComponentPng(micTest, juce::File("/tmp/mic_test_standalone_mode.png"), juce::Colour(0xff17141f));
        }

        // Verify loopback turns off on destruction
        processor->setMicTestLoopback(true);
    }
    ok &= check(!processor->getMicTestLoopback(), "destroying standalone RoomMicTest turns off loopback");

    // 3. RoomPeerNetworkStats interactive jitter controls + SonobusAudioProcessor peer APIs
    {
        const bool connected =
            processor->connectRemotePeer("127.0.0.1", processor->getUdpLocalPort(), "JitterPeer", "", false) != 0;
        const int peerIndex = 0;
        ok &= check(connected && processor->getNumberRemotePeers() == 1, "connected loopback remote peer");

        if (connected && processor->getNumberRemotePeers() == 1) {
            roomstyle::RoomLookAndFeel laf;
            RoomPeerNetworkStats stats;
            stats.setLookAndFeel(&laf);
            stats.setSize(280, RoomPeerNetworkStats::height);

            stats.onJitterModeChanged = [&processor, peerIndex, &stats](SonobusAudioProcessor::AutoNetBufferMode mode) {
                processor->setRemotePeerAutoresizeBufferMode(peerIndex, mode);
                SonobusAudioProcessor::LatencyInfo lat;
                processor->getRemotePeerLatencyInfo(peerIndex, lat);
                stats.update(*processor, peerIndex, lat, processor->getRemotePeerBufferTime(peerIndex));
            };
            stats.onJitterBufferMsChanged = [&processor, peerIndex, &stats](float ms) {
                processor->setRemotePeerBufferTime(peerIndex, ms);
                SonobusAudioProcessor::LatencyInfo lat;
                processor->getRemotePeerLatencyInfo(peerIndex, lat);
                stats.update(*processor, peerIndex, lat, processor->getRemotePeerBufferTime(peerIndex));
            };

            SonobusAudioProcessor::LatencyInfo latency;
            latency.pingMs = 14.0f;
            latency.incomingMs = 28.0f;
            latency.totalRoundtripMs = 42.0f;
            latency.estimated = true;

            stats.update(*processor, peerIndex, latency, processor->getRemotePeerBufferTime(peerIndex));
            ok &= check(stats.getJitterModeBadge().isVisible(), "jitter mode pill visible when connected");
            ok &= check(stats.getJitterSlider().isVisible(), "jitter slider visible when connected");
            ok &= check(stats.getJitterModeBadge().getWantsKeyboardFocus(), "jitter mode pill wants keyboard focus");
            ok &= check(stats.getJitterSlider().getWantsKeyboardFocus(), "jitter slider wants keyboard focus");

            if (writeScreenshots)
                saveComponentPng(stats, juce::File("/tmp/peer_jitter_auto.png"), roomstyle::surface);

            // Switch through all 4 modes and verify processor state
            const SonobusAudioProcessor::AutoNetBufferMode modes[] = {
                SonobusAudioProcessor::AutoNetBufferModeAutoFull,
                SonobusAudioProcessor::AutoNetBufferModeAutoIncreaseOnly,
                SonobusAudioProcessor::AutoNetBufferModeInitAuto,
                SonobusAudioProcessor::AutoNetBufferModeOff,
            };
            for (const auto mode : modes) {
                stats.selectJitterMode(mode);
                bool initCompleted = false;
                const auto actual = processor->getRemotePeerAutoresizeBufferMode(peerIndex, initCompleted);
                ok &= check(actual == mode, "processor returns selected AutoNetBufferMode");
            }

            // Drag slider in Fixed mode and verify clamping >= getMinimumRemotePeerBufferTime() and <= 200 ms
            const float minBuf = processor->getMinimumRemotePeerBufferTime();
            stats.setManualJitterBufferMs(75.0f);
            ok &= check(std::abs(processor->getRemotePeerBufferTime(peerIndex) - 75.0f) < 1.0f,
                        "Fixed slider updates processor remote peer buffer time to 75 ms");

            stats.setManualJitterBufferMs(1.0f);
            ok &= check(processor->getRemotePeerBufferTime(peerIndex) >= minBuf - 0.01f,
                        "Fixed slider clamps to >= getMinimumRemotePeerBufferTime()");

            stats.setManualJitterBufferMs(250.0f);
            ok &= check(processor->getRemotePeerBufferTime(peerIndex) <= 200.01f, "Fixed slider clamps to <= 200 ms");

            if (writeScreenshots) {
                stats.setManualJitterBufferMs(64.0f);
                latency.incomingMs = 82.0f;
                stats.update(*processor, peerIndex, latency, processor->getRemotePeerBufferTime(peerIndex));
                saveComponentPng(stats, juce::File("/tmp/peer_jitter_fixed.png"), roomstyle::surface);
            }

            // Auto-switch from Auto to Fixed when slider is dragged
            stats.selectJitterMode(SonobusAudioProcessor::AutoNetBufferModeAutoFull);
            stats.setManualJitterBufferMs(48.0f);
            {
                bool initCompleted = false;
                ok &= check(processor->getRemotePeerAutoresizeBufferMode(peerIndex, initCompleted) ==
                                SonobusAudioProcessor::AutoNetBufferModeOff,
                            "dragging slider from Auto switches mode to Fixed");
                ok &= check(std::abs(processor->getRemotePeerBufferTime(peerIndex) - 48.0f) < 1.0f,
                            "dragging slider from Auto sets 48 ms");
            }

            // Chat mode manual override indicator
            processor->setSessionMode(RoomSessionMode::Mode::Chat, false);
            stats.update(*processor, peerIndex, latency, processor->getRemotePeerBufferTime(peerIndex));
            ok &= check(stats.isChatManualOverrideActive(),
                        "Chat mode + Fixed buffer activates manual override indicator");
            ok &= check(stats.getJitterModeBadge().getText().contains("Manual"),
                        "Chat manual override indicator displayed in pill");

            if (writeScreenshots)
                saveComponentPng(stats, juce::File("/tmp/peer_jitter_chat_override.png"), roomstyle::surface);

            // Live localization refresh
            stats.refreshLocalizedText();
            ok &= check(stats.getJitterSlider().getTitle().isNotEmpty(), "refreshLocalizedText keeps slider title");

            // Status view hides interactive jitter controls
            stats.setStatus("Reconnecting...");
            ok &= check(!stats.getJitterModeBadge().isVisible(), "status view hides jitter mode pill");
            ok &= check(!stats.getJitterSlider().isVisible(), "status view hides jitter slider");

            stats.setLookAndFeel(nullptr);
            processor->disconnectRemotePeer(peerIndex);
        }
    }

    processor->releaseResources();
    return ok ? 0 : 1;
}
