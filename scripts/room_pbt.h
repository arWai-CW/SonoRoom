// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: zero-dependency C++17 deterministic Property-Based Testing harness.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace roompbt
{

inline constexpr uint64_t kDefaultSeed = 0x504E4F524F4F4D01ULL;
inline constexpr size_t kDefaultIterations = 300;

struct Config {
    uint64_t seed = kDefaultSeed;
    size_t iterations = kDefaultIterations;
    std::string program = "test_room_pbt";
};

inline bool parseU64(std::string_view text, uint64_t& out) noexcept
{
    if (text.empty())
        return false;
    std::string copy(text);
    char* end = nullptr;
    const unsigned long long val = std::strtoull(copy.c_str(), &end, 0);
    if (end == copy.c_str() || *end != '\0')
        return false;
    out = static_cast<uint64_t>(val);
    return true;
}

inline std::string readEnvVar(const char* name)
{
#ifdef _WIN32
    char* buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) == 0 && buf != nullptr) {
        std::string value(buf);
        std::free(buf);
        return value;
    }
    return {};
#else
    const char* val = std::getenv(name);
    return val != nullptr ? std::string(val) : std::string();
#endif
}

inline Config parseConfig(int argc, char* argv[], size_t defaultIters = kDefaultIterations)
{
    Config cfg;
    cfg.iterations = defaultIters;
    if (argc > 0 && argv != nullptr && argv[0] != nullptr)
        cfg.program = argv[0];

    const std::string envSeed = readEnvVar("SONOROOM_PBT_SEED");
    if (!envSeed.empty()) {
        uint64_t parsed = 0;
        if (parseU64(envSeed, parsed))
            cfg.seed = parsed;
    }

    const std::string envIters = readEnvVar("SONOROOM_PBT_ITERS");
    if (!envIters.empty()) {
        uint64_t parsed = 0;
        if (parseU64(envIters, parsed) && parsed > 0)
            cfg.iterations = static_cast<size_t>(parsed);
    }

    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr)
            continue;
        std::string_view arg(argv[i]);
        constexpr std::string_view kSeedPrefix = "--seed=";
        constexpr std::string_view kItersPrefix = "--iters=";
        if (arg.rfind(kSeedPrefix, 0) == 0) {
            uint64_t parsed = 0;
            if (parseU64(arg.substr(kSeedPrefix.size()), parsed))
                cfg.seed = parsed;
        } else if (arg.rfind(kItersPrefix, 0) == 0) {
            uint64_t parsed = 0;
            if (parseU64(arg.substr(kItersPrefix.size()), parsed) && parsed > 0)
                cfg.iterations = static_cast<size_t>(parsed);
        }
    }

    return cfg;
}

class Rng
{
public:
    explicit Rng(uint64_t seed = kDefaultSeed) noexcept : state_(seed) {}

