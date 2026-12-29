// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Standalone zero-dependency C++17 micro-benchmark for SonoRoom RT hot paths.
// Build:
//   clang++ -O2 -std=c++17 -Wall -Wextra -Werror -ISource -Ideps/aoo/lib/src \
//       scripts/bench_room_dsp.cpp -o /tmp/bench_room_dsp
// Run:
//   /tmp/bench_room_dsp
//   /tmp/bench_room_dsp --json

#include "RoomLoudnessMeter.h"
#include "RoomMultitrackRecorder.h"
#include "RoomObsTransport.h"
#include "RoomSafetyGuard.h"
#include "RoomStreamBridge.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{

constexpr double kSampleRate = 48000.0;
constexpr int kWarmupIters = 100;
constexpr int kMeasureIters = 1000;
constexpr double kPi = 3.14159265358979323846;

template <typename T>
inline void doNotOptimize(const T& value) noexcept
{
#if defined(__clang__) || defined(__GNUC__)
    asm volatile("" : : "g"(value) : "memory");
#else
    volatile auto sink = value;
    (void)sink;
#endif
}

struct BenchResult {
    std::string name;
    int blockSize = 0;
    int count = 0; // channels or peers
    double budgetUs = 0.0;
    double p50Us = 0.0;
    double p95Us = 0.0;
    double p99Us = 0.0;
};

double percentile(std::vector<double>& sorted, double p) noexcept
{
    if (sorted.empty())
        return 0.0;
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(idx));
    const std::size_t hi = std::min(lo + 1, sorted.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

template <typename Fn>
BenchResult measure(std::string name, int blockSize, int count, int warmup, int iters, Fn&& fn)
{
    for (int i = 0; i < warmup; ++i)
        fn(i);

    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(iters));
    for (int i = 0; i < iters; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        fn(i);
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        samples.push_back(us);
    }

    std::sort(samples.begin(), samples.end());
    BenchResult r;
    r.name = std::move(name);
    r.blockSize = blockSize;
    r.count = count;
    r.budgetUs = (static_cast<double>(blockSize) / kSampleRate) * 1.0e6;
    r.p50Us = percentile(samples, 0.50);
    r.p95Us = percentile(samples, 0.95);
    r.p99Us = percentile(samples, 0.99);
    return r;
}

void fillRealisticTone(std::vector<float>& buf, double freqHz, float amplitude, double phaseOffset = 0.0)
{
    for (std::size_t i = 0; i < buf.size(); ++i) {
        const double phase = phaseOffset + 2.0 * kPi * freqHz * static_cast<double>(i) / kSampleRate;
        buf[i] = amplitude * static_cast<float>(0.7 * std::sin(phase) + 0.3 * std::sin(2.0 * phase));
    }
}

BenchResult benchSafetySanitize(int blockSize, int numStereoPeers)
{
    const int numChannels = 2 * numStereoPeers;
    std::vector<std::vector<float>> source(static_cast<std::size_t>(numChannels),
                                           std::vector<float>(static_cast<std::size_t>(blockSize)));
    std::vector<std::vector<float>> work(static_cast<std::size_t>(numChannels),
                                         std::vector<float>(static_cast<std::size_t>(blockSize)));
    std::vector<float*> ptrs(static_cast<std::size_t>(numChannels));

    for (int ch = 0; ch < numChannels; ++ch) {
        // Peak 1.15 exercises both the linear fast-path and tanh soft-clip path.
        fillRealisticTone(source[static_cast<std::size_t>(ch)], 220.0 + 37.0 * ch, 1.15f, 0.1 * ch);
        ptrs[static_cast<std::size_t>(ch)] = work[static_cast<std::size_t>(ch)].data();
    }

    return measure("RoomSafetyGuard::sanitizeBlock", blockSize, numStereoPeers, kWarmupIters, kMeasureIters, [&](int) {
        for (int ch = 0; ch < numChannels; ++ch)
            std::memcpy(work[static_cast<std::size_t>(ch)].data(), source[static_cast<std::size_t>(ch)].data(),
                        static_cast<std::size_t>(blockSize) * sizeof(float));
        const auto stats = RoomSafetyGuard::sanitizeBlock(ptrs.data(), numChannels, blockSize);
        doNotOptimize(stats.softClippedSamples);
        doNotOptimize(work[0][0]);
    });
}

