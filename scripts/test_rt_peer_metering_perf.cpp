#include "JuceHeader.h"
#include "../Source/ChannelGroup.h"
#include "../deps/ff_meters/LevelMeter/LevelMeterSource.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace
{
int failures = 0;

bool check(bool condition, const char* label)
{
    if (!condition) {
        std::cerr << "FAIL: " << label << '\n';
        ++failures;
    }
    return condition;
}

void fillPattern(juce::AudioBuffer<float>& buffer, float scale, int seed)
{
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
        float* data = buffer.getWritePointer(channel);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            data[i] = std::sin(0.017f * static_cast<float>((i + 1) * (channel + 1) + seed * 13)) * scale;
    }
}

void testMeasureBlockSinglePassEquivalence()
{
    for (int channels : {1, 2, 4}) {
        for (float scale : {0.2f, 0.8f, 1.5f}) {
            juce::AudioBuffer<float> buffer(channels, 128);
            fillPattern(buffer, scale, channels * 7 + static_cast<int>(scale * 10.0f));
            if (scale > 1.0f) {
                buffer.setSample(0, 17, 2.25f * scale);
                if (channels > 1)
                    buffer.setSample(1, 41, -1.75f * scale);
            }

            foleys::LevelMeterSource meter;
            meter.resize(channels, 1);
            meter.setMaxHoldMS(0);

            float peaks[4] = {-99.0f, -99.0f, -99.0f, -99.0f};
            meter.measureBlock(buffer, 0, 128, channels, peaks, 4);

            for (int channel = 0; channel < channels; ++channel) {
                const float expectedPeak = buffer.getMagnitude(channel, 0, 128);
                const float expectedRms = buffer.getRMSLevel(channel, 0, 128);
                check(std::fabs(peaks[channel] - expectedPeak) < 1e-6f,
                      "measureBlock reports the same raw peak as AudioBuffer::getMagnitude");
                if (scale > 1.0f)
                    check(peaks[channel] > 1.0f,
                          "measureBlock preserves raw unclamped peaks above 1.0 for clipping detection");
                const float expectedMeterRms = std::min(1.0f, expectedRms);
                check(std::fabs(meter.getRMSLevel(channel) - expectedMeterRms) < 1e-5f,
                      "single-pass RMS matches AudioBuffer::getRMSLevel (clamped at 1.0 for display)");
                check(std::fabs(meter.getMaxLevel(channel) - std::min(1.0f, expectedPeak)) < 1e-6f,
                      "displayed max hold matches clamped single-pass peak");
                check(meter.getClipFlag(channel) == (expectedPeak > 1.0f || expectedRms > 1.0f),
                      "clip flag derives from the single-pass peak/RMS");
            }
            for (int channel = channels; channel < 4; ++channel)
                check(peaks[channel] == 0.0f, "unused peak output slots are zeroed");
        }
    }

    // Partial range, maxChannels limit and output capacity handling.
    {
        juce::AudioBuffer<float> buffer(4, 256);
        fillPattern(buffer, 0.9f, 5);
        foleys::LevelMeterSource meter;
        meter.resize(4, 1);
        meter.setMaxHoldMS(0);
        float peaks[4] = {7.0f, 7.0f, 7.0f, 7.0f};
        meter.measureBlock(buffer, 32, 64, 2, peaks, 4);
        for (int channel = 0; channel < 2; ++channel) {
            check(std::fabs(peaks[channel] - buffer.getMagnitude(channel, 32, 64)) < 1e-6f,
                  "partial-range single-pass peak matches getMagnitude");
            check(std::fabs(meter.getRMSLevel(channel) - buffer.getRMSLevel(channel, 32, 64)) < 1e-5f,
                  "partial-range single-pass RMS matches getRMSLevel");
        }
        check(peaks[2] == 0.0f && peaks[3] == 0.0f,
              "channels beyond maxChannels leave zero peak output without scanning");
    }

    // Suspended meter still zeroes caller peak slots so callers can fall back safely.
    {
        juce::AudioBuffer<float> buffer(2, 32);
        fillPattern(buffer, 0.5f, 1);
        foleys::LevelMeterSource meter;
        meter.resize(2, 1);
        meter.setSuspended(true);
        float peaks[2] = {3.0f, 4.0f};
        meter.measureBlock(buffer, 0, 32, 2, peaks, 2);
        check(meter.isSuspended(), "meter remains suspended");
        check(peaks[0] == 0.0f && peaks[1] == 0.0f, "suspended measureBlock zeroes peak output slots");
        check(meter.getMaxLevel(0) == 0.0f && meter.getRMSLevel(0) == 0.0f,
              "suspended measureBlock does not update ballistics");
    }
}

