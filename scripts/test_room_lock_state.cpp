// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomLockState.h"
#include <cassert>
#include <iostream>
#include <limits>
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
    assert(ctrl.applyRemoteUpdate("Host", true, "Host", 0, {"Peer1"}));
    assert(ctrl.isLocked());
    assert(ctrl.hostName() == "Host");
    assert(ctrl.isAdmitted("Peer1"));
    assert(!ctrl.isAdmitted("Intruder"));
    // Duplicate revision 0 with identical state returns false.
    assert(!ctrl.applyRemoteUpdate("Host", true, "Host", 0, {"Peer1"}));

    // Higher revision accepted.
    assert(ctrl.applyRemoteUpdate("Host", true, "Host", 5, {"Peer1", "Peer2"}));
    assert(ctrl.revision() == 5);
    assert(ctrl.isAdmitted("Peer2"));

    // Stale and duplicate revisions rejected.
    assert(!ctrl.applyRemoteUpdate("Host", false, "", 5, {}));
    assert(!ctrl.applyRemoteUpdate("Host", false, "", 3, {}));
    assert(ctrl.isLocked());
    assert(ctrl.revision() == 5);

    // Newer unlock accepted.
    assert(ctrl.applyRemoteUpdate("Host", false, "", 6, {}));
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

    // 10. Same-revision tie-breaker: host authorization precedes hostName ordering, while
    //     same-host locked priority and allowedUsers union still converge.
    {
        RoomLockController nodeA, nodeB;
        nodeA.lock("Alice", {"Bob"});
        nodeB.lock("Bob", {"Carol"});
        assert(nodeA.revision() == 1 && nodeB.revision() == 1);

        // Concurrent split-brain rev-1 locks from different hosts are rejected in both directions:
        // a locked room refuses to overwrite its established host, even for a lexicographically
        // smaller name ("Alice" < "Bob").
        assert(!nodeA.applyRemoteUpdate(
            nodeB.hostName(), nodeB.isLocked(), nodeB.hostName(), nodeB.revision(),
            std::vector<std::string>(nodeB.allowedUsers().begin(), nodeB.allowedUsers().end())));
        assert(!nodeB.applyRemoteUpdate("Alice", true, "Alice", 1, {"Alice", "Bob"}));
        assert(nodeA.state() != nodeB.state());
        assert(nodeA.hostName() == "Alice" && nodeA.isLocked());
        assert(nodeB.hostName() == "Bob" && nodeB.isLocked());
        assert(nodeA.isAdmitted("Bob") && !nodeA.isAdmitted("Carol"));
        assert(nodeB.isAdmitted("Carol") && nodeB.isAdmitted("Bob"));

        // Same-revision locked beats unlocked (fail-closed) regardless of order.
        RoomLockController lockedNode, unlockedNode;
        assert(lockedNode.applyRemoteUpdate("Zoe", true, "Zoe", 2, {"Zoe"}));
        assert(!lockedNode.applyRemoteUpdate("Zoe", false, "", 2, {}));
        assert(lockedNode.isLocked() && lockedNode.hostName() == "Zoe");

        assert(unlockedNode.applyRemoteUpdate("Zoe", false, "", 2, {}));
        assert(unlockedNode.applyRemoteUpdate("Zoe", true, "Zoe", 2, {"Zoe"}));
        assert(unlockedNode.state() == lockedNode.state());

        // Same-revision same-host merges allowedUsers (commutative & associative union).
        RoomLockController m1, m2;
        assert(m1.applyRemoteUpdate("Alice", true, "Alice", 3, {"Alice", "Bob"}));
        assert(m1.applyRemoteUpdate("Alice", true, "Alice", 3, {"Alice", "Carol"}));
        assert(m2.applyRemoteUpdate("Alice", true, "Alice", 3, {"Alice", "Carol"}));
        assert(m2.applyRemoteUpdate("Alice", true, "Alice", 3, {"Alice", "Bob"}));
        assert(m1.state() == m2.state());
        assert(m1.isAdmitted("Bob") && m1.isAdmitted("Carol"));
        assert(!m1.applyRemoteUpdate("Alice", true, "Alice", 3, {"Bob"})); // idempotent

        // Three-way concurrent update permutation check from the same authorized host (U1, U2, U3).
        const auto runOrder = [](const std::vector<LockState>& order) {
            RoomLockController c;
            for (const auto& s : order) {
                c.applyRemoteUpdate(s.hostName, s.locked, s.hostName, s.revision,
                                    std::vector<std::string>(s.allowedUsers.begin(), s.allowedUsers.end()));
            }
            return c.state();
        };
        const LockState u1{true, "Alice", 4, {"Alice"}};
        const LockState u2{true, "Alice", 4, {"Alice", "Dave"}};
        const LockState u3{true, "Alice", 4, {"Alice", "Eve"}};
        const LockState expected = runOrder({u1, u2, u3});
        assert(runOrder({u1, u3, u2}) == expected);
        assert(runOrder({u2, u1, u3}) == expected);
        assert(runOrder({u2, u3, u1}) == expected);
        assert(runOrder({u3, u1, u2}) == expected);
        assert(runOrder({u3, u2, u1}) == expected);
        assert(expected.hostName == "Alice" && expected.allowedUsers.count("Dave") == 1 &&
               expected.allowedUsers.count("Eve") == 1);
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

        assert(sec.applyRemoteUpdate("hosteve", true, "hosteve", sec.revision() + 1, {injected, "zoe"}));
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

    // 12. Sender & host authorization, impersonation defense, and revision overflow bounds.
    {
        RoomLockController auth;
        auth.lock("Alice", {"Alice", "Bob"});
        assert(auth.isLocked() && auth.hostName() == "Alice" && auth.revision() == 1);

        // Non-host cannot hijack hostName or overwrite allowlist with a higher revision.
        assert(!auth.applyRemoteUpdate("Mallory", true, "Mallory", 2, {"Mallory"}));
        assert(auth.isLocked() && auth.hostName() == "Alice" && auth.canToggle("Alice") && auth.revision() == 1);
        assert(auth.isAdmitted("Bob") && !auth.isAdmitted("Mallory"));

        // Non-host cannot unlock with a higher revision or exhaust revision space with INT64_MAX.
        const uint64_t maxInt64Rev = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
        assert(!auth.applyRemoteUpdate("Mallory", false, "", 2, {}));
        assert(!auth.applyRemoteUpdate("Mallory", false, "", maxInt64Rev, {}));
        assert(auth.isLocked() && auth.hostName() == "Alice" && auth.revision() == 1);

        // Empty or separator-only sender is always rejected.
        assert(!auth.applyRemoteUpdate("", false, "", 2, {}));
        assert(!auth.applyRemoteUpdate(std::string(1, kAllowListSeparator), false, "", 2, {}));

        // Sender cannot impersonate another user as hostName when locking (both locked & unlocked).
        assert(!auth.applyRemoteUpdate("Mallory", true, "Alice", 2, {"Alice", "Mallory"}));
        RoomLockController unlocked;
        assert(!unlocked.applyRemoteUpdate("Mallory", true, "Alice", 1, {"Alice"}));
        assert(!unlocked.isLocked() && unlocked.revision() == 0);
        assert(!unlocked.applyRemoteUpdate("", true, "Alice", 1, {"Alice"}));

        // Even the legitimate host cannot jump past kMaxRevisionStep or kMaxRevision (INT64_MAX).
        assert(!auth.applyRemoteUpdate("Alice", true, "Alice", maxInt64Rev, {"Alice", "Bob"}));
        assert(!auth.applyRemoteUpdate("Alice", true, "Alice", kMaxRevision + 1, {"Alice", "Bob"}));
        assert(
            !auth.applyRemoteUpdate("Alice", true, "Alice", auth.revision() + kMaxRevisionStep + 1, {"Alice", "Bob"}));
        assert(auth.revision() == 1);

        // Subsequent host lock() remains safely monotonic without overflowing.
        auth.lock("Alice", {"Alice", "Bob", "Carol"});
        assert(auth.revision() == 2 && auth.revision() <= kMaxRevision);
        assert(auth.isAdmitted("Carol"));

        // Legitimate host update within step bound and unlock succeed.
        assert(auth.applyRemoteUpdate("Alice", true, "Alice", 3, {"Alice", "Bob", "Carol", "Dave"}));
        assert(auth.revision() == 3 && auth.isAdmitted("Dave"));
        assert(auth.applyRemoteUpdate("Alice", false, "", 4, {}));
        assert(!auth.isLocked() && auth.revision() == 4);

        // Regression: same-revision takeover by a lexicographically smaller non-host must be rejected
        // before the tie-breaker, at revision == 1 and revision > 1, and cannot unlock the room.
        RoomLockController reg;
        reg.lock("Bob", {"Bob", "Alice"});
        assert(reg.isLocked() && reg.hostName() == "Bob" && reg.revision() == 1);
        assert(!reg.applyRemoteUpdate("!attacker", true, "!attacker", 1, {"!attacker"}));
        assert(!reg.applyRemoteUpdate("Alice", true, "Alice", 1, {"Alice", "Eve"}));
        assert(reg.isLocked() && reg.hostName() == "Bob" && reg.revision() == 1);
        assert(reg.canToggle("Bob") && !reg.canToggle("Alice"));
        assert(reg.isAdmitted("Alice") && !reg.isAdmitted("Eve") && !reg.isAdmitted("!attacker"));

        // Bump to revision 2 and retry same-revision takeover with the smaller name: still rejected.
        assert(reg.allowUser("Carol"));
        assert(reg.revision() == 2);
        assert(!reg.applyRemoteUpdate("Alice", true, "Alice", reg.revision(), {"Alice", "Eve"}));
        assert(reg.hostName() == "Bob");
        assert(reg.canToggle("Bob"));
        assert(reg.allowedUsers() == (std::set<std::string>{"Alice", "Bob", "Carol"}));
        assert(!reg.isAdmitted("Eve"));
        assert(reg.revision() == 2);

        // Subsequent revision + 1 unlock attempt from the non-host is rejected too.
        assert(!reg.applyRemoteUpdate("Alice", false, "", reg.revision() + 1, {}));
        assert(reg.isLocked() && reg.hostName() == "Bob" && reg.revision() == 2);

        // Authorized host can still merge allowedUsers at the same revision after the rejected attempts.
        assert(reg.applyRemoteUpdate("Bob", true, "Bob", reg.revision(), {"Bob", "Dave"}));
        assert(reg.hostName() == "Bob" && reg.isAdmitted("Dave") && reg.revision() == 2);

        // Rev-1 regression with attacker name ordering before the host and rev-0 remote sync still works.
        RoomLockController rev1;
        rev1.lock("Bob", {"Bob"});
        assert(rev1.revision() == 1);
        assert(!rev1.applyRemoteUpdate("!attacker", true, "!attacker", 1, {"!attacker"}));
        assert(rev1.isLocked() && rev1.hostName() == "Bob" && rev1.canToggle("Bob"));

        RoomLockController rev0;
        assert(rev0.applyRemoteUpdate("Host", true, "Host", 0, {"Peer1"}));
        assert(rev0.isLocked() && rev0.hostName() == "Host" && rev0.revision() == 0);
        assert(!rev0.applyRemoteUpdate("Alice", true, "Alice", 0, {"Alice"}));
        assert(rev0.hostName() == "Host" && !rev0.isAdmitted("Alice"));

        // Legacy empty-hostName locked state keeps accepting higher-revision updates (no host to protect).
        RoomLockController legacy;
        legacy.lock("", {"Guest"});
        const uint64_t legacyRev = legacy.revision();
        assert(legacy.isLocked() && legacy.hostName().empty());
        assert(legacy.applyRemoteUpdate("Anyone", false, "", legacyRev + 1, {}));
        assert(!legacy.isLocked() && legacy.revision() == legacyRev + 1);
    }

    // 13. Rejection authorization (rejectedFlag == 1) protects host & admitted members while preserving join denial.
    {
        RoomLockController lockedAsHost;
        lockedAsHost.lock("Alice", {"Alice", "Bob"});
        // Host can never be kicked by any remote rejection packet.
        assert(!lockedAsHost.shouldAcceptRejection("Alice", "Alice", "Alice", true, true, true));
        assert(!lockedAsHost.shouldAcceptRejection("Alice", "Mallory", "Mallory", true, true, true));

        // Admitted member in a locked room cannot be kicked by remote rejection packets.
        RoomLockController lockedAsMember;
        assert(lockedAsMember.applyRemoteUpdate("Alice", true, "Alice", 1, {"Alice", "Bob"}));
        assert(!lockedAsMember.shouldAcceptRejection("Bob", "Mallory", "Alice", true, true, true));
        assert(!lockedAsMember.shouldAcceptRejection("Bob", "Mallory", "Mallory", true, true, false));
        assert(!lockedAsMember.shouldAcceptRejection("Bob", "Alice", "Alice", true, true, false));

        // Unapproved joiner (local state still unlocked):
        RoomLockController joiner;
        // External / unknown endpoint is always rejected, even during initial join window.
        assert(!joiner.shouldAcceptRejection("Eve", "", "Alice", false, false, true));
        assert(!joiner.shouldAcceptRejection("Eve", "Alice", "Alice", false, false, true));
        // Connected host peer in same group is accepted.
        assert(joiner.shouldAcceptRejection("Eve", "Alice", "Alice", true, true, false));
        // Connected non-host peer outside initial join window cannot spoof hostName.
        assert(!joiner.shouldAcceptRejection("Eve", "Mallory", "Alice", true, true, false));
        // Known AOO-reported group member endpoint during initial join window is accepted.
        assert(joiner.shouldAcceptRejection("Eve", "Alice", "Alice", false, true, true));
        assert(joiner.shouldAcceptRejection("Eve", "Bob", "Alice", true, true, true));
        // Outside initial join window, non-connected endpoint is rejected.
        assert(!joiner.shouldAcceptRejection("Eve", "Alice", "Alice", false, true, false));
    }

    // 14. PendingAdmissionQueue deduplication, recency ordering, pruning, removal, sanitization, and capacity bound.
    {
        PendingAdmissionQueue queue;
        assert(queue.empty() && queue.size() == 0);

        // Empty / whitespace / separator-only usernames are ignored.
        assert(!queue.recordBlockedJoin("", 100.0));
        assert(!queue.recordBlockedJoin("   \t\n ", 100.0));
        assert(!queue.recordBlockedJoin(std::string(1, kAllowListSeparator), 100.0));
        assert(queue.empty());

        // Recording two blocked members stores both, most recent first.
        assert(queue.recordBlockedJoin("  Dave ", 1000.0));
        assert(queue.recordBlockedJoin("Eve", 2000.0));
        assert(queue.size() == 2);
        assert(queue.items()[0].userName == "Eve" && queue.items()[0].lastAttemptMs == 2000.0);
        assert(queue.items()[1].userName == "Dave" && queue.items()[1].lastAttemptMs == 1000.0);

        // Duplicate attempt deduplicates by username, updates timestamp, and moves to front.
        assert(queue.recordBlockedJoin("Dave", 3500.0));
        assert(queue.size() == 2);
        assert(queue.items()[0].userName == "Dave" && queue.items()[0].lastAttemptMs == 3500.0);
        assert(queue.items()[1].userName == "Eve" && queue.items()[1].lastAttemptMs == 2000.0);

        // Sanitization strips control separator.
        assert(queue.recordBlockedJoin(std::string("Frank") + kAllowListSeparator + "X", 4000.0));
        assert(queue.size() == 3 && queue.items()[0].userName == "FrankX");

        // pruneAdmitted removes any pending user already in the allowlist.
        queue.pruneAdmitted({"Alice", "Dave"});
        assert(queue.size() == 2);
        assert(queue.items()[0].userName == "FrankX");
        assert(queue.items()[1].userName == "Eve");

        // Explicit remove removes matching user only.
        assert(!queue.remove("NotPresent"));
        assert(queue.remove("  Eve  "));
        assert(queue.size() == 1 && queue.items()[0].userName == "FrankX");

        // Clear empties the queue (used on unlock / leave).
        queue.clear();
        assert(queue.empty() && queue.size() == 0);

        // Capacity bound evicts oldest entries.
        for (size_t i = 0; i < PendingAdmissionQueue::kMaxPendingRequests + 5; ++i)
            assert(queue.recordBlockedJoin("User" + std::to_string(i), static_cast<double>(i)));
        assert(queue.size() == PendingAdmissionQueue::kMaxPendingRequests);
        assert(queue.items().front().userName ==
               "User" + std::to_string(PendingAdmissionQueue::kMaxPendingRequests + 4));
        assert(queue.items().back().userName == "User5");
    }

    std::cout << "test_room_lock_state PASSED\n";
    return 0;
}