BenchResult benchSoftLimiter(int blockSize, int numStereoPeers)
{
    const int numChannels = 2 * numStereoPeers;
    std::vector<std::vector<float>> source(static_cast<std::size_t>(numChannels),
                                           std::vector<float>(static_cast<std::size_t>(blockSize)));
    std::vector<std::vector<float>> work(static_cast<std::size_t>(numChannels),
                                         std::vector<float>(static_cast<std::size_t>(blockSize)));
    std::vector<float*> ptrs(static_cast<std::size_t>(numChannels));

    for (int ch = 0; ch < numChannels; ++ch) {
        fillRealisticTone(source[static_cast<std::size_t>(ch)], 330.0 + 41.0 * ch, 1.15f, 0.2 * ch);
        ptrs[static_cast<std::size_t>(ch)] = work[static_cast<std::size_t>(ch)].data();
    }

    RoomSafetyGuard::SoftLimiter limiter;
    const RoomSafetyGuard::SoftLimiterParams params{true, -1.0f, -0.2f};

    return measure("SoftLimiter::processBlock", blockSize, numStereoPeers, kWarmupIters, kMeasureIters, [&](int) {
        for (int ch = 0; ch < numChannels; ++ch)
            std::memcpy(work[static_cast<std::size_t>(ch)].data(), source[static_cast<std::size_t>(ch)].data(),
                        static_cast<std::size_t>(blockSize) * sizeof(float));
        const auto res = limiter.processBlock(ptrs.data(), numChannels, blockSize, params);
        doNotOptimize(res.maxGainReductionDb);
        doNotOptimize(work[0][0]);
    });
}

BenchResult benchLoudnessMeter(int blockSize, int numPeers)
{
    std::vector<roomloudness::IntegratedLoudnessMeter> meters(static_cast<std::size_t>(numPeers));
    std::vector<std::vector<float>> left(static_cast<std::size_t>(numPeers),
                                         std::vector<float>(static_cast<std::size_t>(blockSize)));
    std::vector<std::vector<float>> right(static_cast<std::size_t>(numPeers),
                                          std::vector<float>(static_cast<std::size_t>(blockSize)));

    for (int p = 0; p < numPeers; ++p) {
        meters[static_cast<std::size_t>(p)].prepare(
            kSampleRate, roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(kSampleRate, p));
        fillRealisticTone(left[static_cast<std::size_t>(p)], 180.0 + 53.0 * p, 0.35f, 0.1 * p);
        fillRealisticTone(right[static_cast<std::size_t>(p)], 180.0 + 53.0 * p, 0.35f, 0.4 + 0.1 * p);
    }

    return measure("LoudnessMeter::processBlock", blockSize, numPeers, kWarmupIters, kMeasureIters, [&](int) {
        float acc = 0.0f;
        for (int p = 0; p < numPeers; ++p) {
            const float* ch[2] = {left[static_cast<std::size_t>(p)].data(),
                                  right[static_cast<std::size_t>(p)].data()};
            meters[static_cast<std::size_t>(p)].processBlock(ch, 2, blockSize);
            acc += meters[static_cast<std::size_t>(p)].getIntegratedLufs();
        }
        doNotOptimize(acc);
    });
}

BenchResult benchStreamBridge(int blockSize, double sourceRate)
{
    auto bridge = std::make_unique<roomstream::Bridge>();
    bridge->prepare(sourceRate, kSampleRate, blockSize, blockSize);

    std::vector<float> inL(static_cast<std::size_t>(blockSize));
    std::vector<float> inR(static_cast<std::size_t>(blockSize));
    std::vector<float> outL(static_cast<std::size_t>(blockSize), 0.0f);
    std::vector<float> outR(static_cast<std::size_t>(blockSize), 0.0f);
    fillRealisticTone(inL, 440.0, 0.4f, 0.0);
    fillRealisticTone(inR, 660.0, 0.4f, 0.3);

    // Pre-fill past the bridge target depth (~40 ms) so render() stays in Result::playing.
    const int prefillBlocks = static_cast<int>(std::ceil((kSampleRate * 0.08) / blockSize));
    for (int i = 0; i < prefillBlocks; ++i)
        bridge->push(inL.data(), inR.data(), blockSize);

    const std::string label =
        (sourceRate == kSampleRate) ? "StreamBridge::push+render(48k)" : "StreamBridge::push+render(44.1k)";

    return measure(label, blockSize, 1, kWarmupIters, kMeasureIters, [&](int) {
        const bool pushed = bridge->push(inL.data(), inR.data(), blockSize);
        const auto res = bridge->render(outL.data(), outR.data(), blockSize);
        doNotOptimize(pushed);
        doNotOptimize(res);
        doNotOptimize(outL[0]);
    });
}