void testMeasureSilenceDecayAndClockStop()
{
    juce::AudioBuffer<float> buffer(2, 128);
    fillPattern(buffer, 0.7f, 3);

    foleys::LevelMeterSource meter;
    meter.resize(2, 2); // rmsWindow=2 so two zero pushes are needed to flush history
    meter.setMaxHoldMS(0);
    meter.measureBlock(buffer);

    const juce::int64 t0 = meter.getLastMeasurementTime();
    check(t0 > 0, "measureBlock records its measurement timestamp");
    check(meter.getMaxLevel(0) > 0.0f && meter.getRMSLevel(0) > 0.0f,
          "measureBlock leaves non-zero peak and RMS ballistics");
    check(meter.getRecentPeak(0) > 0.0f, "measureBlock sets recent peak");

    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    meter.measureSilence();
    const juce::int64 t1 = meter.getLastMeasurementTime();
    check(t1 > t0, "measureSilence advances lastMeasurement while channels are decaying");
    check(meter.getMaxLevel(0) == 0.0f && meter.getMaxLevel(1) == 0.0f, "measureSilence decays held max level to zero");
    check(meter.getRecentPeak(0) == 0.0f && meter.getRecentPeak(1) == 0.0f,
          "measureSilence decays recent peak to zero");
    check(meter.getRMSLevel(0) > 0.0f, "first measureSilence push still retains previous RMS history window");

    meter.measureSilence();
    check(meter.getRMSLevel(0) <= 1e-9f && meter.getRMSLevel(1) <= 1e-9f,
          "measureSilence flushes RMS history to zero after rmsWindow pushes");

    const juce::int64 tFrozen = meter.getLastMeasurementTime();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    for (int i = 0; i < 64; ++i)
        meter.measureSilence();
    check(meter.getLastMeasurementTime() == tFrozen, "measureSilence stops querying the clock once fully decayed");
}

struct PerfPeer {
    explicit PerfPeer(int samples) : workBuffer(2, samples)
    {
        group.init(48000.0);
        group.params.chanStartIndex = 0;
        group.params.numChannels = 2;
        group.params.gain = 1.0f;
        group.mainProcState.lastlevel = 1.0f;
        meter.resize(2, 1);
        meter.setMaxHoldMS(0);
    }

    juce::AudioBuffer<float> workBuffer;
    SonoAudio::ChannelGroup group;
    foleys::LevelMeterSource meter;
    float lastGain = 1.0f;
    std::atomic<float> mixerPeak{0.0f};
    std::atomic<float> mixerPeakR{0.0f};
    std::atomic<float> recvPeak{0.0f};
};

void storeMaxPeak(std::atomic<float>& target, float value) noexcept
{
    auto pending = target.load(std::memory_order_relaxed);
    while (pending < value) {
        if (target.compare_exchange_weak(pending, value, std::memory_order_relaxed))
            break;
    }
}

double percentile(std::vector<double>& values, double p)
{
    std::sort(values.begin(), values.end());
    if (values.empty())
        return 0.0;
    const auto index = static_cast<size_t>(std::min<double>(1.0, p) * static_cast<double>(values.size() - 1));
    return values[index];
}

