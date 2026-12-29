// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>

namespace roomvca
{
constexpr int kNumGroups = 4;
constexpr int kUnassigned = -1;
constexpr float kMinGain = 0.0f;
constexpr float kMaxGain = 2.0f;
constexpr float kMinDb = -60.0f;
constexpr float kMaxDb = 6.0f;

struct GroupMeta
{
    int index;
    const char* label;
    const char* shortName;
    uint32_t argb;
};

inline constexpr std::array<GroupMeta, kNumGroups> kGroupMetas {{
    { 0, "VCA A", "A", 0xffe87d43u }, // warm coral-orange
    { 1, "VCA B", "B", 0xff3ea6ffu }, // studio blue
    { 2, "VCA C", "C", 0xff35c085u }, // emerald green
    { 3, "VCA D", "D", 0xffa675f5u }, // soft violet
}};

inline constexpr bool isValidGroup(int groupIndex) noexcept
{
    return groupIndex >= 0 && groupIndex < kNumGroups;
}

inline constexpr int clampGroupIndex(int groupIndex) noexcept
{
    return isValidGroup(groupIndex) ? groupIndex : kUnassigned;
}

inline const char* groupLabel(int groupIndex) noexcept
{
    return isValidGroup(groupIndex) ? kGroupMetas[static_cast<size_t>(groupIndex)].shortName : "-";
}

inline uint32_t groupColorArgb(int groupIndex) noexcept
{
    return isValidGroup(groupIndex) ? kGroupMetas[static_cast<size_t>(groupIndex)].argb : 0xff5a606bu;
}

inline float clampGain(float linearGain) noexcept
{
    if (!std::isfinite(linearGain))
        return 1.0f;
    return std::clamp(linearGain, kMinGain, kMaxGain);
}

inline float gainToDb(float linearGain) noexcept
{
    if (linearGain <= 1.0e-5f)
        return kMinDb;
    return std::max(kMinDb, 20.0f * std::log10(linearGain));
}

inline float dbToGain(float db) noexcept
{
    if (!std::isfinite(db) || db <= kMinDb)
        return 0.0f;
    return clampGain(std::pow(10.0f, db / 20.0f));
}

// Lock-free, RT-safe bank of 4 VCA groups (A / B / C / D).
// Reads on the audio thread perform only relaxed/acquire atomic loads with
// zero heap allocations and zero locks.
class VcaBank
{
public:
    VcaBank() noexcept
    {
        for (size_t i = 0; i < kNumGroups; ++i) {
            gains[i].store(1.0f, std::memory_order_relaxed);
            mutes[i].store(false, std::memory_order_relaxed);
        }
    }

    void setGain(int groupIndex, float linearGain) noexcept
    {
        if (!isValidGroup(groupIndex))
            return;
        gains[static_cast<size_t>(groupIndex)].store(clampGain(linearGain), std::memory_order_release);
    }

    float getGain(int groupIndex) const noexcept
    {
        if (!isValidGroup(groupIndex))
            return 1.0f;
        return gains[static_cast<size_t>(groupIndex)].load(std::memory_order_acquire);
    }

    void setMuted(int groupIndex, bool muted) noexcept
    {
        if (!isValidGroup(groupIndex))
            return;
        mutes[static_cast<size_t>(groupIndex)].store(muted, std::memory_order_release);
    }

    bool isMuted(int groupIndex) const noexcept
    {
        if (!isValidGroup(groupIndex))
            return false;
        return mutes[static_cast<size_t>(groupIndex)].load(std::memory_order_acquire);
    }

    // Returns effective linear multiplier for a strip assigned to groupIndex.
    // Unassigned strips (-1) always return 1.0f.
    float getEffectiveGain(int groupIndex) const noexcept
    {
        if (!isValidGroup(groupIndex))
            return 1.0f;
        const auto idx = static_cast<size_t>(groupIndex);
        if (mutes[idx].load(std::memory_order_relaxed))
            return 0.0f;
        return gains[idx].load(std::memory_order_relaxed);
    }

    void resetAll() noexcept
    {
        for (size_t i = 0; i < kNumGroups; ++i) {
            gains[i].store(1.0f, std::memory_order_release);
            mutes[i].store(false, std::memory_order_release);
        }
    }

    // Compact CSV serialization: "g0,g1,g2,g3" / "m0,m1,m2,m3"
    std::string serializeGains() const
    {
        std::string out;
        for (int i = 0; i < kNumGroups; ++i) {
            if (i > 0)
                out.push_back(',');
            out += std::to_string(getGain(i));
        }
        return out;
    }

    void deserializeGains(const std::string& csv) noexcept
    {
        size_t start = 0;
        for (int i = 0; i < kNumGroups && start <= csv.size(); ++i) {
            const size_t comma = csv.find(',', start);
            const auto token = comma == std::string::npos ? csv.substr(start) : csv.substr(start, comma - start);
            if (!token.empty()) {
                char* endPtr = nullptr;
                const float val = std::strtof(token.c_str(), &endPtr);
                if (endPtr != token.c_str())
                    setGain(i, val);
            }
            if (comma == std::string::npos)
                break;
            start = comma + 1;
        }
    }

    std::string serializeMutes() const
    {
        std::string out;
        for (int i = 0; i < kNumGroups; ++i) {
            if (i > 0)
                out.push_back(',');
            out.push_back(isMuted(i) ? '1' : '0');
        }
        return out;
    }

    void deserializeMutes(const std::string& csv) noexcept
    {
        size_t start = 0;
        for (int i = 0; i < kNumGroups && start <= csv.size(); ++i) {
            const size_t comma = csv.find(',', start);
            const auto token = comma == std::string::npos ? csv.substr(start) : csv.substr(start, comma - start);
            if (!token.empty())
                setMuted(i, token == "1" || token == "true");
            if (comma == std::string::npos)
                break;
            start = comma + 1;
        }
    }

private:
    static_assert(std::atomic<float>::is_always_lock_free, "VCA gain atomics must be lock-free");
    static_assert(std::atomic<bool>::is_always_lock_free, "VCA mute atomics must be lock-free");

    std::array<std::atomic<float>, kNumGroups> gains {};
    std::array<std::atomic<bool>, kNumGroups> mutes {};
};

} // namespace roomvca