BenchResult benchObsRingBuffer(int blockSize)
{
    const std::size_t bytes = roomstream::obs::requiredSharedMemoryBytes();
    auto raw = std::unique_ptr<uint8_t, void (*)(void*)>(
        static_cast<uint8_t*>(::operator new(bytes, std::align_val_t{64})),
        [](void* p) { ::operator delete(p, std::align_val_t{64}); });
    roomstream::obs::RingBuffer::initialize(raw.get(), bytes);
    roomstream::obs::RingBuffer ring(raw.get(), bytes);

    std::vector<float> writeBuf(static_cast<std::size_t>(blockSize) * roomstream::obs::kChannels);
    std::vector<float> readBuf(static_cast<std::size_t>(blockSize) * roomstream::obs::kChannels, 0.0f);
    fillRealisticTone(writeBuf, 523.25, 0.5f, 0.0);

    return measure("ObsRingBuffer::write+read", blockSize, 1, kWarmupIters, kMeasureIters, [&](int) {
        const uint32_t w = ring.write(writeBuf.data(), static_cast<uint32_t>(blockSize));
        const uint32_t r = ring.read(readBuf.data(), static_cast<uint32_t>(blockSize));
        doNotOptimize(w);
        doNotOptimize(r);
        doNotOptimize(readBuf[0]);
    });
}

BenchResult benchRecorderStemRing(int blockSize, int numPeers)
{
    std::vector<roomrecorder::StemRingBuffer> rings(static_cast<std::size_t>(numPeers));
    std::vector<float> left(static_cast<std::size_t>(blockSize));
    std::vector<float> right(static_cast<std::size_t>(blockSize));
    std::vector<float> outL(static_cast<std::size_t>(blockSize), 0.0f);
    std::vector<float> outR(static_cast<std::size_t>(blockSize), 0.0f);
    fillRealisticTone(left, 293.66, 0.4f, 0.0);
    fillRealisticTone(right, 349.23, 0.4f, 0.2);

    for (auto& r : rings)
        r.prepare(2, roomrecorder::kDefaultRingCapacity);

    const float* inPtrs[2] = {left.data(), right.data()};
    float* outPtrs[2] = {outL.data(), outR.data()};

    return measure("RecorderStemRing::push+pop", blockSize, numPeers, kWarmupIters, kMeasureIters, [&](int) {
        int acc = 0;
        for (int p = 0; p < numPeers; ++p) {
            acc += rings[static_cast<std::size_t>(p)].pushPlanar(inPtrs, 2, blockSize);
            acc += rings[static_cast<std::size_t>(p)].popPlanar(outPtrs, 2, blockSize);
        }
        doNotOptimize(acc);
        doNotOptimize(outL[0]);
    });
}

BenchResult benchRecorderEngineBlock(int blockSize, int numPeers)
{
    auto engine = std::make_unique<roomrecorder::MultitrackRecorderEngine>();
    const auto noopWrite = [](const float* const*, int, int) { return true; };

    roomrecorder::StemConfig masterCfg;
    masterCfg.numChannels = 2;
    masterCfg.ringCapacitySamples = roomrecorder::kDefaultRingCapacity;
    masterCfg.writeCallback = noopWrite;
    engine->registerBusStem(roomrecorder::BusStem::Master, masterCfg);

    for (int p = 0; p < numPeers; ++p) {
        roomrecorder::StemConfig peerCfg;
        peerCfg.numChannels = 2;
        peerCfg.ringCapacitySamples = roomrecorder::kDefaultRingCapacity;
        peerCfg.writeCallback = noopWrite;
        engine->registerPeerStem(static_cast<uint64_t>(p + 1), peerCfg);
    }

    engine->beginSession(5);

    std::vector<float> left(static_cast<std::size_t>(blockSize));
    std::vector<float> right(static_cast<std::size_t>(blockSize));
    fillRealisticTone(left, 261.63, 0.35f, 0.0);
    fillRealisticTone(right, 329.63, 0.35f, 0.5);
    const float* ptrs[2] = {left.data(), right.data()};

    BenchResult res = measure("RecorderEngine::rtBlock", blockSize, numPeers, kWarmupIters, kMeasureIters, [&](int) {
        if (engine->beginBlock()) {
            engine->writeBus(roomrecorder::BusStem::Master, ptrs, 2, blockSize);
            for (int p = 0; p < numPeers; ++p)
                engine->writePeer(static_cast<uint64_t>(p + 1), ptrs, 2, blockSize);
            engine->commitBlock(blockSize);
        }
    });

    engine->endSession();
    return res;
}

