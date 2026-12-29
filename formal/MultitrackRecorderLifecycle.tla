------------------- MODULE MultitrackRecorderLifecycle -------------------
\* Formal TLA+ specification of SonoRoom's MultitrackRecorderEngine slot and
\* session lifecycle (Source/RoomMultitrackRecorder.h).
\*
\* Verified invariants (TLC):
\*   - TypeOK
\*   - NoSlotLeakBeforeSession: before BeginSession, unregistering frees slots
\*     directly to Inactive (never leaks into Draining).
\*   - ActiveSlotCountBounded: count of PendingActivation + Active <= |Slots|.
\*   - NoDoubleActivation: when session is inactive and no audio block is in
\*     flight, no slot remains Active.
\*   - BlocksMatched: startedBlocks/completedBlocks match inFlightAudio state.

EXTENDS Naturals, FiniteSets

CONSTANTS
    Slots,      \* e.g. {1, 2, 3}
    MaxBlocks   \* e.g. 3

VARIABLES
    active,             \* BOOLEAN: session active flag
    sessionStarted,     \* BOOLEAN: becomes TRUE on first BeginSession
    slotState,          \* [Slots -> SlotStates]
    startedBlocks,      \* 0..MaxBlocks
    completedBlocks,    \* 0..MaxBlocks
    inFlightAudio,      \* BOOLEAN: audio thread is between beginBlock and commitBlock
    drainAfter          \* [Slots -> 0..MaxBlocks]

vars == <<active, sessionStarted, slotState, startedBlocks, completedBlocks, inFlightAudio, drainAfter>>

SlotStates == {"Inactive", "PendingActivation", "Active", "Draining"}

Init ==
    /\ active = FALSE
    /\ sessionStarted = FALSE
    /\ slotState = [s \in Slots |-> "Inactive"]
    /\ startedBlocks = 0
    /\ completedBlocks = 0
    /\ inFlightAudio = FALSE
    /\ drainAfter = [s \in Slots |-> 0]

RegisterPeer(s) ==
    /\ slotState[s] = "Inactive"
    /\ slotState' = [slotState EXCEPT ![s] = "PendingActivation"]
    /\ drainAfter' = [drainAfter EXCEPT ![s] = 0]
    /\ UNCHANGED <<active, sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>

UnregisterPeer(s) ==
    CASE slotState[s] = "Active" ->
            /\ slotState' = [slotState EXCEPT ![s] = "Draining"]
            /\ drainAfter' = [drainAfter EXCEPT ![s] = startedBlocks]
            /\ UNCHANGED <<active, sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>
      [] slotState[s] = "PendingActivation" /\ ~active ->
            \* Pre-session unregister transitions directly to Inactive (no Draining leak).
            /\ slotState' = [slotState EXCEPT ![s] = "Inactive"]
            /\ drainAfter' = [drainAfter EXCEPT ![s] = 0]
            /\ UNCHANGED <<active, sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>
      [] slotState[s] = "PendingActivation" /\ active ->
            /\ slotState' = [slotState EXCEPT ![s] = "Draining"]
            /\ drainAfter' = [drainAfter EXCEPT ![s] = startedBlocks]
            /\ UNCHANGED <<active, sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>
      [] OTHER -> FALSE

BeginSession ==
    /\ ~active
    /\ ~inFlightAudio
    /\ \E s \in Slots : slotState[s] = "PendingActivation"
    /\ active' = TRUE
    /\ sessionStarted' = TRUE
    /\ slotState' = [s \in Slots |->
            IF slotState[s] = "PendingActivation" THEN "Active" ELSE slotState[s]]
    /\ startedBlocks' = 0
    /\ completedBlocks' = 0
    /\ drainAfter' = [s \in Slots |->
            IF slotState[s] = "Draining" THEN 0 ELSE drainAfter[s]]
    /\ UNCHANGED inFlightAudio

EndSession ==
    /\ active
    /\ ~inFlightAudio
    /\ completedBlocks >= startedBlocks
    /\ active' = FALSE
    /\ slotState' = [s \in Slots |->
            IF slotState[s] \in {"Active", "PendingActivation"}
            THEN "Draining"
            ELSE slotState[s]]
    /\ drainAfter' = [s \in Slots |->
            IF slotState[s] \in {"Active", "PendingActivation"}
            THEN startedBlocks
            ELSE drainAfter[s]]
    /\ UNCHANGED <<sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>

RtBeginBlock ==
    /\ ~inFlightAudio
    /\ startedBlocks < MaxBlocks
    /\ active
    /\ startedBlocks' = startedBlocks + 1
    /\ inFlightAudio' = TRUE
    /\ slotState' = [s \in Slots |->
            IF slotState[s] = "PendingActivation" THEN "Active" ELSE slotState[s]]
    /\ UNCHANGED <<active, sessionStarted, completedBlocks, drainAfter>>

RtCommitBlock ==
    /\ inFlightAudio
    /\ completedBlocks' = completedBlocks + 1
    /\ inFlightAudio' = FALSE
    /\ UNCHANGED <<active, sessionStarted, slotState, startedBlocks, drainAfter>>

DrainSlot(s) ==
    /\ slotState[s] = "Draining"
    /\ completedBlocks >= drainAfter[s]
    /\ slotState' = [slotState EXCEPT ![s] = "Inactive"]
    /\ drainAfter' = [drainAfter EXCEPT ![s] = 0]
    /\ UNCHANGED <<active, sessionStarted, startedBlocks, completedBlocks, inFlightAudio>>

Next ==
    \/ \E s \in Slots : RegisterPeer(s)
    \/ \E s \in Slots : UnregisterPeer(s)
    \/ BeginSession
    \/ EndSession
    \/ RtBeginBlock
    \/ RtCommitBlock
    \/ \E s \in Slots : DrainSlot(s)

Spec == Init /\ [][Next]_vars

TypeOK ==
    /\ active \in BOOLEAN
    /\ sessionStarted \in BOOLEAN
    /\ slotState \in [Slots -> SlotStates]
    /\ startedBlocks \in 0..MaxBlocks
    /\ completedBlocks \in 0..MaxBlocks
    /\ inFlightAudio \in BOOLEAN
    /\ drainAfter \in [Slots -> 0..MaxBlocks]

NoSlotLeakBeforeSession ==
    (~sessionStarted) => \A s \in Slots : slotState[s] # "Draining"

ActiveSlotCountBounded ==
    Cardinality({s \in Slots : slotState[s] \in {"PendingActivation", "Active"}}) <= Cardinality(Slots)

NoDoubleActivation ==
    (~active /\ ~inFlightAudio) => \A s \in Slots : slotState[s] # "Active"

BlocksMatched ==
    /\ completedBlocks <= startedBlocks
    /\ (inFlightAudio <=> startedBlocks = completedBlocks + 1)

=============================================================================
