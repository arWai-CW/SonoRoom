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

    std::cout << "test_room_lock_state PASSED\n";
    return 0;
}
