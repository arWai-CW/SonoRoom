// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace roomlock
{

constexpr char kAllowListSeparator = '\x1f';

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
    std::string out;
    bool first = true;
    for (const auto& user : users) {
        if (user.empty())
            continue;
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
        state_.locked = true;
        state_.hostName = hostName;
        ++state_.revision;
        state_.allowedUsers.clear();
        if (!hostName.empty())
            state_.allowedUsers.insert(hostName);
        for (const auto& user : currentUsers) {
            if (!user.empty())
                state_.allowedUsers.insert(user);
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
        ++state_.revision;
        return true;
    }

    void forceUnlock()
    {
        const bool hadLockState = state_.locked || !state_.hostName.empty() || !state_.allowedUsers.empty();
        state_.locked = false;
        state_.hostName.clear();
        state_.allowedUsers.clear();
        if (hadLockState)
            ++state_.revision;
    }

    void reset() { state_ = {}; }

    bool allowUser(const std::string& userName)
    {
        if (userName.empty())
            return false;
        if (!state_.allowedUsers.insert(userName).second)
            return false;
        ++state_.revision;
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

    bool applyRemoteUpdate(bool locked, const std::string& hostName, uint64_t revision,
                           const std::vector<std::string>& allowedUsers)
    {
        if (state_.revision > 0 && revision <= state_.revision)
            return false;

        LockState next;
        next.locked = locked;
        next.revision = revision;
        if (locked) {
            next.hostName = hostName;
            if (!hostName.empty())
                next.allowedUsers.insert(hostName);
            for (const auto& user : allowedUsers) {
                if (!user.empty())
                    next.allowedUsers.insert(user);
            }
        }

        const bool changed = (next.locked != state_.locked) || (next.hostName != state_.hostName) ||
                             (next.allowedUsers != state_.allowedUsers);

        state_ = std::move(next);
        return (revision > 0) ? true : changed;
    }

private:
    LockState state_;
};

} // namespace roomlock
