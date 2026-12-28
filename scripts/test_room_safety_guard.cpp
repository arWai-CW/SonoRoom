#include "../Source/RoomSafetyGuard.h"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

int main()
{
    bool ok = true;
    const auto check = [&ok](bool condition, const char* message) {
        if (!condition)
            std::cerr << message << '\n';
        ok &= condition;
    };

    using namespace RoomSafetyGuard;

    // 1. Clean signals below threshold are bit-exact
    check(sanitizeSample(0.0f) == 0.0f, "Zero passes untouched");
    check(sanitizeSample(0.5f) == 0.5f, "Positive linear signal passes bit-exact");
    check(sanitizeSample(-0.85f) == -0.85f, "Negative linear signal passes bit-exact");
    check(sanitizeSample(kLinearThreshold) == kLinearThreshold, "Threshold sample passes bit-exact");

    // 2. Non-finite values become zero and increment counter
    Stats s;
    check(sanitizeSample(std::numeric_limits<float>::quiet_NaN(), &s) == 0.0f, "NaN sanitized to 0");
    check(sanitizeSample(std::numeric_limits<float>::infinity(), &s) == 0.0f, "+Inf sanitized to 0");
    check(sanitizeSample(-std::numeric_limits<float>::infinity(), &s) == 0.0f, "-Inf sanitized to 0");
    check(s.nonFiniteSamples == 3, "Non-finite counter tracks all 3 anomalies");
    check(s.softClippedSamples == 0, "Non-finite samples do not count as soft-clipped");

    // 3. Hot signals are smoothly soft-clipped below ceiling and preserve sign
    const float hotPos = sanitizeSample(4.0f, &s);
    const float hotNeg = sanitizeSample(-100.0f, &s);
    check(hotPos > kLinearThreshold && hotPos <= kSoftCeiling, "Positive overload soft-clipped within ceiling");
    check(hotNeg < -kLinearThreshold && hotNeg >= -kSoftCeiling, "Negative overload soft-clipped within ceiling");
    check(s.softClippedSamples == 2, "Soft-clipped counter tracks overloads");

    // 4. Monotonicity across knee
    const float a = sanitizeSample(0.89f);
    const float b = sanitizeSample(0.92f);
    const float c = sanitizeSample(1.20f);
    const float d = sanitizeSample(3.00f);
    check(a < b && b < c && c < d && d <= kSoftCeiling, "Soft-clipper is strictly monotonic");

    // 5. Block sanitization
    std::array<float, 4> ch0 { 0.25f, std::numeric_limits<float>::quiet_NaN(), 2.5f, -3.0f };
    std::array<float, 4> ch1 { -0.5f, std::numeric_limits<float>::infinity(), 0.5f, 0.0f };
    float* ptrs[2] { ch0.data(), ch1.data() };
    const auto blockStats = sanitizeBlock(ptrs, 2, 4);
    check(blockStats.nonFiniteSamples == 2, "Block sanitization counts NaN/Inf across channels");
    check(blockStats.softClippedSamples == 2, "Block sanitization counts overloads across channels");
    check(ch0[0] == 0.25f && ch0[1] == 0.0f && ch0[2] <= kSoftCeiling && ch0[3] >= -kSoftCeiling,
          "Block ch0 values sanitized properly");
    check(ch1[0] == -0.5f && ch1[1] == 0.0f && ch1[2] == 0.5f,
          "Block ch1 values sanitized properly");

    // 6. Non-finite-only sanitizer zeroes NaN/Inf but keeps finite headroom intact
    std::array<float, 4> nf0 { 0.25f, std::numeric_limits<float>::quiet_NaN(), 2.5f, -3.0f };
    std::array<float, 4> nf1 { -std::numeric_limits<float>::infinity(), 1.5f, 0.0f, 4.0f };
    float* nfPtrs[2] { nf0.data(), nf1.data() };
    const auto nonFinite = sanitizeNonFiniteBlock(nfPtrs, 2, 4);
    check(nonFinite == 2, "Non-finite sanitizer counts NaN/-Inf");
    check(nf0[0] == 0.25f, "Non-finite sanitizer keeps finite sample ch0");
    check(nf0[1] == 0.0f, "Non-finite sanitizer zeroes NaN ch0");
    check(nf0[2] == 2.5f, "Non-finite sanitizer preserves headroom ch0");
    check(nf0[3] == -3.0f, "Non-finite sanitizer preserves negative headroom ch0");
    check(nf1[0] == 0.0f, "Non-finite sanitizer zeroes -Inf ch1");
    check(nf1[1] == 1.5f && nf1[2] == 0.0f && nf1[3] == 4.0f,
          "Non-finite sanitizer leaves finite ch1 untouched");

    // Null/empty arguments are safe no-ops
    sanitizeNonFiniteBlock(nullptr, 2, 4);
    sanitizeNonFiniteBlock(nfPtrs, 0, 4);
    sanitizeNonFiniteBlock(nfPtrs, 2, 0);
    check(nf0[0] == 0.25f && nf1[3] == 4.0f, "Non-finite sanitizer no-op edge cases");

    // 7. SoftLimiter::clampParams bounds and minimum headroom
    {
        auto low = SoftLimiter::clampParams({ true, -99.0f, -99.0f });
        check(low.thresholdDb == SoftLimiter::kMinThresholdDb, "clampParams clamps threshold low");
        check(low.ceilingDb == SoftLimiter::kMinCeilingDb, "clampParams clamps ceiling low");
        check(low.ceilingDb >= low.thresholdDb + SoftLimiter::kMinHeadroomDb,
              "clampParams keeps headroom for low bounds");

        auto high = SoftLimiter::clampParams({ true, 5.0f, 5.0f });
        check(high.thresholdDb == SoftLimiter::kMaxThresholdDb, "clampParams clamps threshold high");
        check(high.ceilingDb == SoftLimiter::kMaxCeilingDb, "clampParams clamps ceiling high");
        check(high.ceilingDb >= high.thresholdDb + SoftLimiter::kMinHeadroomDb,
              "clampParams keeps headroom for high bounds");

        auto tight = SoftLimiter::clampParams({ true, -1.0f, -0.95f });
        check(tight.ceilingDb == -0.95f, "clampParams keeps valid ceiling");
        check(tight.ceilingDb >= tight.thresholdDb + SoftLimiter::kMinHeadroomDb - 1.0e-6f,
              "clampParams pushes threshold down to preserve 0.1 dB headroom");
        check(std::fabs(tight.thresholdDb - (-1.05f)) < 1.0e-5f,
              "clampParams pushes threshold to ceiling - 0.1 dB");
    }

    // 8. SoftLimiter bypass mode leaves > 0 dBFS untouched and reports no GR
    {
        SoftLimiter limiter;
        std::array<float, 3> l0 { 2.5f, -3.0f, 0.1f };
        std::array<float, 3> l1 { -0.2f, 1.5f, 0.0f };
        float* lp[2] { l0.data(), l1.data() };
        const auto res = limiter.processBlock(lp, 2, 3, { false, -1.0f, -0.2f });
        check(res.prePeakLinear == 3.0f, "SoftLimiter bypass reports accurate prePeakLinear");
        check(res.postPeakLinear == 3.0f, "SoftLimiter bypass reports accurate postPeakLinear");
        check(res.maxGainReductionDb == 0.0f, "SoftLimiter bypass reports zero gain reduction");
        check(res.softClippedSamples == 0, "SoftLimiter bypass reports no soft clipping");
        check(l0[0] == 2.5f && l0[1] == -3.0f && l0[2] == 0.1f,
              "SoftLimiter bypass leaves ch0 > 0 dBFS untouched");
        check(l1[0] == -0.2f && l1[1] == 1.5f && l1[2] == 0.0f,
              "SoftLimiter bypass leaves ch1 > 0 dBFS untouched");
    }

    // 9. SoftLimiter custom threshold/ceiling: linear below threshold, smooth compression, ceiling bound
    {
        SoftLimiter limiter;
        const SoftLimiterParams params { true, -6.0f, -1.0f };
        const float thresholdLin = std::pow(10.0f, -6.0f / 20.0f);
        const float ceilingLin = std::pow(10.0f, -1.0f / 20.0f);
        std::array<float, 4> m0 { 0.25f, 0.8f, 100.0f, -0.4f };
        std::array<float, 4> m1 { 0.0f, -0.8f, -100.0f, 0.45f };
        float* mp[2] { m0.data(), m1.data() };
        const auto res = limiter.processBlock(mp, 2, 4, params);
        check(m0[0] == 0.25f && m0[3] == -0.4f && m1[0] == 0.0f && m1[3] == 0.45f,
              "SoftLimiter stays linear below threshold");
        check(m0[1] > thresholdLin && m0[1] < 0.8f, "SoftLimiter smoothly compresses positive sample above threshold");
        check(m1[1] < -thresholdLin && m1[1] > -0.8f, "SoftLimiter smoothly compresses negative sample above threshold");
        check(std::fabs(m0[1]) <= ceilingLin + 1.0e-6f && std::fabs(m0[2]) <= ceilingLin + 1.0e-6f,
              "SoftLimiter never exceeds positive ceiling");
        check(std::fabs(m1[1]) <= ceilingLin + 1.0e-6f && std::fabs(m1[2]) <= ceilingLin + 1.0e-6f,
              "SoftLimiter never exceeds negative ceiling");
        check(std::signbit(m1[1]) && std::signbit(m1[2]), "SoftLimiter preserves negative sign");
        check(res.prePeakLinear == 100.0f, "SoftLimiter reports accurate prePeakLinear");
        check(res.postPeakLinear <= ceilingLin + 1.0e-6f, "SoftLimiter postPeakLinear within ceiling");
        check(res.maxGainReductionDb > 0.0f, "SoftLimiter reports positive maxGainReductionDb");
        check(res.softClippedSamples == 4, "SoftLimiter counts all above-threshold samples");

        // Non-finite samples are zeroed and counted by the limiter too.
        std::array<float, 2> q0 { std::numeric_limits<float>::quiet_NaN(), 0.2f };
        float* qp[1] { q0.data() };
        const auto qres = limiter.processBlock(qp, 1, 2, params);
        check(qres.nonFiniteSamples == 1 && q0[0] == 0.0f, "SoftLimiter zeros and counts non-finite samples");
        check(qres.maxGainReductionDb == 0.0f, "SoftLimiter reports zero GR for clean samples");
    }

    return ok ? 0 : 1;
}
