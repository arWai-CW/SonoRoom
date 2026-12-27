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
    sanitizeNonFiniteBlock(nfPtrs, 2, 4);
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

    return ok ? 0 : 1;
}