    uint64_t nextU64() noexcept
    {
        uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    uint32_t nextU32() noexcept { return static_cast<uint32_t>(nextU64() >> 32); }

    bool genBool() noexcept { return (nextU64() & 1ULL) != 0ULL; }

    bool chance(uint32_t numerator, uint32_t denominator) noexcept
    {
        if (denominator == 0)
            return false;
        return (nextU64() % denominator) < numerator;
    }

    template <typename Int> Int genInt(Int lo, Int hi) noexcept
    {
        if (lo >= hi)
            return lo;
        using U = typename std::make_unsigned<Int>::type;
        const U span = static_cast<U>(hi) - static_cast<U>(lo);
        if (span == std::numeric_limits<U>::max())
            return static_cast<Int>(static_cast<U>(nextU64()));
        const U range = span + static_cast<U>(1);
        const U offset = static_cast<U>(nextU64() % static_cast<uint64_t>(range));
        return static_cast<Int>(static_cast<U>(lo) + offset);
    }

    // Uniform in [0.0, 1.0].
    double genUnitDouble() noexcept
    {
        constexpr double kScale = 1.0 / static_cast<double>(1ULL << 53);
        return static_cast<double>(nextU64() >> 11) * kScale;
    }

    float genFloat(float lo, float hi) noexcept
    {
        if (lo >= hi)
            return lo;
        const double t = genUnitDouble();
        return static_cast<float>(static_cast<double>(lo) + t * (static_cast<double>(hi) - static_cast<double>(lo)));
    }

    double genDouble(double lo, double hi) noexcept
    {
        if (lo >= hi)
            return lo;
        const double t = genUnitDouble();
        return lo + t * (hi - lo);
    }

    static float floatFromBits(uint32_t bits) noexcept
    {
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    // Generates floats heavily weighted toward adversarial IEEE-754 edge cases.
    float genAdversarialFloat() noexcept
    {
        const uint32_t bucket = static_cast<uint32_t>(nextU64() % 100);
        if (bucket < 5)
            return std::numeric_limits<float>::quiet_NaN();
        if (bucket < 8)
            return std::numeric_limits<float>::signaling_NaN();
        if (bucket < 13)
            return std::numeric_limits<float>::infinity();
        if (bucket < 18)
            return -std::numeric_limits<float>::infinity();
        if (bucket < 22)
            return 0.0f;
        if (bucket < 26)
            return -0.0f;
        if (bucket < 31)
            return floatFromBits(0x00000001u + (nextU32() % 0x007FFFFFu)); // positive subnormal
        if (bucket < 36)
            return floatFromBits(0x80000001u + (nextU32() % 0x007FFFFFu)); // negative subnormal
        if (bucket < 41)
            return genBool() ? 1.0e20f : -1.0e20f;
        if (bucket < 45)
            return genBool() ? std::numeric_limits<float>::max() : -std::numeric_limits<float>::max();
        if (bucket < 49)
            return genBool() ? std::numeric_limits<float>::min() : -std::numeric_limits<float>::min();
        if (bucket < 62)
            return genFloat(-12.0f, 12.0f);
        if (bucket < 80)
            return genFloat(-1.5f, 1.5f);
        return floatFromBits(nextU32());
    }

    // Generates finite floats across small, audio-range, and extreme magnitudes.
    float genFiniteFloat() noexcept
    {
        const uint32_t bucket = static_cast<uint32_t>(nextU64() % 100);
        if (bucket < 8)
            return genBool() ? 0.0f : -0.0f;
        if (bucket < 14)
            return floatFromBits(0x00000001u + (nextU32() % 0x007FFFFFu));
        if (bucket < 20)
            return floatFromBits(0x80000001u + (nextU32() % 0x007FFFFFu));
        if (bucket < 28)
            return genBool() ? 1.0e20f : -1.0e20f;
        if (bucket < 34)
            return genBool() ? std::numeric_limits<float>::max() : -std::numeric_limits<float>::max();
        if (bucket < 68)
            return genFloat(-2.0f, 2.0f);
        return genFloat(-1000.0f, 1000.0f);
    }

    std::string genAsciiString(size_t minLen, size_t maxLen)
    {
        const size_t len = genInt<size_t>(minLen, maxLen);
        std::string s;
        s.reserve(len);
        for (size_t i = 0; i < len; ++i)
            s.push_back(static_cast<char>(genInt<int>(32, 126)));
        return s;
    }

    std::string genAlnumString(size_t minLen, size_t maxLen)
    {
        static constexpr char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
        constexpr size_t kCount = sizeof(kChars) - 1;
        const size_t len = genInt<size_t>(minLen, maxLen);
        std::string s;
        s.reserve(len);
        for (size_t i = 0; i < len; ++i)
            s.push_back(kChars[nextU64() % kCount]);
        return s;
    }

    // Generates ASCII + UTF-8 strings containing control bytes ('\x1f', '\r', '\n', '\t'),
    // shell/PowerShell metachars, quotes, XML delimiters, Unicode quotes U+2018..U+201B, and CJK.
    std::string genAdversarialString(size_t maxTokens = 24)
    {
        static const char* const kTokens[] = {
            "a",
            "Z",
            "0",
            " ",
            "\t",
            "\r",
            "\n",
            "\x1f",
            "\x01",
            "\x7f",
            "'",
            "\"",
            "$",
            "`",
            ";",
            "|",
            "&",
            "<",
            ">",
            "(",
            ")",
            "{",
            "}",
            "[",
            "]",
            "/",
            "\\",
            ":",
            "*",
            "?",
            ".",
            ",",
            "=",
            "%",
            "!",
            "^",
            "$(id)",
            "`whoami`",
            "&amp;",
            "&quot;",
            "/>",
            "]]>",
            "\xE2\x80\x98",     // U+2018 ‘
            "\xE2\x80\x99",     // U+2019 ’
            "\xE2\x80\x9A",     // U+201A ‚
            "\xE2\x80\x9B",     // U+201B ‛
            "\xE6\xB8\xAC",     // 測
            "\xE8\xA9\xA6",     // 試
            "\xE9\x9F\xB3",     // 音
            "\xE6\xA8\x82",     // 樂
            "\xC3\xA9",         // é
            "\xF0\x9F\x8E\xB5", // 🎵
        };
        constexpr size_t kNumTokens = sizeof(kTokens) / sizeof(kTokens[0]);

        const size_t count = genInt<size_t>(0, maxTokens);
        std::string out;
        out.reserve(count * 3);
        for (size_t i = 0; i < count; ++i) {
            if (chance(1, 8)) {
                out.push_back(static_cast<char>(genInt<int>(1, 127)));
            } else {
                out += kTokens[nextU64() % kNumTokens];
            }
        }
        return out;
    }

    template <typename T, typename GenFn> std::vector<T> genVector(size_t minLen, size_t maxLen, GenFn&& elemGen)
    {
        const size_t len = genInt<size_t>(minLen, maxLen);
        std::vector<T> vec;
        vec.reserve(len);
        for (size_t i = 0; i < len; ++i)
            vec.push_back(elemGen(*this));
        return vec;
    }

    template <typename T> void shuffle(std::vector<T>& vec) noexcept
    {
        for (size_t i = vec.size(); i > 1; --i) {
            const size_t j = static_cast<size_t>(nextU64() % i);
            std::swap(vec[i - 1], vec[j]);
        }
    }

    std::vector<size_t> genPermutation(size_t n)
    {
        std::vector<size_t> perm(n);
        for (size_t i = 0; i < n; ++i)
            perm[i] = i;
        shuffle(perm);
        return perm;
    }

private:
    uint64_t state_;
};

// Shrinks integer `value` toward `target` while `fails(candidate)` remains true.
template <typename Int, typename FailsFn> Int shrinkInt(Int value, Int target, FailsFn&& fails)
{
    Int best = value;
    if (!fails(best))
        return best;
    if (fails(target))
        return target;

    for (int step = 0; step < 64 && best != target; ++step) {
        // Compute midpoint safely without overflow.
        const auto diff = (best > target) ? static_cast<uint64_t>(best) - static_cast<uint64_t>(target)
                                          : static_cast<uint64_t>(target) - static_cast<uint64_t>(best);
        if (diff <= 1)
            break;
        const Int mid = (best > target) ? static_cast<Int>(static_cast<uint64_t>(target) + diff / 2)
                                        : static_cast<Int>(static_cast<uint64_t>(best) + diff / 2);
        if (mid == best || mid == target)
            break;
        if (fails(mid))
            best = mid;
        else
            target = mid;
    }
    return best;
}

// Shrinks vector `vec` by trying empty, halving chunks, and dropping single elements.
template <typename T, typename FailsFn> std::vector<T> shrinkVector(const std::vector<T>& vec, FailsFn&& fails)
{
    std::vector<T> best = vec;
    if (best.empty() || !fails(best))
        return best;

    std::vector<T> empty;
    if (fails(empty))
        return empty;

    size_t chunk = best.size() / 2;
    while (chunk > 0 && best.size() > 1) {
        bool shrunk = false;
        for (size_t start = 0; start < best.size(); start += chunk) {
            std::vector<T> candidate;
            candidate.reserve(best.size());
            const size_t end = std::min(best.size(), start + chunk);
            for (size_t i = 0; i < start; ++i)
                candidate.push_back(best[i]);
            for (size_t i = end; i < best.size(); ++i)
                candidate.push_back(best[i]);
            if (candidate.size() < best.size() && fails(candidate)) {
                best = std::move(candidate);
                shrunk = true;
                break;
            }
        }
        if (!shrunk)
            chunk /= 2;
    }
    return best;
}

inline std::string escapeForLog(std::string_view input)
{
    std::ostringstream oss;
    oss << '"';
    for (unsigned char ch : input) {
        if (ch == '\\')
            oss << "\\\\";
        else if (ch == '"')
            oss << "\\\"";
        else if (ch == '\n')
            oss << "\\n";
        else if (ch == '\r')
            oss << "\\r";
        else if (ch == '\t')
            oss << "\\t";
        else if (ch >= 0x20 && ch < 0x7f)
            oss << static_cast<char>(ch);
        else
            oss << "\\x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(ch) << std::dec;
    }
    oss << '"';
    return oss.str();
}

struct FailureInfo {
    std::string detail;
};

class Runner
{
public:
    explicit Runner(Config config) : config_(std::move(config)), start_(std::chrono::steady_clock::now()) {}

    const Config& config() const noexcept { return config_; }

    // Runs `prop(rng, iter, failureDetail)` for `iters` iterations (defaults to config_.iterations).
    // Returns true if all iterations passed.
    template <typename PropFn> bool forAll(std::string_view name, PropFn&& prop, size_t iters = 0)
    {
        const size_t count = (iters > 0) ? iters : config_.iterations;
        ++properties_;
        const uint64_t propSeed = deriveSeed(config_.seed, properties_, name);
        Rng rng(propSeed);

        for (size_t i = 0; i < count; ++i) {
            std::string detail;
            const bool ok = prop(rng, i, detail);
            ++totalIterations_;
            if (!ok) {
                ++failures_;
                std::cerr << "FAIL [PBT] property=" << name << "\n"
                          << "  seed=" << config_.seed << " (prop_seed=0x" << std::hex << propSeed << std::dec << ")\n"
                          << "  iter=" << i << "/" << count << "\n"
                          << "  counterexample: " << (detail.empty() ? "(no detail)" : detail) << "\n"
                          << "  replay: SONOROOM_PBT_SEED=" << config_.seed << " " << config_.program << "\n"
                          << "  replay: " << config_.program << " --seed=" << config_.seed << " --iters=" << count
                          << "\n";
                return false;
            }
        }

        std::cout << "PASS [PBT] " << name << " (" << count << " iters)\n";
        return true;
    }

    int finish(std::string_view suiteName) const
    {
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_).count();
        std::cout << suiteName << ": " << (properties_ - failures_) << "/" << properties_ << " properties passed, "
                  << totalIterations_ << " total iterations, " << elapsedMs << " ms (seed=" << config_.seed << ")\n";
        return failures_ == 0 ? 0 : 1;
    }

private:
    static uint64_t deriveSeed(uint64_t baseSeed, size_t index, std::string_view name) noexcept
    {
        uint64_t h = baseSeed ^ (static_cast<uint64_t>(index) * 0x9E3779B97F4A7C15ULL);
        for (unsigned char ch : name) {
            h ^= static_cast<uint64_t>(ch);
            h *= 0x100000001B3ULL;
        }
        return h;
    }

    Config config_;
    std::chrono::steady_clock::time_point start_;
    size_t properties_ = 0;
    size_t totalIterations_ = 0;
    size_t failures_ = 0;
};

} // namespace roompbt