void testEightPeerStereoPerf()
{
    constexpr int numPeers = 8;
    constexpr int samples = 128;
    constexpr int iterations = 1200;
    constexpr int warmup = 200;

    std::vector<std::unique_ptr<PerfPeer>> peers;
    peers.reserve(numPeers);
    for (int i = 0; i < numPeers; ++i) {
        peers.push_back(std::make_unique<PerfPeer>(samples));
        fillPattern(peers.back()->workBuffer, 0.25f + 0.05f * static_cast<float>(i), i);
        peers.back()->meter.measureBlock(peers.back()->workBuffer);
    }

    auto processActiveBlock = [&]() {
        for (auto& peerPtr : peers) {
            PerfPeer& peer = *peerPtr;
            peer.group.processBlock(peer.workBuffer, peer.workBuffer, 0, 2, samples, 1.0f);
            float channelPeaks[2] = {0.0f, 0.0f};
            peer.meter.measureBlock(peer.workBuffer, 0, samples, 2, channelPeaks, 2);
            storeMaxPeak(peer.mixerPeak, channelPeaks[0]);
            storeMaxPeak(peer.mixerPeakR, channelPeaks[1]);
            storeMaxPeak(peer.recvPeak, std::max(channelPeaks[0], channelPeaks[1]));
            peer.lastGain = 1.0f;
        }
    };

    auto processSilentBlock = [&]() {
        for (auto& peerPtr : peers) {
            PerfPeer& peer = *peerPtr;
            // Steady-state muted peer fast path: no in-place ChannelGroup pass,
            // no buffer scan, no peak fold; only meter silence advance.
            peer.meter.measureSilence();
            peer.lastGain = 0.0f;
        }
    };

    // Ensure the silent peers start from fully-decayed ballistics.
    for (auto& peerPtr : peers) {
        PerfPeer& peer = *peerPtr;
        while (peer.meter.getMaxLevel(0) > 0.0f || peer.meter.getRMSLevel(0) > 0.0f)
            peer.meter.measureSilence();
    }

    auto measure = [&](auto&& block, std::vector<double>& out) {
        for (int i = 0; i < warmup; ++i)
            block();
        out.resize(iterations);
        for (int i = 0; i < iterations; ++i) {
            const auto start = std::chrono::steady_clock::now();
            block();
            const auto end = std::chrono::steady_clock::now();
            out[static_cast<size_t>(i)] = std::chrono::duration<double, std::nano>(end - start).count();
        }
    };

    std::vector<double> activeNs;
    std::vector<double> silentNs;
    measure(processActiveBlock, activeNs);
    measure(processSilentBlock, silentNs);

    const double activeP50 = percentile(activeNs, 0.50);
    const double activeP95 = percentile(activeNs, 0.95);
    const double silentP50 = percentile(silentNs, 0.50);
    const double silentP95 = percentile(silentNs, 0.95);

    std::cout << "8-peer stereo 48 kHz / 128-sample block metering: "
              << "active p50=" << activeP50 << " ns p95=" << activeP95 << " ns; "
              << "silent p50=" << silentP50 << " ns p95=" << silentP95 << " ns\n";

    check(peers[0]->mixerPeak.load() > 0.0f, "active 8-peer block updates meter peaks");
    check(silentP50 > 0.0 && activeP50 > 0.0, "perf timings are positive");
    check(silentP50 < activeP50, "steady-state silent 8-peer block is cheaper than active block");
    check(silentP95 < activeP95, "steady-state silent 8-peer p95 is cheaper than active p95");
}
} // namespace

int main()
{
    testMeasureBlockSinglePassEquivalence();
    testMeasureSilenceDecayAndClockStop();
    testEightPeerStereoPerf();

    if (failures != 0) {
        std::cerr << "rt_peer_metering_perf_test FAILED (" << failures << " checks)\n";
        return 1;
    }
    std::cout << "rt_peer_metering_perf_test PASSED\n";
    return 0;
}
