// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace roomlock
{

constexpr char kAllowListSeparator = '\x1f';
// Keep revisions well below INT64_MAX so casting to osc::int64 never overflows
// and a peer cannot exhaust the revision space in a single update.
constexpr uint64_t kMaxRevision = 1ULL << 48;
constexpr uint64_t kMaxRevisionStep = 10000ULL;

inline std::string sanitizeUserName(const std::string& name)
{
    std::string out;
    out.reserve(name.size());
    for (char ch : name) {
        if (ch != kAllowListSeparator)
            out.push_back(ch);
    }
    return out;
}

struct LockState {
    bool locked = false;
    std::string hostName;
    uint64_t revision = 0;
    std::set<std::string> allowedUsers;

    bool operator==(const LockState& other) const noexcept
    {
        return locked == other.locked && hostName == other.hostName && revision == other.revision &&
               allowedUsers == other.allowedUsers;
    }

    bool operator!=(const LockState& other) const noexcept { return !(*this == other); }
};

inline std::string encodeAllowedUsers(const std::set<std::string>& users)
{
    std::set<std::string> sanitized;
    for (const auto& user : users) {
        std::string clean = sanitizeUserName(user);
        if (!clean.empty())
            sanitized.insert(std::move(clean));
    }

    std::string out;
    bool first = true;
    for (const auto& user : sanitized) {
        if (!first)
            out.push_back(kAllowListSeparator);
        out += user;
        first = false;
    }
    return out;
}

inline std::vector<std::string> decodeAllowedUsers(const std::string& encoded)
{
    std::vector<std::string> users;
    if (encoded.empty())
        return users;

    size_t start = 0;
    while (start <= encoded.size()) {
        const size_t sep = encoded.find(kAllowListSeparator, start);
        const size_t end = (sep == std::string::npos) ? encoded.size() : sep;
        if (end > start)
            users.push_back(encoded.substr(start, end - start));
        if (sep == std::string::npos)
            break;
        start = sep + 1;
    }
    return users;
}

class RoomLockController
{
public:
    const LockState& state() const noexcept { return state_; }
    bool isLocked() const noexcept { return state_.locked; }
    const std::string& hostName() const noexcept { return state_.hostName; }
    uint64_t revision() const noexcept { return state_.revision; }
    const std::set<std::string>& allowedUsers() const noexcept { return state_.allowedUsers; }

    void lock(const std::string& hostName, const std::vector<std::string>& currentUsers)
    {
        const std::string cleanHost = sanitizeUserName(hostName);
        state_.locked = true;
        state_.hostName = cleanHost;
        incrementRevision();
        state_.allowedUsers.clear();
        if (!cleanHost.empty())
            state_.allowedUsers.insert(cleanHost);
        for (const auto& user : currentUsers) {
            const std::string cleanUser = sanitizeUserName(user);
            if (!cleanUser.empty())
                state_.allowedUsers.insert(cleanUser);
        }
    }

    bool unlock(const std::string& requesterName)
    {
        if (!state_.locked) {
            state_.hostName.clear();
            state_.allowedUsers.clear();
            return true;
        }
        if (!state_.hostName.empty() && requesterName != state_.hostName)
            return false;

        state_.locked = false;
        state_.hostName.clear();
        state_.allowedUsers.clear();
        incrementRevision();
        return true;
    }

    void forceUnlock()
    {
        const bool hadLockState = state_.locked || !state_.hostName.empty() || !state_.allowedUsers.empty();
        state_.locked = false;
        state_.hostName.clear();
        state_.allowedUsers.clear();
        if (hadLockState)
            incrementRevision();
    }

    void reset() { state_ = {}; }

    bool allowUser(const std::string& userName)
    {
        const std::string cleanUser = sanitizeUserName(userName);
        if (cleanUser.empty())
            return false;
        if (!state_.allowedUsers.insert(cleanUser).second)
            return false;
        incrementRevision();
        return true;
    }

    bool handlePeerLeft(const std::string& userName)
    {
        if (state_.locked && !userName.empty() && userName == state_.hostName) {
            forceUnlock();
            return true;
        }
        return false;
    }

    bool isAdmitted(const std::string& userName) const
    {
        if (!state_.locked)
            return true;
        if (!state_.hostName.empty() && userName == state_.hostName)
            return true;
        return state_.allowedUsers.count(userName) > 0;
    }

    bool canToggle(const std::string& localUserName) const
    {
        return !state_.locked || localUserName == state_.hostName;
    }

    bool shouldAcceptRejection(const std::string& localUserName, const std::string& senderUserName,
                               const std::string& announcedHostName, bool senderIsConnectedPeer,
                               bool senderIsKnownGroupEndpoint, bool inInitialJoinWindow) const
    {
        const std::string cleanLocal = sanitizeUserName(localUserName);
        const std::string cleanSender = sanitizeUserName(senderUserName);
        const std::string cleanAnnouncedHost = sanitizeUserName(announcedHostName);

        // Never allow remote rejection packets to kick the active room lock host
        // or a member already admitted into the locked room.
        if (state_.locked && (canToggle(cleanLocal) || isAdmitted(cleanLocal)))
            return false;

        if (cleanAnnouncedHost.empty() || cleanSender.empty())
            return false;

        if (state_.locked && !state_.hostName.empty() && cleanSender != state_.hostName)
            return false;

        if (senderIsConnectedPeer && cleanSender == cleanAnnouncedHost)
            return true;

        if (inInitialJoinWindow && !state_.locked && senderIsKnownGroupEndpoint)
            return true;

        return false;
    }

    bool applyRemoteUpdate(const std::string& senderUserName, bool locked, const std::string& hostName,
                           uint64_t revision, const std::vector<std::string>& allowedUsers)
    {
        const std::string cleanSender = sanitizeUserName(senderUserName);
        if (cleanSender.empty())
            return false;

        if (revision > kMaxRevision)
            return false;
        if (state_.revision > 0 && revision < state_.revision)
            return false;
        if (revision > state_.revision && (revision - state_.revision) > kMaxRevisionStep)
            return false;

        LockState next;
        next.locked = locked;
        next.revision = revision;
        if (locked) {
            const std::string cleanHost = sanitizeUserName(hostName);
            if (cleanHost.empty() || cleanHost != cleanSender)
                return false;
            next.hostName = cleanHost;
            next.allowedUsers.insert(cleanHost);
            for (const auto& user : allowedUsers) {
                const std::string cleanUser = sanitizeUserName(user);
                if (!cleanUser.empty())
                    next.allowedUsers.insert(cleanUser);
            }
        }

        // Host authorization must run before any same-revision tie-breaker: once the room is
        // locked with a known host, no other member may overwrite the host identity, allowlist,
        // or lock state regardless of revision or lexicographic user-name ordering.
        if (state_.locked && !state_.hostName.empty() && cleanSender != state_.hostName)
            return false;

        if (state_.revision > 0 && revision == state_.revision) {
            if (next == state_)
                return false;

            // Join-semilattice tie-breaker for concurrent same-revision updates from the
            // authorized host:
            // 1. Prefer locked == true over locked == false (fail-closed safety).
            // 2. If both locked, the host is already pinned by the authorization check above.
            // 3. If both locked with identical hostName, take the union of allowedUsers.
            if (state_.locked != next.locked) {
                if (!next.locked)
                    return false;
                state_ = std::move(next);
                return true;
            }
            if (!state_.locked)
                return false;
            if (next.hostName != state_.hostName)
                return false;
            bool added = false;
            for (const auto& user : next.allowedUsers) {
                if (state_.allowedUsers.insert(user).second)
                    added = true;
            }
            return added;
        }

        const bool changed = (next.locked != state_.locked) || (next.hostName != state_.hostName) ||
                             (next.allowedUsers != state_.allowedUsers);

        state_ = std::move(next);
        return (revision > 0) ? true : changed;
    }

private:
    void incrementRevision() noexcept
    {
        if (state_.revision < kMaxRevision)
            ++state_.revision;
    }

    LockState state_;
};

struct PendingAdmissionRequest {
    std::string userName;
    double lastAttemptMs = 0.0;
};

class PendingAdmissionQueue
{
public:
    static constexpr size_t kMaxPendingRequests = 64;

    static std::string normalizeUserName(const std::string& raw)
    {
        std::string clean = sanitizeUserName(raw);
        size_t first = 0;
        while (first < clean.size() &&
               (clean[first] == ' ' || clean[first] == '\t' || clean[first] == '\r' || clean[first] == '\n')) {
            ++first;
        }
        size_t last = clean.size();
        while (last > first && (clean[last - 1] == ' ' || clean[last - 1] == '\t' || clean[last - 1] == '\r' ||
                                clean[last - 1] == '\n')) {
            --last;
        }
        return clean.substr(first, last - first);
    }

    bool recordBlockedJoin(const std::string& userName, double timestampMs)
    {
        const std::string normalized = normalizeUserName(userName);
        if (normalized.empty())
            return false;

        for (auto it = items_.begin(); it != items_.end(); ++it) {
            if (it->userName == normalized) {
                items_.erase(it);
                items_.insert(items_.begin(), PendingAdmissionRequest{normalized, timestampMs});
                return true;
            }
        }

        if (items_.size() >= kMaxPendingRequests)
            items_.pop_back();
        items_.insert(items_.begin(), PendingAdmissionRequest{normalized, timestampMs});
        return true;
    }

    bool remove(const std::string& userName)
    {
        const std::string normalized = normalizeUserName(userName);
        if (normalized.empty())
            return false;

        for (auto it = items_.begin(); it != items_.end(); ++it) {
            if (it->userName == normalized) {
                items_.erase(it);
                return true;
            }
        }
        return false;
    }

    void pruneAdmitted(const std::set<std::string>& allowedUsers)
    {
        if (items_.empty() || allowedUsers.empty())
            return;
        for (auto it = items_.begin(); it != items_.end();) {
            if (allowedUsers.count(it->userName) > 0)
                it = items_.erase(it);
            else
                ++it;
        }
    }

    void clear() noexcept { items_.clear(); }
    bool empty() const noexcept { return items_.empty(); }
    size_t size() const noexcept { return items_.size(); }
    const std::vector<PendingAdmissionRequest>& items() const noexcept { return items_; }

private:
    std::vector<PendingAdmissionRequest> items_;
};

} // namespace roomlock
