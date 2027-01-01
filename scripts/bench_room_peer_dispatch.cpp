// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Standalone zero-dependency C++17 micro-benchmark comparing linear mRemotePeers
// dispatch against O(1) roomnet::PeerDispatchIndex for a 32-peer room.
// Build:
//   clang++ -O2 -std=c++17 -pthread -Wall -Wextra -Werror -ISource \
//       scripts/bench_room_peer_dispatch.cpp -o /tmp/bench_room_peer_dispatch
// Run:
//   /tmp/bench_room_peer_dispatch
//   /tmp/bench_room_peer_dispatch --json

#include "RoomPeerDispatchIndex.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <shared_mutex>
#include <string>
#include <vector>

namespace
{

constexpr int kNumPeers = 32;
constexpr int kBatchPackets = 64;
constexpr int kWarmupBatches = 200;
constexpr int kMeasureBatches = 2000;

template <typename T> inline void doNotOptimize(const T& value) noexcept
{
#if defined(__clang__) || defined(__GNUC__)
    asm volatile("" : : "g"(value) : "memory");
#else
    volatile auto sink = value;
    (void)sink;
#endif
}

struct BenchEndpoint {
    int id = 0;
};

struct FakeAooSink {
    virtual ~FakeAooSink() = default;
    virtual bool handleMessage(const char* data, int32_t n, const BenchEndpoint* ep, int32_t pktSalt) noexcept = 0;
    virtual bool getId(int32_t& outId) const noexcept = 0;
};

struct BenchAooSink final : FakeAooSink {
    BenchEndpoint* endpoint = nullptr;
    int32_t id = 0;
    int32_t salt = 0;
    uint64_t dataPacketsReceived = 0;

    // Simulate aoo::sink::handle_message() virtual dispatch, OSC header check,
    // and source salt lookup.
    bool handleMessage(const char* data, int32_t n, const BenchEndpoint* ep, int32_t pktSalt) noexcept override
    {
        if (n < 12 || data[0] != '/' || data[1] != 'a' || data[2] != 'o' || data[3] != 'o')
            return false;
        if (ep == endpoint && pktSalt == salt) {
            ++dataPacketsReceived;
            return true;
        }
        return false;
    }

