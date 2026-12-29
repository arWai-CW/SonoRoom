// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#pragma once

#include <JuceHeader.h>

#include <map>
#include <utility>

/**
 * Tracks peers that are in the middle of joining the current room, so the
 * room surface can show "Connecting...", "Couldn't connect" or "Blocked"
 * placeholder tiles. Extracted from the legacy PeersContainerView.
 */
class RoomPendingPeers
{
public:
    struct PendingPeerStatus {
        enum State { connecting, failed, blocked };
        String name;
        State state;
    };

    void reset() { mPendingUsers.clear(); }

    void peerPendingJoin(const String& group, const String& user)
    {
        mPendingUsers[{ group, user }] = PendingUserInfo(group, user);
    }

    void peerFailedJoin(const String& group, const String& user)
    {
        auto found = mPendingUsers.find({ group, user });
        if (found != mPendingUsers.end())
            found->second.failed = true;
    }

    void peerBlockedJoin(const String& group, const String& user, const String& address, int port)
    {
        auto found = mPendingUsers.find({ group, user });
        if (found != mPendingUsers.end()) {
            found->second.failed = true;
            found->second.blocked = true;
            found->second.address = address;
            found->second.port = port;
        }
    }

    void peerLeftGroup(const String& group, const String& user) { mPendingUsers.erase({ group, user }); }

    int getPendingPeerCount() const { return (int)mPendingUsers.size(); }

    Array<PendingPeerStatus> getPendingPeers(const String& group) const
    {
        Array<PendingPeerStatus> result;
        for (const auto& entry : mPendingUsers) {
            const auto& peer = entry.second;
            if (peer.group == group)
                result.add(PendingPeerStatus{peer.user, peer.blocked  ? PendingPeerStatus::blocked
                                                        : peer.failed ? PendingPeerStatus::failed
                                                                      : PendingPeerStatus::connecting});
        }
        return result;
    }

private:
    struct PendingUserInfo {
        PendingUserInfo(const String& group_ = {}, const String& user_ = {}) : group(group_), user(user_) {}
        String group;
        String user;
        bool failed = false;
        bool blocked = false;
        String address;
        int port = 0;
    };

    std::map<std::pair<String, String>, PendingUserInfo> mPendingUsers;
};
