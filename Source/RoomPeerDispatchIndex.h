// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace roomnet
{

// Non-owning O(1) peer dispatch index protected externally by mCoreLock.
// - All mutators (add, remove, updateId, updateEndpoint, clear) must be called
//   under ScopedWriteLock(mCoreLock) before any removed PeerT is destroyed.
// - All lookups (findById, findByEndpoint, dispatchCompact) are read-only,
//   allocation-free, and safe under ScopedReadLock(mCoreLock).
// - Supports multiple peers sharing the same EndpointT* (e.g., same NAT/localhost).
template <typename PeerT, typename EndpointT> class PeerDispatchIndex
{
public:
    static constexpr int32_t kInvalidId = INT32_MIN;

    void add(PeerT* peer, int32_t ourId, const EndpointT* endpoint)
    {
        if (!peer)
            return;

        if (ourId != kInvalidId)
            byId[ourId] = peer;

        if (endpoint != nullptr) {
            auto& bucket = byEndpoint[endpoint];
            if (std::find(bucket.begin(), bucket.end(), peer) == bucket.end())
                bucket.push_back(peer);
        }
    }

    void remove(PeerT* peer, int32_t ourId, const EndpointT* endpoint)
    {
        if (!peer)
            return;

        if (ourId != kInvalidId) {
            auto it = byId.find(ourId);
            if (it != byId.end() && it->second == peer)
                byId.erase(it);
        }

        if (endpoint != nullptr)
            removeFromEndpointBucket(peer, endpoint);
    }

    void updateId(PeerT* peer, int32_t oldId, int32_t newId)
    {
        if (!peer || oldId == newId)
            return;

        if (oldId != kInvalidId) {
            auto it = byId.find(oldId);
            if (it != byId.end() && it->second == peer)
                byId.erase(it);
        }

        if (newId != kInvalidId)
            byId[newId] = peer;
    }

    void updateEndpoint(PeerT* peer, const EndpointT* oldEndpoint, const EndpointT* newEndpoint)
    {
        if (!peer || oldEndpoint == newEndpoint)
            return;

        if (oldEndpoint != nullptr)
            removeFromEndpointBucket(peer, oldEndpoint);

        if (newEndpoint != nullptr) {
            auto& bucket = byEndpoint[newEndpoint];
            if (std::find(bucket.begin(), bucket.end(), peer) == bucket.end())
                bucket.push_back(peer);
        }
    }

    void clear() noexcept
    {
        byId.clear();
        byEndpoint.clear();
    }

    PeerT* findById(int32_t id) const noexcept
    {
        if (id == kInvalidId)
            return nullptr;
        auto it = byId.find(id);
        return it != byId.end() ? it->second : nullptr;
    }

    const std::vector<PeerT*>& findByEndpoint(const EndpointT* endpoint) const noexcept
    {
        if (endpoint == nullptr)
            return emptyPeers;
        auto it = byEndpoint.find(endpoint);
        return it != byEndpoint.end() ? it->second : emptyPeers;
    }

    // Dispatches a compact sink packet (id == AOO_ID_NONE) in O(1) by probing
    // peers indexed under `endpoint` first. If no indexed candidate accepts the
    // packet, performs a controlled fallback scan over `allPeers` while skipping
    // peers already probed via `endpoint`.
    template <typename PeerListT, typename TryAcceptFn>
    bool dispatchCompact(const EndpointT* endpoint, const PeerListT& allPeers, TryAcceptFn&& tryAccept) const
    {
        if (endpoint != nullptr) {
            const auto& candidates = findByEndpoint(endpoint);
            for (PeerT* peer : candidates) {
                if (peer && tryAccept(peer))
                    return true;
            }
        }

        for (PeerT* peer : allPeers) {
            if (!peer || (endpoint != nullptr && peer->endpoint == endpoint))
                continue;
            if (tryAccept(peer))
                return true;
        }

        return false;
    }

    size_t idCount() const noexcept { return byId.size(); }
    size_t endpointKeyCount() const noexcept { return byEndpoint.size(); }

    size_t endpointPeerCount() const noexcept
    {
        size_t total = 0;
        for (const auto& entry : byEndpoint)
            total += entry.second.size();
        return total;
    }

    bool empty() const noexcept { return byId.empty() && byEndpoint.empty(); }

private:
    void removeFromEndpointBucket(PeerT* peer, const EndpointT* endpoint)
    {
        auto it = byEndpoint.find(endpoint);
        if (it == byEndpoint.end())
            return;

        auto& bucket = it->second;
        bucket.erase(std::remove(bucket.begin(), bucket.end(), peer), bucket.end());
        if (bucket.empty())
            byEndpoint.erase(it);
    }

    std::unordered_map<int32_t, PeerT*> byId;
    std::unordered_map<const EndpointT*, std::vector<PeerT*>> byEndpoint;
    std::vector<PeerT*> emptyPeers;
};

} // namespace roomnet
