// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Property-Based Tests for P1 Stateful Model-Based headers.
// Zero JUCE dependencies.
//
// NOTE: Source/RoomPendingPeers.h includes <JuceHeader.h> and uses JUCE String/Array,
// so it cannot be included in a standalone zero-JUCE binary unless refactored to pure C++.
// It is guarded by __has_include(<JuceHeader.h>) below so this test compiles standalone.

#include "room_pbt.h"

#include "../Source/RoomLockState.h"
#include "../Source/RoomMixSnapshot.h"
#include "../Source/RoomMultitrackRecorder.h"
#include "../Source/RoomObsTransport.h"
#include "../Source/RoomReconnectState.h"
#include "../Source/RoomSharedAuxBus.h"
#include "../Source/RoomSharedReverbSync.h"
#include "../Source/RoomVcaGroup.h"

#if __has_include(<JuceHeader.h>)
#include "../Source/RoomPendingPeers.h"
#define SONOROOM_HAS_PENDING_PEERS 1
#else
#define SONOROOM_HAS_PENDING_PEERS 0
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{

struct LockUpdate {
    bool locked = false;
    std::string hostName;
    uint64_t revision = 0;
    std::vector<std::string> allowedUsers;
};

struct alignas(64) AlignedObsStorage {
    static constexpr uint32_t kCap = 256;
    static constexpr size_t kBytes = roomstream::obs::requiredSharedMemoryBytes(kCap, roomstream::obs::kChannels);
    std::array<uint8_t, kBytes> bytes{};
};

std::string genSafeToken(roompbt::Rng& rng, size_t minLen = 1, size_t maxLen = 12)
{
    return rng.genAlnumString(minLen, maxLen);
}

} // namespace

