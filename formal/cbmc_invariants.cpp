// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Dual-mode bounded model checking / exhaustive boundary invariant harness.
//
// 1. Under CBMC:
//      cbmc --bounds-check --pointer-check --undefined-behavior-check \
//           -ISource formal/cbmc_invariants.cpp
// 2. Standalone C++17 (CI & ASan/UBSan):
//      clang++ -O1 -g -std=c++17 -Wall -Wextra -Werror -ISource \
//              -fsanitize=address,undefined formal/cbmc_invariants.cpp -o /tmp/cbmc_inv
//      /tmp/cbmc_inv

#include "RoomAudioBufferCapacity.h"
#include "RoomLockState.h"
#include "RoomSafetyGuard.h"
#include "RoomStreamBridge.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

#ifdef __CPROVER__
extern "C" {
float nondet_float();
double nondet_double();
int nondet_int();
bool nondet_bool();
}
#define FORMAL_ASSERT(cond, msg) __CPROVER_assert((cond), (msg))
#define FORMAL_ASSUME(cond) __CPROVER_assume((cond))
#else
#define FORMAL_ASSERT(cond, msg)                                                                   \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FORMAL_ASSERT FAILED: " << (msg) << " (" #cond ")\n";                    \
            std::abort();                                                                          \
        }                                                                                          \
    } while (0)
#define FORMAL_ASSUME(cond)                                                                        \
    do {                                                                                           \
        if (!(cond))                                                                               \
            return;                                                                                \
    } while (0)
#endif

