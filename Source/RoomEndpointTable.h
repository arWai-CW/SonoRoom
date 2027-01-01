// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace roomnet
{

struct EndpointKey {
    uint8_t addr[16]{};
    uint16_t port = 0;
    uint8_t family = 0; // 1 = IPv4, 2 = IPv6
    uint8_t reserved = 0;

    bool operator==(const EndpointKey& o) const noexcept
    {
        return family == o.family && port == o.port && std::memcmp(addr, o.addr, sizeof(addr)) == 0;
    }
};

struct EndpointKeyHash {
    size_t operator()(const EndpointKey& k) const noexcept
    {
        uint64_t h1 = 0;
        uint64_t h2 = 0;
        std::memcpy(&h1, k.addr, 8);
        std::memcpy(&h2, k.addr + 8, 8);
        size_t h = std::hash<uint64_t>{}(h1) ^ (std::hash<uint64_t>{}(h2) * 0x9e3779b97f4a7c15ULL);
        h ^= std::hash<uint32_t>{}((static_cast<uint32_t>(k.port) << 8) | k.family) + 0x9e3779b9U + (h << 6) + (h >> 2);
        return h;
    }
};

struct EndpointTableConfig {
    size_t maxUnassociatedEndpoints = 256;
    int64_t idleTimeoutMs = 60000;
    int64_t cleanupIntervalMs = 15000;
};

// Bounded table for EndpointState entries indexed by raw IP:port and relayId.
// Caller is responsible for external synchronization (e.g. mEndpointsLock).
// EndpointT must expose:
//   - std::atomic<int64_t> lastSeenMs
//   - int64_t relayId
//   - EndpointKey addrKey
//   - bool hasAddrKey
template <typename EndpointT> class BoundedEndpointTable
{
public:
    explicit BoundedEndpointTable(EndpointTableConfig config = {}) : config_(config) {}

    const EndpointTableConfig& config() const noexcept { return config_; }

    std::shared_ptr<EndpointT> findByRelayId(int64_t relayId, int64_t nowMs) const
    {
        if (relayId == 0)
            return nullptr;
        auto it = byRelayId_.find(relayId);
        if (it == byRelayId_.end())
            return nullptr;
        it->second->lastSeenMs.store(nowMs, std::memory_order_relaxed);
        return it->second;
    }

    std::shared_ptr<EndpointT> findByAddr(const EndpointKey& key, int64_t nowMs) const
    {
        auto it = byAddr_.find(key);
        if (it == byAddr_.end())
            return nullptr;
        it->second->lastSeenMs.store(nowMs, std::memory_order_relaxed);
        return it->second;
    }

    template <typename ProtectedPred> size_t evictIdle(int64_t nowMs, ProtectedPred&& isProtected)
    {
        size_t evicted = 0;
        size_t writeIdx = 0;
        for (size_t i = 0; i < entries_.size(); ++i) {
            auto& ep = entries_[i];
            const int64_t lastSeen = ep->lastSeenMs.load(std::memory_order_relaxed);
            const bool isIdle = (nowMs >= lastSeen) && ((nowMs - lastSeen) >= config_.idleTimeoutMs);
            if (isIdle && !isProtected(ep.get())) {
                if (ep->relayId != 0) {
                    auto it = byRelayId_.find(ep->relayId);
                    if (it != byRelayId_.end() && it->second.get() == ep.get())
                        byRelayId_.erase(it);
                }
                if (ep->hasAddrKey) {
                    auto it = byAddr_.find(ep->addrKey);
                    if (it != byAddr_.end() && it->second.get() == ep.get())
                        byAddr_.erase(it);
                }
                ++evicted;
                continue;
            }
            if (writeIdx != i)
                entries_[writeIdx] = std::move(ep);
            ++writeIdx;
        }
        entries_.resize(writeIdx);
        lastCleanupMs_ = nowMs;
        hasCleanedUp_ = true;
        return evicted;
    }

    template <typename ProtectedPred> size_t countUnassociated(ProtectedPred&& isProtected) const
    {
        size_t count = 0;
        for (const auto& ep : entries_) {
            if (!isProtected(ep.get()))
                ++count;
        }
        return count;
    }

    template <typename ProtectedPred> bool canInsert(bool isAuthoritative, int64_t nowMs, ProtectedPred&& isProtected)
    {
        bool cleanedThisCall = false;
        if (!hasCleanedUp_) {
            lastCleanupMs_ = nowMs;
            hasCleanedUp_ = true;
        } else if (nowMs >= lastCleanupMs_ && (nowMs - lastCleanupMs_) >= config_.cleanupIntervalMs) {
            evictIdle(nowMs, isProtected);
            cleanedThisCall = true;
        }

        if (isAuthoritative)
            return true;

        if (countUnassociated(isProtected) < config_.maxUnassociatedEndpoints)
            return true;

        if (!cleanedThisCall) {
            evictIdle(nowMs, isProtected);
            if (countUnassociated(isProtected) < config_.maxUnassociatedEndpoints)
                return true;
        }

        return false;
    }

    bool insert(const std::shared_ptr<EndpointT>& ep, int64_t nowMs)
    {
        if (!ep)
            return false;
        ep->lastSeenMs.store(nowMs, std::memory_order_relaxed);
        entries_.push_back(ep);
        if (ep->relayId != 0) {
            byRelayId_[ep->relayId] = ep;
        } else if (ep->hasAddrKey) {
            byAddr_[ep->addrKey] = ep;
        }
        return true;
    }

    void clear()
    {
        entries_.clear();
        byAddr_.clear();
        byRelayId_.clear();
        lastCleanupMs_ = 0;
        hasCleanedUp_ = false;
    }

    size_t size() const noexcept { return entries_.size(); }
    size_t addrIndexSize() const noexcept { return byAddr_.size(); }
    size_t relayIndexSize() const noexcept { return byRelayId_.size(); }
    const std::vector<std::shared_ptr<EndpointT>>& entries() const noexcept { return entries_; }

private:
    EndpointTableConfig config_;
    std::vector<std::shared_ptr<EndpointT>> entries_;
    std::unordered_map<EndpointKey, std::shared_ptr<EndpointT>, EndpointKeyHash> byAddr_;
    std::unordered_map<int64_t, std::shared_ptr<EndpointT>> byRelayId_;
    int64_t lastCleanupMs_ = 0;
    bool hasCleanedUp_ = false;
};

} // namespace roomnet