int main(int argc, char* argv[])
{
    const auto cfg = roompbt::parseConfig(argc, argv, 300);
    roompbt::Runner runner(cfg);

    // 1. RoomLockState — 3-node convergence under ALL permutations of concurrent updates
    runner.forAll("RoomLockState.three_node_convergence", [](roompbt::Rng& rng, size_t, std::string& detail) {
        static const char* const kUsers[] = {"alice", "bob", "carol", "dave", "eve\x1fhost"};
        constexpr size_t kNumUsers = sizeof(kUsers) / sizeof(kUsers[0]);

        const size_t numUpdates = rng.genInt<size_t>(2, 4); // up to 4! = 24 permutations
        std::vector<LockUpdate> updates;
        updates.reserve(numUpdates);
        const uint64_t baseRev = rng.genInt<uint64_t>(1, 5);
        // Concurrent updates come from a single authorized host: host authorization runs before
        // the tie-breaker, so cross-host takeover attempts are rejected (covered by
        // host_authorization below) and only single-host same-revision updates converge.
        const std::string singleHost = kUsers[rng.nextU64() % kNumUsers];
        for (size_t i = 0; i < numUpdates; ++i) {
            LockUpdate u;
            u.locked = rng.genBool();
            u.hostName = singleHost;
            u.revision = baseRev + rng.genInt<uint64_t>(0, 1);
            const size_t ac = rng.genInt<size_t>(0, 4);
            for (size_t a = 0; a < ac; ++a)
                u.allowedUsers.push_back(kUsers[rng.nextU64() % kNumUsers]);
            updates.push_back(std::move(u));
        }

        // Compute reference final state from identity order.
        roomlock::RoomLockController ref;
        for (const auto& u : updates)
            ref.applyRemoteUpdate(u.hostName, u.locked, u.hostName, u.revision, u.allowedUsers);

        // Verify ALL permutations delivered to 3 simulated nodes converge bit-for-bit.
        std::vector<size_t> perm(numUpdates);
        for (size_t i = 0; i < numUpdates; ++i)
            perm[i] = i;

        do {
            std::array<roomlock::RoomLockController, 3> nodes{};
            for (size_t n = 0; n < 3; ++n) {
                for (size_t idx : perm) {
                    const auto& u = updates[idx];
                    nodes[n].applyRemoteUpdate(u.hostName, u.locked, u.hostName, u.revision, u.allowedUsers);
                }
            }
            for (size_t n = 0; n < 3; ++n) {
                if (nodes[n].state() != ref.state()) {
                    detail = "3-node convergence failed on permutation (rev=" + std::to_string(ref.revision()) +
                             " vs " + std::to_string(nodes[n].revision()) + ")";
                    return false;
                }
            }
        } while (std::next_permutation(perm.begin(), perm.end()));

        return true;
    });

    // 1b. RoomLockState — non-host can never hijack or unlock at higher revisions
    runner.forAll("RoomLockState.host_authorization", [](roompbt::Rng& rng, size_t, std::string& detail) {
        static const char* const kHosts[] = {"alice", "bob", "carol"};
        static const char* const kAttackers[] = {"mallory", "eve", "trent", ""};
        const std::string host = kHosts[rng.nextU64() % 3];
        const std::string attacker = kAttackers[rng.nextU64() % 4];

        roomlock::RoomLockController ctrl;
        ctrl.lock(host, {host, "member"});
        const auto snapshot = ctrl.state();

        const bool wantLock = rng.genBool();
        const std::string claimedHost = rng.genBool() ? attacker : host;
        // Exercise same-revision tie-break attacks, higher revisions, and out-of-range revisions.
        const uint64_t rev = rng.genInt(0, 2) == 0   ? snapshot.revision
                             : rng.genInt(0, 1) == 0 ? (snapshot.revision + rng.genInt<uint64_t>(1, 100))
                                                     : (roomlock::kMaxRevision + 1);
        if (ctrl.applyRemoteUpdate(attacker, wantLock, claimedHost, rev, {attacker})) {
            detail = "unauthorized sender accepted: attacker=" + attacker + " host=" + host;
            return false;
        }
        if (ctrl.state() != snapshot) {
            detail = "state mutated after rejected update";
            return false;
        }
        return true;
    });

    // 2. RoomLockState — encodeAllowedUsers / decodeAllowedUsers bijection & no injection
    runner.forAll("RoomLockState.allowlist_bijection_no_injection", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const size_t count = rng.genInt<size_t>(0, 16);
        std::set<std::string> expected;
        std::set<std::string> raw;
        for (size_t i = 0; i < count; ++i) {
            const std::string s = rng.genAdversarialString(16);
            raw.insert(s);
            const std::string clean = roomlock::sanitizeUserName(s);
            if (!clean.empty())
                expected.insert(clean);
        }

        const std::string encoded = roomlock::encodeAllowedUsers(raw);
        const std::vector<std::string> decoded = roomlock::decodeAllowedUsers(encoded);
        if (decoded.size() != expected.size()) {
            detail = "size mismatch: decoded=" + std::to_string(decoded.size()) +
                     " expected=" + std::to_string(expected.size());
            return false;
        }
        size_t idx = 0;
        for (const auto& exp : expected) {
            if (decoded[idx] != exp) {
                detail = "element mismatch at " + std::to_string(idx) + ": got " + roompbt::escapeForLog(decoded[idx]) +
                         " expected " + roompbt::escapeForLog(exp);
                return false;
            }
            if (decoded[idx].find(roomlock::kAllowListSeparator) != std::string::npos) {
                detail = "separator leaked into decoded username";
                return false;
            }
            ++idx;
        }
        return true;
    });

