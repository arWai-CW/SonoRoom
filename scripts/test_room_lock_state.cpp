// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomLockState.h"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

int main()
{
    using namespace roomlock;

    RoomLockController ctrl;

    // 1. Default unlocked state admits anyone and allows toggling.
    assert(!ctrl.isLocked());
    assert(ctrl.revision() == 0);
    assert(ctrl.isAdmitted("Alice"));
    assert(ctrl.isAdmitted("Bob"));
    assert(ctrl.canToggle("Alice"));
    assert(ctrl.unlock("anyone"));
    assert(ctrl.revision() == 0);

    // 2. Locking sets host, increments revision, builds allowlist.
    ctrl.lock("Alice", {"Bob", "Carol", ""});
    assert(ctrl.isLocked());
    assert(ctrl.hostName() == "Alice");
    assert(ctrl.revision() == 1);
    assert(ctrl.isAdmitted("Alice"));
    assert(ctrl.isAdmitted("Bob"));
    assert(ctrl.isAdmitted("Carol"));
    assert(!ctrl.isAdmitted("Dave"));
    assert(ctrl.canToggle("Alice"));
    assert(!ctrl.canToggle("Bob"));

    // 3. Non-host cannot unlock; host can unlock.
    assert(!ctrl.unlock("Bob"));
    assert(ctrl.isLocked());
    assert(ctrl.revision() == 1);

    // 4. Mid-session allowUser adds user and increments revision only when newly added.
    assert(ctrl.allowUser("Dave"));
    assert(ctrl.revision() == 2);
    assert(ctrl.isAdmitted("Dave"));
    assert(!ctrl.allowUser("Dave"));
    assert(ctrl.revision() == 2);
    assert(!ctrl.allowUser(""));
    assert(ctrl.revision() == 2);

    // 5. Host unlock clears state and increments revision.
    assert(ctrl.unlock("Alice"));
    assert(!ctrl.isLocked());
    assert(ctrl.hostName().empty());
    assert(ctrl.allowedUsers().empty());
    assert(ctrl.revision() == 3);
    assert(ctrl.isAdmitted("Eve"));
    assert(ctrl.canToggle("Bob"));

    // 6. Host leaving auto-unlocks to prevent orphaned deadlock.
    ctrl.lock("Alice", {"Bob"});
    assert(ctrl.isLocked());
    const uint64_t lockedRev = ctrl.revision();
    assert(!ctrl.handlePeerLeft("Bob"));
    assert(ctrl.isLocked());
    assert(ctrl.handlePeerLeft("Alice"));
    assert(!ctrl.isLocked());
    assert(ctrl.hostName().empty());
    assert(ctrl.allowedUsers().empty());
    assert(ctrl.revision() == lockedRev + 1);

    // 7. Monotonic revision guard for remote updates.
    ctrl.reset();
    assert(ctrl.revision() == 0);

    // Initial remote state at revision 0 is accepted when it changes state.
    assert(ctrl.applyRemoteUpdate(true, "Host", 0, {"Peer1"}));
    assert(ctrl.isLocked());
    assert(ctrl.hostName() == "Host");
    assert(ctrl.isAdmitted("Peer1"));
    assert(!ctrl.isAdmitted("Intruder"));
    // Duplicate revision 0 with identical state returns false.
    assert(!ctrl.applyRemoteUpdate(true, "Host", 0, {"Peer1"}));

    // Higher revision accepted.
    assert(ctrl.applyRemoteUpdate(true, "Host", 5, {"Peer1", "Peer2"}));
    assert(ctrl.revision() == 5);
    assert(ctrl.isAdmitted("Peer2"));

    // Stale and duplicate revisions rejected.
    assert(!ctrl.applyRemoteUpdate(false, "", 5, {}));
    assert(!ctrl.applyRemoteUpdate(false, "", 3, {}));
    assert(ctrl.isLocked());
    assert(ctrl.revision() == 5);

    // Newer unlock accepted.
    assert(ctrl.applyRemoteUpdate(false, "", 6, {}));
    assert(!ctrl.isLocked());
    assert(ctrl.revision() == 6);
    assert(ctrl.allowedUsers().empty());

    // 8. Empty hostName unlock fallback.
    ctrl.lock("", {"Guest"});
    assert(ctrl.isLocked());
    assert(ctrl.unlock("Anyone"));
    assert(!ctrl.isLocked());

    // 9. allowedUsers encode/decode round-trip.
    std::set<std::string> users = {"Alice", "Bob Smith", "小陳 (Host)", "user:123"};
    const auto encoded = encodeAllowedUsers(users);
    const auto decoded = decodeAllowedUsers(encoded);
    std::set<std::string> roundTripped(decoded.begin(), decoded.end());
    assert(roundTripped == users);
    assert(decodeAllowedUsers("").empty());
    assert(encodeAllowedUsers({}).empty());

    // 10. Split-brain tie-breaker converges across any delivery permutation at same revision.
    {
        RoomLockController nodeA, nodeB;
        nodeA.lock("Alice", {"Bob"});
        nodeB.lock("Bob", {"Carol"});
        assert(nodeA.revision() == 1 && nodeB.revision() == 1);

        // Exchange concurrent rev-1 locks in opposite orders.
        nodeA.applyRemoteUpdate(nodeB.isLocked(), nodeB.hostName(), nodeB.revision(),
                                std::vector<std::string>(nodeB.allowedUsers().begin(), nodeB.allowedUsers().end()));
        nodeB.applyRemoteUpdate(true, "Alice", 1, {"Alice", "Bob"});
        assert(nodeA.state() == nodeB.state());
        assert(nodeA.hostName() == "Alice");
        assert(nodeA.isLocked());

        // Same-revision locked beats unlocked (fail-closed) regardless of order.
        RoomLockController lockedNode, unlockedNode;
        assert(lockedNode.applyRemoteUpdate(true, "Zoe", 2, {"Zoe"}));
        assert(!lockedNode.applyRemoteUpdate(false, "", 2, {}));
        assert(lockedNode.isLocked() && lockedNode.hostName() == "Zoe");

        assert(unlockedNode.applyRemoteUpdate(false, "", 2, {}));
        assert(unlockedNode.applyRemoteUpdate(true, "Zoe", 2, {"Zoe"}));
        assert(unlockedNode.state() == lockedNode.state());

        // Same-revision same-host merges allowedUsers (commutative & associative union).
        RoomLockController m1, m2;
        assert(m1.applyRemoteUpdate(true, "Alice", 3, {"Alice", "Bob"}));
        assert(m1.applyRemoteUpdate(true, "Alice", 3, {"Alice", "Carol"}));
        assert(m2.applyRemoteUpdate(true, "Alice", 3, {"Alice", "Carol"}));
        assert(m2.applyRemoteUpdate(true, "Alice", 3, {"Alice", "Bob"}));
        assert(m1.state() == m2.state());
        assert(m1.isAdmitted("Bob") && m1.isAdmitted("Carol"));
        assert(!m1.applyRemoteUpdate(true, "Alice", 3, {"Bob"})); // idempotent

        // Three-way concurrent update permutation check (U1, U2, U3).
        const auto runOrder = [](const std::vector<LockState>& order) {
            RoomLockController c;
            for (const auto& s : order) {
                c.applyRemoteUpdate(s.locked, s.hostName, s.revision,
                                    std::vector<std::string>(s.allowedUsers.begin(), s.allowedUsers.end()));
            }
            return c.state();
        };
        const LockState u1{true, "Alice", 4, {"Alice"}};
        const LockState u2{true, "Alice", 4, {"Alice", "Dave"}};
        const LockState u3{true, "Bob", 4, {"Bob", "Eve"}};
        const LockState expected = runOrder({u1, u2, u3});
        assert(runOrder({u1, u3, u2}) == expected);
        assert(runOrder({u2, u1, u3}) == expected);
        assert(runOrder({u2, u3, u1}) == expected);
        assert(runOrder({u3, u1, u2}) == expected);
        assert(runOrder({u3, u2, u1}) == expected);
        assert(expected.hostName == "Alice" && expected.allowedUsers.count("Dave") == 1 &&
               expected.allowedUsers.count("Eve") == 0);
    }

    // 11. Delimiter injection defense across lock, allowUser, applyRemoteUpdate, and encodeAllowedUsers.
    {
        const std::string injected = std::string("alice") + kAllowListSeparator + "bob";
        RoomLockController sec;
        sec.lock(std::string("host") + kAllowListSeparator + "eve", {injected});
        assert(sec.hostName() == "hosteve");
        assert(!sec.isAdmitted("eve"));
        assert(!sec.isAdmitted("bob"));
        assert(sec.isAdmitted("alicebob"));

        assert(sec.allowUser(std::string("carol") + kAllowListSeparator + "mallory"));
        assert(!sec.isAdmitted("mallory"));
        assert(sec.isAdmitted("carolmallory"));

        assert(!sec.allowUser(std::string(1, kAllowListSeparator)));

        assert(sec.applyRemoteUpdate(true, "hosteve", sec.revision() + 1, {injected, "zoe"}));
        assert(!sec.isAdmitted("bob"));
        assert(sec.isAdmitted("alicebob"));
        assert(sec.isAdmitted("zoe"));

        const std::set<std::string> rawSet = {injected, "alicebob", std::string(1, kAllowListSeparator), "zoe"};
        const auto wire = encodeAllowedUsers(rawSet);
        const auto parsed = decodeAllowedUsers(wire);
        const std::set<std::string> parsedSet(parsed.begin(), parsed.end());
        assert(parsedSet == (std::set<std::string>{"alicebob", "zoe"}));
        assert(parsed.size() == 2);

        // Bijection on sanitized set.
        const auto reencoded = encodeAllowedUsers(parsedSet);
        const auto redecoded = decodeAllowedUsers(reencoded);
        assert(std::set<std::string>(redecoded.begin(), redecoded.end()) == parsedSet);
    }

    std::cout << "test_room_lock_state PASSED\n";
    return 0;
}
