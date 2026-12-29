------------------------- MODULE RoomLockProtocol -------------------------
\* Formal TLA+ specification of SonoRoom's join-semilattice RoomLockController
\* (Source/RoomLockState.h).
\*
\* Models 3 nodes executing concurrent Lock, Unlock, AllowUser, and
\* HandlePeerLeft mutations over an asynchronous network with arbitrary
\* reordering, duplication, and message loss.
\*
\* Verified invariants (TLC):
\*   - TypeOK
\*   - HostAlwaysAdmitted: whenever locked with non-empty host, host \in allowed
\*   - EventualConvergence: once all broadcast updates are reflected (anti-entropy),
\*     all nodes hold identical (locked, host, rev, allowed) — ZERO split-brain.

EXTENDS Naturals, FiniteSets, TLC

CONSTANTS
    Nodes,      \* e.g. {"n1", "n2", "n3"}
    Users,      \* e.g. {"alice", "bob", "carol"}
    MaxRev      \* Bounded revision depth for finite TLC exploration

VARIABLES
    state,          \* [Nodes -> LockState]
    network,        \* Set of in-flight packets [dst: Nodes, msg: LockState] (may duplicate/reorder/drop)
    broadcastLog    \* Set of all emitted LockState updates (canonical anti-entropy set)

vars == <<state, network, broadcastLog>>

HostDomain == Users \cup {""}

LockState == [
    locked: BOOLEAN,
    host: HostDomain,
    rev: 0..MaxRev,
    allowed: SUBSET Users
]

InitState == [locked |-> FALSE, host |-> "", rev |-> 0, allowed |-> {}]

Init ==
    /\ state = [n \in Nodes |-> InitState]
    /\ network = {}
    /\ broadcastLog = {}

\* Strict total order on host strings for deterministic tie-breaking.
HostRank(h) ==
    CASE h = ""      -> 0
      [] h = "alice" -> 1
      [] h = "bob"   -> 2
      [] h = "carol" -> 3
      [] OTHER       -> 99

HostLess(a, b) == HostRank(a) < HostRank(b)

\* Matches RoomLockController::applyRemoteUpdate normalization.
Normalize(locked, host, rev, allowed) ==
    IF ~locked THEN
        [locked |-> FALSE, host |-> "", rev |-> rev, allowed |-> {}]
    ELSE
        [locked |-> TRUE,
         host |-> host,
         rev |-> rev,
         allowed |-> IF host = "" THEN allowed ELSE allowed \cup {host}]

\* Exact join-semilattice merge matching RoomLockController::applyRemoteUpdate.
Join(cur, rawNext) ==
    LET next == Normalize(rawNext.locked, rawNext.host, rawNext.rev, rawNext.allowed) IN
    IF cur.rev > 0 /\ next.rev < cur.rev THEN
        cur
    ELSE IF cur.rev > 0 /\ next.rev = cur.rev THEN
        IF cur = next THEN
            cur
        ELSE IF cur.locked # next.locked THEN
            IF next.locked THEN next ELSE cur  \* fail-closed: locked wins
        ELSE IF ~cur.locked THEN
            cur
        ELSE IF cur.host # next.host THEN
            IF HostLess(next.host, cur.host) THEN next ELSE cur
        ELSE
            [cur EXCEPT !.allowed = cur.allowed \cup next.allowed]
    ELSE
        next

Broadcast(msg) ==
    /\ broadcastLog' = broadcastLog \cup {msg}
    /\ network' = network \cup {[dst |-> d, msg |-> msg] : d \in Nodes}

Lock(n, host, presentUsers) ==
    /\ state[n].rev < MaxRev
    /\ LET next == Normalize(TRUE, host, state[n].rev + 1, presentUsers) IN
       /\ state' = [state EXCEPT ![n] = next]
       /\ Broadcast(next)

Unlock(n, requester) ==
    /\ state[n].locked
    /\ state[n].rev < MaxRev
    /\ (state[n].host = "" \/ requester = state[n].host)
    /\ LET next == Normalize(FALSE, "", state[n].rev + 1, {}) IN
       /\ state' = [state EXCEPT ![n] = next]
       /\ Broadcast(next)

AllowUser(n, user) ==
    /\ state[n].locked
    /\ state[n].rev < MaxRev
    /\ user \notin state[n].allowed
    /\ LET next == [state[n] EXCEPT !.rev = @ + 1, !.allowed = @ \cup {user}] IN
       /\ state' = [state EXCEPT ![n] = next]
       /\ Broadcast(next)

HandlePeerLeft(n, user) ==
    /\ state[n].locked
    /\ state[n].host # ""
    /\ user = state[n].host
    /\ state[n].rev < MaxRev
    /\ LET next == Normalize(FALSE, "", state[n].rev + 1, {}) IN
       /\ state' = [state EXCEPT ![n] = next]
       /\ Broadcast(next)

\* Reordering: deliver any packet from network in any order.
Deliver(pkt) ==
    /\ pkt \in network
    /\ state' = [state EXCEPT ![pkt.dst] = Join(@, pkt.msg)]
    /\ network' = network \ {pkt}
    /\ UNCHANGED broadcastLog

\* Duplication: keep packet in network and apply again (idempotent).
DuplicateDeliver(pkt) ==
    /\ pkt \in network
    /\ state' = [state EXCEPT ![pkt.dst] = Join(@, pkt.msg)]
    /\ UNCHANGED <<network, broadcastLog>>

\* Packet loss: drop an arbitrary in-flight packet.
Drop(pkt) ==
    /\ pkt \in network
    /\ network' = network \ {pkt}
    /\ UNCHANGED <<state, broadcastLog>>

\* Anti-entropy gossip: re-deliver a previously broadcast state to any node.
Gossip(dst, msg) ==
    /\ msg \in broadcastLog
    /\ state' = [state EXCEPT ![dst] = Join(@, msg)]
    /\ UNCHANGED <<network, broadcastLog>>

Next ==
    \/ \E n \in Nodes, h \in Users, us \in SUBSET Users : Lock(n, h, us)
    \/ \E n \in Nodes, r \in Users : Unlock(n, r)
    \/ \E n \in Nodes, u \in Users : AllowUser(n, u)
    \/ \E n \in Nodes, u \in Users : HandlePeerLeft(n, u)
    \/ \E pkt \in network : Deliver(pkt)
    \/ \E pkt \in network : DuplicateDeliver(pkt)
    \/ \E pkt \in network : Drop(pkt)
    \/ \E n \in Nodes, m \in broadcastLog : Gossip(n, m)

Spec == Init /\ [][Next]_vars

TypeOK ==
    /\ \A n \in Nodes : state[n] \in LockState
    /\ \A pkt \in network : pkt.dst \in Nodes /\ pkt.msg \in LockState
    /\ broadcastLog \subseteq LockState

HostAlwaysAdmitted ==
    \A n \in Nodes :
        (state[n].locked /\ state[n].host # "") => state[n].host \in state[n].allowed

\* Once every emitted update is absorbed by every node (no unapplied updates),
\* all nodes converge to the exact same state regardless of delivery order,
\* duplication, or concurrent conflicting mutations.
AllUpdatesAbsorbed ==
    \A n \in Nodes, m \in broadcastLog : Join(state[n], m) = state[n]

EventualConvergence ==
    AllUpdatesAbsorbed =>
        \A a, b \in Nodes : state[a] = state[b]

=============================================================================