#if SONOROOM_HAS_PENDING_PEERS
    runner.forAll("RoomPendingPeers.model", [](roompbt::Rng& rng, size_t, std::string& detail) {
        RoomPendingPeers sut;
        struct ModelEntry {
            juce::String group;
            RoomPendingPeers::PendingPeerStatus::State state;
        };
        std::map<juce::String, ModelEntry> model;
        const size_t ops = rng.genInt<size_t>(1, 64);
        for (size_t i = 0; i < ops; ++i) {
            const int op = rng.genInt(0, 4);
            const juce::String group = (rng.genBool() ? "roomA" : "roomB");
            const juce::String user = juce::String("u") + juce::String(rng.genInt(0, 7));
            if (op == 0) {
                sut.peerPendingJoin(group, user);
                model[user] = {group, RoomPendingPeers::PendingPeerStatus::connecting};
            } else if (op == 1) {
                sut.peerFailedJoin(group, user);
                auto it = model.find(user);
                if (it != model.end() && it->second.state == RoomPendingPeers::PendingPeerStatus::connecting)
                    it->second.state = RoomPendingPeers::PendingPeerStatus::failed;
            } else if (op == 2) {
                sut.peerBlockedJoin(group, user, "127.0.0.1", 10998);
                auto it = model.find(user);
                if (it != model.end())
                    it->second.state = RoomPendingPeers::PendingPeerStatus::blocked;
            } else if (op == 3) {
                sut.peerLeftGroup(group, user);
                model.erase(user);
            } else {
                sut.reset();
                model.clear();
            }
            if (sut.getPendingPeerCount() != static_cast<int>(model.size())) {
                detail = "pending peer count mismatch";
                return false;
            }
        }
        return true;
    });
#else
    std::cout << "SKIP [PBT] RoomPendingPeers.model (Source/RoomPendingPeers.h requires <JuceHeader.h>)\n";