    bool getId(int32_t& outId) const noexcept override
    {
        outId = id;
        return true;
    }
};

struct BenchPeer {
    BenchEndpoint* endpoint = nullptr;
    int32_t ourId = 0;
    std::unique_ptr<FakeAooSink> oursink;
    uint64_t sourcePacketsReceived = 0;
};

struct BenchResult {
    std::string name;
    double avgNsPerPacket = 0.0;
    double p50NsPerPacket = 0.0;
    double p95NsPerPacket = 0.0;
    double probesPerPacket = 0.0;
};

double percentile(const std::vector<double>& sorted, double p) noexcept
{
    if (sorted.empty())
        return 0.0;
    const double idx = p * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = std::min(lo + 1, sorted.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

template <typename Fn> BenchResult runBench(std::string name, Fn&& fn)
{
    uint64_t warmupProbes = 0;
    for (int i = 0; i < kWarmupBatches; ++i)
        fn(i, warmupProbes);

    std::vector<double> samplesNs;
    samplesNs.reserve(kMeasureBatches);
    uint64_t totalProbes = 0;
    double sumNs = 0.0;

    for (int i = 0; i < kMeasureBatches; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        fn(i, totalProbes);
        const auto t1 = std::chrono::steady_clock::now();
        const double nsPerPacket =
            std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(kBatchPackets);
        samplesNs.push_back(nsPerPacket);
        sumNs += nsPerPacket;
    }

    std::sort(samplesNs.begin(), samplesNs.end());
    BenchResult r;
    r.name = std::move(name);
    r.avgNsPerPacket = sumNs / static_cast<double>(kMeasureBatches);
    r.p50NsPerPacket = percentile(samplesNs, 0.50);
    r.p95NsPerPacket = percentile(samplesNs, 0.95);
    r.probesPerPacket = static_cast<double>(totalProbes) / static_cast<double>(kMeasureBatches * kBatchPackets);
    return r;
}

} // namespace

int main(int argc, char** argv)
{
    const bool jsonOutput = (argc > 1 && std::string(argv[1]) == "--json");

    std::vector<BenchEndpoint> endpoints(kNumPeers);
    std::vector<std::unique_ptr<BenchPeer>> peerStorage;
    std::vector<BenchPeer*> peers;
    roomnet::PeerDispatchIndex<BenchPeer, BenchEndpoint> index;
    std::shared_mutex coreLock;

    constexpr char kFakePacket[] = "/aoo/sink/d\0\0\0\0";
    constexpr int32_t kFakePacketLen = static_cast<int32_t>(sizeof(kFakePacket));

    for (int i = 0; i < kNumPeers; ++i) {
        endpoints[i].id = i + 1;
        auto p = std::make_unique<BenchPeer>();
        p->endpoint = &endpoints[i];
        p->ourId = 100 + i;
        auto sink = std::make_unique<BenchAooSink>();
        sink->endpoint = &endpoints[i];
        sink->id = p->ourId;
        sink->salt = 10000 + i;
        p->oursink = std::move(sink);
        BenchPeer* raw = p.get();
        peerStorage.push_back(std::move(p));
        peers.push_back(raw);
        index.add(raw, raw->ourId, raw->endpoint);
    }

    // Deterministic packet stream uniformly targeting all 32 peers.
    std::vector<int> targets(kBatchPackets);
    for (int i = 0; i < kBatchPackets; ++i)
        targets[i] = (i * 7 + 3) % kNumPeers;

    auto compactLinear = runBench("compact_sink_linear_32peers", [&](int iter, uint64_t& probes) {
        for (int p = 0; p < kBatchPackets; ++p) {
            const int idx = (targets[p] + iter) % kNumPeers;
            const BenchEndpoint* ep = &endpoints[idx];
            const int32_t salt = 10000 + idx;
            std::shared_lock<std::shared_mutex> rl(coreLock);
            for (BenchPeer* peer : peers) {
                ++probes;
                if (peer->oursink && peer->oursink->handleMessage(kFakePacket, kFakePacketLen, ep, salt)) {
                    doNotOptimize(peer);
                    break;
                }
            }
        }
    });

    auto compactIndexed = runBench("compact_sink_indexed_32peers", [&](int iter, uint64_t& probes) {
        for (int p = 0; p < kBatchPackets; ++p) {
            const int idx = (targets[p] + iter) % kNumPeers;
            const BenchEndpoint* ep = &endpoints[idx];
            const int32_t salt = 10000 + idx;
            std::shared_lock<std::shared_mutex> rl(coreLock);
            index.dispatchCompact(ep, peers, [&](BenchPeer* peer) {
                ++probes;
                if (peer->oursink && peer->oursink->handleMessage(kFakePacket, kFakePacketLen, ep, salt)) {
                    doNotOptimize(peer);
                    return true;
                }
                return false;
            });
        }
    });

    auto namedLinear = runBench("named_id_linear_32peers", [&](int iter, uint64_t& probes) {
        for (int p = 0; p < kBatchPackets; ++p) {
            const int idx = (targets[p] + iter) % kNumPeers;
            const int32_t id = 100 + idx;
            std::shared_lock<std::shared_mutex> rl(coreLock);
            int32_t dummyId = 0;
            for (BenchPeer* peer : peers) {
                ++probes;
                if (peer->oursink && peer->oursink->getId(dummyId) && dummyId == id) {
                    peer->sourcePacketsReceived += 1;
                    doNotOptimize(peer->sourcePacketsReceived);
                    break;
                }
            }
        }
    });

    auto namedIndexed = runBench("named_id_indexed_32peers", [&](int iter, uint64_t& probes) {
        for (int p = 0; p < kBatchPackets; ++p) {
            const int idx = (targets[p] + iter) % kNumPeers;
            const int32_t id = 100 + idx;
            std::shared_lock<std::shared_mutex> rl(coreLock);
            ++probes;
            if (BenchPeer* peer = index.findById(id); peer && peer->oursink) {
                peer->sourcePacketsReceived += 1;
                doNotOptimize(peer->sourcePacketsReceived);
            }
        }
    });

    const std::vector<BenchResult> results = {compactLinear, compactIndexed, namedLinear, namedIndexed};

    if (jsonOutput) {
        std::cout << "{\n  \"peers\": " << kNumPeers << ",\n  \"benchmarks\": [\n";
        for (size_t i = 0; i < results.size(); ++i) {
            const auto& r = results[i];
            std::cout << "    {\"name\": \"" << r.name << "\", \"avg_ns\": " << std::fixed << std::setprecision(2)
                      << r.avgNsPerPacket << ", \"p50_ns\": " << r.p50NsPerPacket
                      << ", \"p95_ns\": " << r.p95NsPerPacket << ", \"probes_per_packet\": " << r.probesPerPacket << "}"
                      << (i + 1 < results.size() ? "," : "") << "\n";
        }
        std::cout << "  ]\n}\n";
    } else {
        std::cout << "SonoRoom Peer Dispatch Micro-Benchmark (" << kNumPeers << " peers, batch=" << kBatchPackets
                  << ", iters=" << kMeasureBatches << ")\n";
        std::cout << std::left << std::setw(32) << "Benchmark" << std::right << std::setw(12) << "Avg (ns)"
                  << std::setw(12) << "P50 (ns)" << std::setw(12) << "P95 (ns)" << std::setw(14) << "Probes/pkt\n";
        for (const auto& r : results) {
            std::cout << std::left << std::setw(32) << r.name << std::right << std::fixed << std::setprecision(2)
                      << std::setw(12) << r.avgNsPerPacket << std::setw(12) << r.p50NsPerPacket << std::setw(12)
                      << r.p95NsPerPacket << std::setw(14) << r.probesPerPacket << "\n";
        }
        std::cout << std::fixed << std::setprecision(2)
                  << "Speedup (compact): " << (compactLinear.avgNsPerPacket / compactIndexed.avgNsPerPacket) << "x"
                  << " | Probes: " << compactLinear.probesPerPacket << " -> " << compactIndexed.probesPerPacket << "\n"
                  << "Speedup (named):   " << (namedLinear.avgNsPerPacket / namedIndexed.avgNsPerPacket) << "x"
                  << " | Probes: " << namedLinear.probesPerPacket << " -> " << namedIndexed.probesPerPacket << "\n";
    }

    return 0;
}
