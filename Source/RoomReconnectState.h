// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// SonoRoom: pure C++ state helpers for local peer / room connection rebuilds.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace RoomReconnectState
{
    inline constexpr int32_t kLatencyIdOffset = 20000;
    inline constexpr int32_t kMinPeerId = 1;
    inline constexpr int32_t kMaxPeerId = kLatencyIdOffset - 1;
    inline constexpr int32_t kInvalidPeerId = 0;

    // Allocate a fresh peer ID in [1, 19999], avoiding avoidId and any active ID.
    // nextPeerId is advanced to the candidate after the one returned.
    template <typename IsActiveFn>
    int32_t allocateFreshPeerId(int32_t& nextPeerId, int32_t avoidId, IsActiveFn&& isActiveId)
    {
        int32_t candidate = nextPeerId;
        if (candidate < kMinPeerId || candidate > kMaxPeerId)
            candidate = kMinPeerId;

        for (int32_t tries = 0; tries < kMaxPeerId; ++tries)
        {
            if (candidate != avoidId && !isActiveId(candidate))
            {
                nextPeerId = (candidate >= kMaxPeerId) ? kMinPeerId : candidate + 1;
                return candidate;
            }
            candidate = (candidate >= kMaxPeerId) ? kMinPeerId : candidate + 1;
        }
        return kInvalidPeerId;
    }

    template <typename InsertPtr>
    struct PeerRebuildSnapshot
    {
        InsertPtr receiveInsert {};
        bool recvAllow = true;
        bool soloed = false;
        uint8_t sharedReverbTapMode = 0;
        float sharedAux2SendGain = 0.0f;
        int autosizeBufferMode = 0;
        float fixedBufferTimeMs = 10.0f;
    };

    template <typename InsertPtr>
    class RoomRebuildPreserver
    {
    public:
        using Snapshot = PeerRebuildSnapshot<InsertPtr>;
        using SnapshotMap = std::unordered_map<std::string, Snapshot>;

        void begin(const std::string& room)
        {
            entries.clear();
            roomName = room;
        }

        void save(const std::string& userName, PeerRebuildSnapshot<InsertPtr> snapshot)
        {
            if (userName.empty())
                return;
            entries[userName] = std::move(snapshot);
        }

        std::optional<PeerRebuildSnapshot<InsertPtr>> take(const std::string& room, const std::string& userName)
        {
            if (room != roomName)
                return std::nullopt;
            auto it = entries.find(userName);
            if (it == entries.end())
                return std::nullopt;
            PeerRebuildSnapshot<InsertPtr> snapshot = std::move(it->second);
            entries.erase(it);
            return snapshot;
        }

        void clearIfDifferentRoom(const std::string& room)
        {
            (void) clearIfDifferentRoomAndExtract(room);
        }

        // Removes and returns any entries discarded because the room changed.
        // Destruction of the returned map can therefore happen after the core lock is released.
        SnapshotMap clearIfDifferentRoomAndExtract(const std::string& room)
        {
            if (room != roomName)
                return extractAll();
            return {};
        }

        // Removes and returns all entries, clearing the active room name.
        SnapshotMap extractAll()
        {
            SnapshotMap out;
            out.swap(entries);
            roomName.clear();
            return out;
        }

        void clear()
        {
            entries.clear();
            roomName.clear();
        }

        const std::string& activeRoom() const { return roomName; }
        bool empty() const { return entries.empty(); }

    private:
        std::string roomName;
        std::unordered_map<std::string, PeerRebuildSnapshot<InsertPtr>> entries;
    };

    inline float bufferTimeAfterRebuild(float minimumBufferMs, bool isFixedMode, float fixedBufferMs)
    {
        if (isFixedMode)
            return std::max(minimumBufferMs, fixedBufferMs);
        return minimumBufferMs;
    }

    struct RoomRebuildRetryState
    {
        bool active = false;
        uint64_t generation = 0;
        int nicknameRetryCount = 0;
        static constexpr int maxNicknameRetries = 2;

        uint64_t begin()
        {
            ++generation;
            active = true;
            nicknameRetryCount = 0;
            return generation;
        }

        void cancel()
        {
            ++generation;
            active = false;
            nicknameRetryCount = 0;
        }

        void complete()
        {
            active = false;
            nicknameRetryCount = 0;
        }

        bool isCurrent(uint64_t gen) const
        {
            return active && gen == generation;
        }

        bool canRetryAccessDenied(uint64_t gen) const
        {
            return isCurrent(gen) && nicknameRetryCount < maxNicknameRetries;
        }

        int consumeAccessDeniedRetryDelayMs()
        {
            ++nicknameRetryCount;
            return nicknameRetryCount == 1 ? 400 : 800;
        }
    };
}