#endif

    // 3. RoomReconnectState — allocateFreshPeerId never returns avoidId or active ID
    runner.forAll("RoomReconnectState.allocateFreshPeerId", [](roompbt::Rng& rng, size_t, std::string& detail) {
        int32_t nextId = rng.genInt<int32_t>(-500, RoomReconnectState::kMaxPeerId + 500);
        const int32_t avoidId = rng.genInt<int32_t>(0, RoomReconnectState::kMaxPeerId);

        std::unordered_set<int32_t> activeSet;
        const size_t activeCount = rng.genInt<size_t>(0, 200);
        for (size_t i = 0; i < activeCount; ++i)
            activeSet.insert(rng.genInt<int32_t>(RoomReconnectState::kMinPeerId, RoomReconnectState::kMaxPeerId));

        // Also stress wrap-around near kMaxPeerId.
        if (rng.chance(1, 3)) {
            nextId = rng.genInt<int32_t>(RoomReconnectState::kMaxPeerId - 5, RoomReconnectState::kMaxPeerId + 2);
            activeSet.insert(RoomReconnectState::kMaxPeerId);
            activeSet.insert(RoomReconnectState::kMinPeerId);
        }

        const auto isActive = [&](int32_t id) { return activeSet.count(id) > 0; };
        const int32_t allocated = RoomReconnectState::allocateFreshPeerId(nextId, avoidId, isActive);
        if (allocated < RoomReconnectState::kMinPeerId || allocated > RoomReconnectState::kMaxPeerId) {
            detail = "allocated ID out of valid range: " + std::to_string(allocated);
            return false;
        }
        if (allocated == avoidId) {
            detail = "allocated ID equaled avoidId=" + std::to_string(avoidId);
            return false;
        }
        if (isActive(allocated)) {
            detail = "allocated ID was already active: " + std::to_string(allocated);
            return false;
        }
        return true;
    });

    // 4. RoomObsTransport::RingBuffer — FIFO order & drop accounting
    runner.forAll("RoomObsTransport.RingBuffer_fifo_and_drops", [](roompbt::Rng& rng, size_t, std::string& detail) {
        AlignedObsStorage storage;
        if (!roomstream::obs::RingBuffer::initialize(storage.bytes.data(), storage.bytes.size(),
                                                     AlignedObsStorage::kCap, roomstream::obs::kChannels,
                                                     roomstream::obs::kSampleRate)) {
            detail = "RingBuffer::initialize failed";
            return false;
        }
        roomstream::obs::RingBuffer rb(storage.bytes.data(), storage.bytes.size());

        std::vector<float> accepted;
        std::vector<float> readOut;
        uint64_t totalWrittenReq = 0;
        uint64_t totalDropped = 0;
        uint64_t totalRead = 0;
        uint32_t seq = 1;

        const size_t steps = rng.genInt<size_t>(1, 64);
        for (size_t s = 0; s < steps; ++s) {
            if (rng.genBool()) {
                const uint32_t req = rng.genInt<uint32_t>(0, 128);
                std::vector<float> in(static_cast<size_t>(req) * roomstream::obs::kChannels);
                for (uint32_t f = 0; f < req; ++f) {
                    in[static_cast<size_t>(f) * 2] = static_cast<float>(seq + f);
                    in[static_cast<size_t>(f) * 2 + 1] = -static_cast<float>(seq + f);
                }
                const uint32_t w = rb.write(in.data(), req);
                totalWrittenReq += req;
                totalDropped += (req - w);
                for (uint32_t f = 0; f < w; ++f) {
                    accepted.push_back(in[static_cast<size_t>(f) * 2]);
                    accepted.push_back(in[static_cast<size_t>(f) * 2 + 1]);
                }
                seq += req;
            } else {
                const uint32_t req = rng.genInt<uint32_t>(0, 128);
                std::vector<float> out(static_cast<size_t>(req) * roomstream::obs::kChannels);
                const uint32_t r = rb.read(out.data(), req);
                totalRead += r;
                for (uint32_t f = 0; f < r; ++f) {
                    readOut.push_back(out[static_cast<size_t>(f) * 2]);
                    readOut.push_back(out[static_cast<size_t>(f) * 2 + 1]);
                }
            }

            if (totalRead + totalDropped + rb.availableToRead() != totalWrittenReq) {
                detail = "accounting invariant broken at step " + std::to_string(s);
                return false;
            }
        }

        // Drain remaining frames.
        std::vector<float> tail(static_cast<size_t>(AlignedObsStorage::kCap) * roomstream::obs::kChannels);
        const uint32_t r = rb.read(tail.data(), AlignedObsStorage::kCap);
        totalRead += r;
        for (uint32_t f = 0; f < r; ++f) {
            readOut.push_back(tail[static_cast<size_t>(f) * 2]);
            readOut.push_back(tail[static_cast<size_t>(f) * 2 + 1]);
        }

        if (totalRead + totalDropped != totalWrittenReq || rb.availableToRead() != 0) {
            detail = "final drain accounting mismatch";
            return false;
        }
        if (readOut != accepted) {
            detail = "FIFO content mismatch";
            return false;
        }
        return true;
    });

    // 5. RoomMultitrackRecorder::StemRingBuffer — FIFO order & drop accounting
    runner.forAll("RoomMultitrackRecorder.StemRingBuffer_fifo", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const size_t cap = rng.genInt<size_t>(16, 256);
        roomrecorder::StemRingBuffer ring;
        ring.prepare(2, cap);

        std::vector<float> expL, expR, gotL, gotR;
        uint64_t requestedTotal = 0;
        uint64_t readTotal = 0;
        uint32_t seq = 1;

        const size_t steps = rng.genInt<size_t>(1, 64);
        for (size_t s = 0; s < steps; ++s) {
            if (rng.genBool()) {
                const int n = rng.genInt(0, 96);
                std::vector<float> l(static_cast<size_t>(n)), r(static_cast<size_t>(n));
                for (int i = 0; i < n; ++i) {
                    l[static_cast<size_t>(i)] = static_cast<float>(seq + static_cast<uint32_t>(i));
                    r[static_cast<size_t>(i)] = -static_cast<float>(seq + static_cast<uint32_t>(i));
                }
                const float* chs[2] = {l.data(), r.data()};
                const int pushed = ring.pushPlanar(chs, 2, n);
                requestedTotal += static_cast<uint64_t>(n);
                for (int i = 0; i < pushed; ++i) {
                    expL.push_back(l[static_cast<size_t>(i)]);
                    expR.push_back(r[static_cast<size_t>(i)]);
                }
                seq += static_cast<uint32_t>(n);
            } else {
                const int n = rng.genInt(0, 96);
                std::vector<float> l(static_cast<size_t>(n)), r(static_cast<size_t>(n));
                float* chs[2] = {l.data(), r.data()};
                const int popped = ring.popPlanar(chs, 2, n);
                readTotal += static_cast<uint64_t>(popped);
                for (int i = 0; i < popped; ++i) {
                    gotL.push_back(l[static_cast<size_t>(i)]);
                    gotR.push_back(r[static_cast<size_t>(i)]);
                }
            }

            if (requestedTotal - ring.getDroppedSamples() != readTotal + ring.availableToRead()) {
                detail = "StemRingBuffer accounting mismatch at step " + std::to_string(s);
                return false;
            }
        }

        // Drain rest.
        std::vector<float> l(cap), r(cap);
        float* chs[2] = {l.data(), r.data()};
        const int popped = ring.popPlanar(chs, 2, static_cast<int>(cap));
        readTotal += static_cast<uint64_t>(popped);
        for (int i = 0; i < popped; ++i) {
            gotL.push_back(l[static_cast<size_t>(i)]);
            gotR.push_back(r[static_cast<size_t>(i)]);
        }

        if (gotL != expL || gotR != expR || requestedTotal - ring.getDroppedSamples() != readTotal) {
            detail = "StemRingBuffer final FIFO equality failed";
            return false;
        }
        return true;
    });

    // 6. RoomMultitrackRecorder::MultitrackRecorderEngine — slot reuse across register/unregister & sessions
    runner.forAll(
        "RoomMultitrackRecorder.engine_slot_reuse",
        [](roompbt::Rng& rng, size_t, std::string& detail) {
            roomrecorder::MultitrackRecorderEngine engine;
            std::set<uint64_t> activeKeys;
            const auto makeCfg = []() {
                roomrecorder::StemConfig sc;
                sc.numChannels = 2;
                sc.ringCapacitySamples = 256;
                sc.writeCallback = [](const float* const*, int, int) { return true; };
                return sc;
            };

            const size_t ops = rng.genInt<size_t>(4, 48);
            for (size_t i = 0; i < ops; ++i) {
                const uint64_t key = rng.genInt<uint64_t>(1, 40);
                if (rng.chance(2, 3)) {
                    const bool ok = engine.registerPeerStem(key, makeCfg());
                    const bool expectedOk = (activeKeys.count(key) == 0) &&
                                            (static_cast<int>(activeKeys.size()) < roomrecorder::kMaxPeerStems);
                    if (ok != expectedOk) {
                        detail = "registerPeerStem mismatch for key=" + std::to_string(key);
                        return false;
                    }
                    if (ok)
                        activeKeys.insert(key);
                } else {
                    const bool ok = engine.unregisterPeerStem(key);
                    const bool expectedOk = activeKeys.count(key) > 0;
                    if (ok != expectedOk) {
                        detail = "unregisterPeerStem mismatch for key=" + std::to_string(key);
                        return false;
                    }
                    activeKeys.erase(key);
                }
                if (engine.getActiveStemCount() != static_cast<int>(activeKeys.size())) {
                    detail = "active stem count mismatch before session";
                    return false;
                }
            }

            if (!activeKeys.empty() && engine.beginSession(1)) {
                const uint64_t extraKey = 1001;
                (void)engine.registerPeerStem(extraKey, makeCfg());
                (void)engine.beginBlock();
                engine.commitBlock(64);
                (void)engine.unregisterPeerStem(extraKey);
                engine.endSession();
            } else {
                engine.endSession();
            }

            // Every single one of the kMaxPeerStems slots must be clean and reusable after endSession().
            for (uint64_t k = 1; k <= static_cast<uint64_t>(roomrecorder::kMaxPeerStems); ++k) {
                if (!engine.registerPeerStem(k + 2000, makeCfg())) {
                    detail = "slot leak detected: could not register slot " + std::to_string(k);
                    return false;
                }
            }
            if (engine.getActiveStemCount() != roomrecorder::kMaxPeerStems) {
                detail = "expected all kMaxPeerStems slots filled";
                return false;
            }
            engine.endSession();
            return true;
        },
        60);

    // 7. RoomSharedReverbSync::DestinationDirtyFlag — bounded sync count & clean post-sync state
    runner.forAll("RoomSharedReverbSync.dirty_flag_model", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const bool initialDirty = rng.genBool();
        roomsharedreverb::DestinationDirtyFlag flag(initialDirty);
        size_t markDirtyCount = 0;
        size_t syncCount = 0;
        bool modelDirty = initialDirty;

        const size_t steps = rng.genInt<size_t>(1, 100);
        for (size_t s = 0; s < steps; ++s) {
            if (rng.genBool()) {
                flag.markDirty();
                ++markDirtyCount;
                modelDirty = true;
                if (!flag.isDirty()) {
                    detail = "isDirty() false immediately after markDirty()";
                    return false;
                }
            } else {
                bool ran = false;
                const bool synced = flag.syncIfDirty([&] {
                    ran = true;
                    ++syncCount;
                });
                if (synced != modelDirty || ran != modelDirty) {
                    detail = "syncIfDirty diverged from model at step " + std::to_string(s);
                    return false;
                }
                modelDirty = false;
                if (flag.isDirty()) {
                    detail = "isDirty() true immediately after syncIfDirty()";
                    return false;
                }
            }
            if (syncCount > markDirtyCount + 1) {
                detail = "syncCount exceeded markDirtyCount + 1";
                return false;
            }
        }
        return true;
    });

    // 8. RoomVcaGroup — bounds, mute override, CSV round-trip
    runner.forAll("RoomVcaGroup.bounds_and_csv_roundtrip", [](roompbt::Rng& rng, size_t, std::string& detail) {
        roomvca::VcaBank bank;
        for (int g = 0; g < roomvca::kNumGroups; ++g) {
            const float rawGain = rng.genAdversarialFloat();
            const bool muted = rng.genBool();
            bank.setGain(g, rawGain);
            bank.setMuted(g, muted);

            const float gain = bank.getGain(g);
            if (!std::isfinite(gain) || gain < roomvca::kMinGain || gain > roomvca::kMaxGain) {
                detail = "VCA gain out of bounds";
                return false;
            }
            const float eff = bank.getEffectiveGain(g);
            if (muted && eff != 0.0f) {
                detail = "muted VCA returned non-zero effective gain";
                return false;
            }
            if (!muted && eff != gain) {
                detail = "unmuted VCA effective gain != getGain";
                return false;
            }
        }
        if (bank.getEffectiveGain(roomvca::kUnassigned) != 1.0f) {
            detail = "unassigned VCA effective gain != 1.0f";
            return false;
        }

        const std::string gCsv = bank.serializeGains();
        const std::string mCsv = bank.serializeMutes();
        roomvca::VcaBank restored;
        restored.deserializeGains(gCsv);
        restored.deserializeMutes(mCsv);
        for (int g = 0; g < roomvca::kNumGroups; ++g) {
            if (std::fabs(restored.getGain(g) - bank.getGain(g)) > 1e-4f || restored.isMuted(g) != bank.isMuted(g)) {
                detail = "VCA CSV round-trip mismatch at group " + std::to_string(g);
                return false;
            }
        }
        return true;
    });

    // 9. RoomSharedAuxBus — gain clamps, percent conversion, label sanitization, routing rules
    runner.forAll("RoomSharedAuxBus.clamps_and_routing", [](roompbt::Rng& rng, size_t, std::string& detail) {
        const float rawSend = rng.genAdversarialFloat();
        const float rawRet = rng.genAdversarialFloat();
        const float sg = roomsharedaux::clampSendGain(rawSend);
        const float rg = roomsharedaux::clampReturnGain(rawRet);
        if (!std::isfinite(sg) || sg < roomsharedaux::kMinSendGain || sg > roomsharedaux::kMaxSendGain ||
            !std::isfinite(rg) || rg < roomsharedaux::kMinReturnGain || rg > roomsharedaux::kMaxReturnGain) {
            detail = "aux gain clamp out of bounds";
            return false;
        }
        const float pct = roomsharedaux::linearToPercent(rawSend);
        const float back = roomsharedaux::percentToLinear(pct);
        if (std::fabs(back - sg) > 1e-4f) {
            detail = "linear/percent round-trip mismatch";
            return false;
        }
        const std::string label = roomsharedaux::sanitizeLabel(rng.genAdversarialString(20), "AUX");
        if (label.empty() || label.size() > roomsharedaux::kMaxLabelLength) {
            detail = "sanitized label length invalid";
            return false;
        }

        roomsharedaux::BusRuntimeState st;
        st.bypassed = rng.genBool();
        st.muted = rng.genBool();
        st.soloed = rng.genBool();
        st.hasPlugins = rng.genBool();
        st.anySendActive = rng.genBool();
        st.anySoloActive = rng.genBool();
        st.returnGain = rawRet;
        if (roomsharedaux::shouldOutputReturn(st) && !roomsharedaux::shouldProcessBus(st)) {
            detail = "shouldOutputReturn true while shouldProcessBus false";
            return false;
        }
        return true;
    });

    // 10. RoomMixSnapshot — XML round-trip & malformed input safety
    runner.forAll("RoomMixSnapshot.xml_roundtrip", [](roompbt::Rng& rng, size_t, std::string& detail) {
        roommixsnapshot::MixSnapshotData snap;
        snap.version = rng.genInt(1, 10);
        snap.name = genSafeToken(rng, 1, 20);
        snap.roomHint = genSafeToken(rng, 0, 16);
        snap.savedAtEpochMs = rng.genInt<int64_t>(0, 2000000000000LL);

        snap.self.streamGain = rng.genFloat(0.0f, 2.0f);
        snap.self.streamPan = rng.genFloat(-1.0f, 1.0f);
        snap.self.streamMuted = rng.genBool();
        snap.self.streamAudition = rng.genBool();
        snap.self.streamVcaGroup = rng.genInt(-1, roommixsnapshot::kNumVcaGroups - 1);
        snap.self.sharedAux2SendGain = rng.genFloat(0.0f, 2.0f);

        snap.buses.sharedReverbLevel = rng.genFloat(0.0f, 1.0f);
        snap.buses.sharedReverbHearEnabled = rng.genBool();
        snap.buses.sharedReverbSendMuted = rng.genBool();
        snap.buses.sharedReverbBypassed = rng.genBool();
        snap.buses.sharedReverbPreFader = rng.genBool();
        snap.buses.sharedAux2ReturnGain = rng.genFloat(0.0f, 2.0f);
        snap.buses.sharedAux2Muted = rng.genBool();
        snap.buses.sharedAux2Soloed = rng.genBool();
        snap.buses.sharedAux2Bypassed = rng.genBool();
        snap.buses.sharedAux2ToMonitor = rng.genBool();
        snap.buses.sharedAux2ToStream = rng.genBool();

        for (int i = 0; i < roommixsnapshot::kNumVcaGroups; ++i) {
            snap.vca.gains[static_cast<size_t>(i)] = rng.genFloat(0.0f, 2.0f);
            snap.vca.mutes[static_cast<size_t>(i)] = rng.genBool();
        }

        const size_t numPeers = rng.genInt<size_t>(0, 6);
        for (size_t i = 0; i < numPeers; ++i) {
            roommixsnapshot::PeerMixEntry peer;
            peer.userName = genSafeToken(rng, 1, 14) + "_" + std::to_string(i);
            peer.levelGain = rng.genFloat(0.0f, 2.0f);
            peer.pan = rng.genFloat(-1.0f, 1.0f);
            peer.muted = rng.genBool();
            peer.soloed = rng.genBool();
            peer.sharedReverbTapMode = rng.genInt(0, 2);
            peer.sharedAux2SendGain = rng.genFloat(0.0f, 2.0f);
            peer.vcaGroup = rng.genInt(-1, roommixsnapshot::kNumVcaGroups - 1);
            snap.peers.push_back(std::move(peer));
        }

        const std::string xml = roommixsnapshot::serializeXml(snap);
        roommixsnapshot::MixSnapshotData parsed;
        if (!roommixsnapshot::deserializeXml(xml, parsed)) {
            detail = "deserializeXml failed on valid snapshot";
            return false;
        }
        // serializeXml uses precision(6), so compare with 1e-4 tolerance.
        auto close = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
        if (parsed.version != snap.version || parsed.name != snap.name || parsed.roomHint != snap.roomHint ||
            parsed.savedAtEpochMs != snap.savedAtEpochMs || !close(parsed.self.streamGain, snap.self.streamGain) ||
            !close(parsed.self.streamPan, snap.self.streamPan) || parsed.self.streamMuted != snap.self.streamMuted ||
            parsed.self.streamAudition != snap.self.streamAudition ||
            parsed.self.streamVcaGroup != snap.self.streamVcaGroup ||
            !close(parsed.self.sharedAux2SendGain, snap.self.sharedAux2SendGain) ||
            !close(parsed.buses.sharedReverbLevel, snap.buses.sharedReverbLevel) ||
            parsed.buses.sharedReverbHearEnabled != snap.buses.sharedReverbHearEnabled ||
            parsed.buses.sharedReverbSendMuted != snap.buses.sharedReverbSendMuted ||
            parsed.buses.sharedReverbBypassed != snap.buses.sharedReverbBypassed ||
            parsed.buses.sharedReverbPreFader != snap.buses.sharedReverbPreFader ||
            !close(parsed.buses.sharedAux2ReturnGain, snap.buses.sharedAux2ReturnGain) ||
            parsed.buses.sharedAux2Muted != snap.buses.sharedAux2Muted ||
            parsed.buses.sharedAux2Soloed != snap.buses.sharedAux2Soloed ||
            parsed.buses.sharedAux2Bypassed != snap.buses.sharedAux2Bypassed ||
            parsed.buses.sharedAux2ToMonitor != snap.buses.sharedAux2ToMonitor ||
            parsed.buses.sharedAux2ToStream != snap.buses.sharedAux2ToStream ||
            parsed.peers.size() != snap.peers.size()) {
            detail = "MixSnapshot round-trip mismatch";
            return false;
        }
        for (int i = 0; i < roommixsnapshot::kNumVcaGroups; ++i) {
            if (!close(parsed.vca.gains[static_cast<size_t>(i)], snap.vca.gains[static_cast<size_t>(i)]) ||
                parsed.vca.mutes[static_cast<size_t>(i)] != snap.vca.mutes[static_cast<size_t>(i)]) {
                detail = "MixSnapshot VCA round-trip mismatch";
                return false;
            }
        }
        for (size_t i = 0; i < snap.peers.size(); ++i) {
            const auto& a = snap.peers[i];
            const auto& b = parsed.peers[i];
            if (a.userName != b.userName || !close(a.levelGain, b.levelGain) || !close(a.pan, b.pan) ||
                a.muted != b.muted || a.soloed != b.soloed || a.sharedReverbTapMode != b.sharedReverbTapMode ||
                !close(a.sharedAux2SendGain, b.sharedAux2SendGain) || a.vcaGroup != b.vcaGroup) {
                detail = "MixSnapshot peer round-trip mismatch at " + std::to_string(i);
                return false;
            }
        }
        return true;
    });

    return runner.finish("test_room_pbt_stateful");
}