void printTable(const std::vector<BenchResult>& results)
{
    std::cout << "SonoRoom DSP Hot-Path Micro-Benchmark (@ 48 kHz, warmup=" << kWarmupIters
              << ", iters=" << kMeasureIters << ")\n";
    std::cout << std::left << std::setw(34) << "Benchmark" << std::right << std::setw(7) << "Block" << std::setw(5)
              << "N" << std::setw(11) << "p50 (us)" << std::setw(11) << "p95 (us)" << std::setw(11) << "p99 (us)"
              << std::setw(12) << "p50 %RT" << std::setw(12) << "p99 %RT" << "\n";
    std::cout << std::string(103, '-') << "\n";
    std::cout << std::fixed << std::setprecision(2);
    for (const auto& r : results) {
        const double p50Pct = (r.p50Us / r.budgetUs) * 100.0;
        const double p99Pct = (r.p99Us / r.budgetUs) * 100.0;
        std::cout << std::left << std::setw(34) << r.name << std::right << std::setw(7) << r.blockSize << std::setw(5)
                  << r.count << std::setw(11) << r.p50Us << std::setw(11) << r.p95Us << std::setw(11) << r.p99Us
                  << std::setw(11) << p50Pct << "%" << std::setw(11) << p99Pct << "%" << "\n";
    }
}

void printJson(const std::vector<BenchResult>& results)
{
    std::cout << std::fixed << std::setprecision(4);
    std::cout << "{\n";
    std::cout << "  \"sample_rate_hz\": " << kSampleRate << ",\n";
    std::cout << "  \"warmup\": " << kWarmupIters << ",\n";
    std::cout << "  \"iterations\": " << kMeasureIters << ",\n";
    std::cout << "  \"benchmarks\": [\n";
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        const double p50Pct = (r.p50Us / r.budgetUs) * 100.0;
        const double p99Pct = (r.p99Us / r.budgetUs) * 100.0;
        std::cout << "    {"
                  << "\"name\": \"" << r.name << "\", "
                  << "\"block_size\": " << r.blockSize << ", "
                  << "\"count\": " << r.count << ", "
                  << "\"budget_us\": " << r.budgetUs << ", "
                  << "\"p50_us\": " << r.p50Us << ", "
                  << "\"p95_us\": " << r.p95Us << ", "
                  << "\"p99_us\": " << r.p99Us << ", "
                  << "\"p50_pct_budget\": " << p50Pct << ", "
                  << "\"p99_pct_budget\": " << p99Pct << "}" << (i + 1 < results.size() ? "," : "") << "\n";
    }
    std::cout << "  ]\n";
    std::cout << "}\n";
}

} // namespace

int main(int argc, char** argv)
{
    bool jsonMode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--json") == 0) {
            jsonMode = true;
        } else {
            std::cerr << "Usage: " << argv[0] << " [--json]\n";
            return 2;
        }
    }

    std::vector<BenchResult> results;
    const std::array<int, 2> blockSizes{128, 256};
    const std::array<int, 3> peerCounts{1, 4, 10};

    for (int block : blockSizes) {
        for (int n : peerCounts)
            results.push_back(benchSafetySanitize(block, n));
        for (int n : peerCounts)
            results.push_back(benchSoftLimiter(block, n));
        for (int n : peerCounts)
            results.push_back(benchLoudnessMeter(block, n));
        results.push_back(benchStreamBridge(block, 48000.0));
        results.push_back(benchStreamBridge(block, 44100.0));
        results.push_back(benchObsRingBuffer(block));
        for (int n : peerCounts)
            results.push_back(benchRecorderStemRing(block, n));
        for (int n : peerCounts)
            results.push_back(benchRecorderEngineBlock(block, n));
    }

    if (jsonMode)
        printJson(results);
    else
        printTable(results);

    return 0;
}