namespace
{

void checkSoftLimiterClamp(float thresholdDb, float ceilingDb, bool enabled)
{
    using Limiter = RoomSafetyGuard::SoftLimiter;
    RoomSafetyGuard::SoftLimiterParams in { enabled, thresholdDb, ceilingDb };
    const auto out = Limiter::clampParams(in);

    FORMAL_ASSERT(std::isfinite(out.thresholdDb), "clampParams thresholdDb must be finite");
    FORMAL_ASSERT(std::isfinite(out.ceilingDb), "clampParams ceilingDb must be finite");
    FORMAL_ASSERT(out.ceilingDb >= Limiter::kMinCeilingDb, "ceilingDb >= kMinCeilingDb");
    FORMAL_ASSERT(out.ceilingDb <= Limiter::kMaxCeilingDb, "ceilingDb <= kMaxCeilingDb");
    FORMAL_ASSERT(out.thresholdDb >= Limiter::kMinThresholdDb, "thresholdDb >= kMinThresholdDb");
    FORMAL_ASSERT(out.thresholdDb <= out.ceilingDb - Limiter::kMinHeadroomDb,
                  "thresholdDb <= ceilingDb - kMinHeadroomDb");
    FORMAL_ASSERT(out.enabled == enabled, "clampParams preserves enabled flag");
}

void verifySoftLimiterClampParams()
{
#ifdef __CPROVER__
    checkSoftLimiterClamp(nondet_float(), nondet_float(), nondet_bool());
#else
    using Limiter = RoomSafetyGuard::SoftLimiter;
    const float values[] = {
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::signaling_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
        0.0f,
        -0.0f,
        std::numeric_limits<float>::denorm_min(),
        -std::numeric_limits<float>::denorm_min(),
        std::numeric_limits<float>::min(),
        -std::numeric_limits<float>::min(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::max(),
        Limiter::kMinThresholdDb - 1.0f,
        Limiter::kMinThresholdDb,
        Limiter::kMinThresholdDb + 0.05f,
        Limiter::kMinCeilingDb - 1.0f,
        Limiter::kMinCeilingDb,
        Limiter::kMinCeilingDb + Limiter::kMinHeadroomDb,
        -1.0f,
        -0.2f,
        Limiter::kMaxThresholdDb,
        Limiter::kMaxCeilingDb,
        Limiter::kMaxCeilingDb + 1.0f,
        1e20f,
        -1e20f,
    };
    for (float t : values) {
        for (float c : values) {
            checkSoftLimiterClamp(t, c, false);
            checkSoftLimiterClamp(t, c, true);
        }
    }
#endif
}

struct MockBuffer
{
    int ch = 0;
    int n = 0;
    int getNumChannels() const noexcept { return ch; }
    int getNumSamples() const noexcept { return n; }
};

void checkBufferCapacityBiconditional(int bufCh, int bufN, int reqCh, int reqN)
{
    const MockBuffer buf { bufCh, bufN };
    const bool doesFit = roomaudio::fits(buf, reqCh, reqN);
    const bool needsResize = roomaudio::needsSharedReverbResize(bufCh, bufN, reqCh, reqN);
    FORMAL_ASSERT(doesFit == !needsResize,
                  "fits() and needsSharedReverbResize() must be exact logical negations");
}

void verifyBufferCapacity()
{
#ifdef __CPROVER__
    checkBufferCapacityBiconditional(nondet_int(), nondet_int(), nondet_int(), nondet_int());
#else
    const int dims[] = {
        std::numeric_limits<int>::min(),
        std::numeric_limits<int>::min() + 1,
        -1024,
        -1,
        0,
        1,
        2,
        64,
        256,
        512,
        2048,
        std::numeric_limits<int>::max() - 1,
        std::numeric_limits<int>::max(),
    };
    for (int bc : dims)
        for (int bn : dims)
            for (int rc : dims)
                for (int rn : dims)
                    checkBufferCapacityBiconditional(bc, bn, rc, rn);
#endif
}

void checkStreamBridge(double srcRate, double outRate, int srcBlock, int outBlock)
{
    roomstream::Bridge bridge;
    bridge.prepare(srcRate, outRate, srcBlock, outBlock);

    constexpr int kRenderFrames = 128;
    std::vector<float> inL(kRenderFrames, 0.25f);
    std::vector<float> inR(kRenderFrames, -0.25f);
    std::vector<float> outL(kRenderFrames, 0.0f);
    std::vector<float> outR(kRenderFrames, 0.0f);

    // Push enough blocks to prime and exercise windowed-sinc kernel indexing.
    for (int k = 0; k < 24; ++k)
        (void)bridge.push(inL.data(), inR.data(), kRenderFrames);

    (void)bridge.render(outL.data(), outR.data(), kRenderFrames);
    for (int i = 0; i < kRenderFrames; ++i) {
        FORMAL_ASSERT(std::isfinite(outL[static_cast<std::size_t>(i)]), "render left output finite");
        FORMAL_ASSERT(std::isfinite(outR[static_cast<std::size_t>(i)]), "render right output finite");
    }
}

void verifyStreamBridge()
{
#ifdef __CPROVER__
    checkStreamBridge(nondet_double(), nondet_double(), nondet_int(), nondet_int());
#else
    const double rates[] = {
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        -48000.0,
        0.0,
        std::numeric_limits<double>::denorm_min(),
        1.0,
        8000.0,
        44100.0,
        48000.0,
        96000.0,
        192000.0,
        1e12,
    };
    const int blocks[] = { -64, 0, 1, 64, 128, 512 };
    for (double sr : rates) {
        for (double orate : rates) {
            checkStreamBridge(sr, orate, blocks[3], blocks[3]);
        }
    }
    for (int sb : blocks)
        for (int ob : blocks)
            checkStreamBridge(48000.0, 44100.0, sb, ob);
#endif
}

void checkAllowListBijection(const std::set<std::string>& rawUsers)
{
    std::set<std::string> expectedSanitized;
    for (const auto& u : rawUsers) {
        const std::string clean = roomlock::sanitizeUserName(u);
        if (!clean.empty())
            expectedSanitized.insert(clean);
    }

    const std::string encoded = roomlock::encodeAllowedUsers(rawUsers);
    const std::vector<std::string> decoded = roomlock::decodeAllowedUsers(encoded);
    const std::set<std::string> decodedSet(decoded.begin(), decoded.end());

    FORMAL_ASSERT(decoded.size() == expectedSanitized.size(),
                  "decodeAllowedUsers preserves exact sanitized cardinality (no dupes/phantoms)");
    FORMAL_ASSERT(decodedSet == expectedSanitized,
                  "encode/decodeAllowedUsers is a bijection on sanitized sets");

    for (const auto& user : decoded) {
        FORMAL_ASSERT(!user.empty(), "decoded user must be non-empty");
        FORMAL_ASSERT(user.find(roomlock::kAllowListSeparator) == std::string::npos,
                      "decoded user must not contain separator");
    }
}

void verifyLockAllowListCodec()
{
    const std::string sep(1, roomlock::kAllowListSeparator);
    const std::vector<std::set<std::string>> cases = {
        {},
        { "" },
        { sep },
        { sep + sep },
        { "alice" },
        { "alice", "bob", "carol" },
        { "ali" + sep + "ce", "alice" }, // collides cleanly after sanitization
        { sep + "bob" + sep, "carol" + sep },
        { "a" + sep + "b" + sep + "c", "abc" },
        { "user with spaces", "日本語", "emoji_🎵" },
    };
    for (const auto& c : cases)
        checkAllowListBijection(c);
}

} // namespace

int main()
{
    verifySoftLimiterClampParams();
    verifyBufferCapacity();
    verifyStreamBridge();
    verifyLockAllowListCodec();
#ifndef __CPROVER__
    std::cout << "cbmc_invariants (standalone mode) passed\n";
#endif
    return 0;
}
