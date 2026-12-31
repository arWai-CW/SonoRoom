# Formal Verification & Thread-Safety Checks

This directory holds executable specifications and verification harnesses for
SonoRoom's concurrency, lock-protocol, and DSP boundary invariants.

## 1. Clang Compile-Time Thread Safety (`-Wthread-safety`)

Portable capability annotations live in `Source/RoomThreadSafety.h` using thin
zero-overhead wrappers (`roomts::Mutex`, `roomts::LockGuard`,
`roomts::UniqueLock`) so checks are enforced on both libc++ (macOS) and
libstdc++ (Linux).

CMake automatically applies `-Wthread-safety -Wthread-safety-negative
-Werror=thread-safety -Werror=thread-safety-negative` to all first-party
`SonoBus` sources and first-party test targets when building with Clang or
AppleClang (excluding clang-cl). For fast standalone checks matching
`.github/workflows/sanitizers.yml`:

```bash
FLAGS=(-O1 -std=c++17 -pthread -Wall -Wextra -Werror -Wthread-safety -Wthread-safety-negative -ISource)

for t in \
  scripts/test_room_shared_reverb_host.cpp \
  scripts/test_room_multitrack_recorder.cpp \
  scripts/test_room_obs_transport.cpp \
  formal/cbmc_invariants.cpp \
  formal/genmc_lockfree.cpp; do
  clang++ "${FLAGS[@]}" "$t" -o "/tmp/$(basename "${t%.cpp}")"
done
```

To verify JUCE-dependent headers such as `Source/RoomPeerReceiveInsert.h` via
`scripts/test_room_effect_presets.cpp` without a full JUCE build:

```bash
clang++ -fsyntax-only -O1 -std=c++17 -pthread -Wall -Wextra -Werror \
  -Wthread-safety -Wthread-safety-negative \
  -ISource -Ideps/juce/modules \
  -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 \
  -DJUCE_STANDALONE_APPLICATION=1 \
  -DJUCE_USE_CURL=0 \
  -DJUCE_WEB_BROWSER=0 \
  -DJUCE_MODULE_AVAILABLE_juce_core=1 \
  -DJUCE_MODULE_AVAILABLE_juce_events=1 \
  -DJUCE_MODULE_AVAILABLE_juce_data_structures=1 \
  -DJUCE_MODULE_AVAILABLE_juce_graphics=1 \
  -DJUCE_MODULE_AVAILABLE_juce_gui_basics=1 \
  -DJUCE_MODULE_AVAILABLE_juce_gui_extra=1 \
  -DJUCE_MODULE_AVAILABLE_juce_audio_basics=1 \
  -DJUCE_MODULE_AVAILABLE_juce_audio_formats=1 \
  -DJUCE_MODULE_AVAILABLE_juce_audio_processors_headless=1 \
  -DJUCE_MODULE_AVAILABLE_juce_audio_processors=1 \
  -DJUCE_MODULE_AVAILABLE_juce_dsp=1 \
  -DLINUX=1 \
  -DNDEBUG=1 \
  scripts/test_room_effect_presets.cpp
```

## 2. TLA+ Model Checking (TLC)

Both TLA+ specifications are checked automatically in CI via
`.github/workflows/sanitizers.yml` (`thread-safety-and-formal` job) using
pinned `tla2tools.jar` (`v1.7.4`).

Models:
- `RoomLockProtocol.tla` / `.cfg`: 3-node join-semilattice lock protocol with
  arbitrary reordering, duplication, loss, and concurrent mutations.
  Checks `TypeOK`, `HostAlwaysAdmitted`, and `EventualConvergence`.
- `MultitrackRecorderLifecycle.tla` / `.cfg`: slot & session lifecycle for
  `MultitrackRecorderEngine`. Checks `TypeOK`, `NoSlotLeakBeforeSession`,
  `ActiveSlotCountBounded`, `NoDoubleActivation`, and `BlocksMatched`.

Run locally with `tla2tools.jar` (passing `-metadir` to a temporary directory
so TLC state files do not pollute the working tree):

```bash
META_DIR="$(mktemp -d)"

# Bounded deterministic simulation matching CI (~940k states checked):
java -XX:+UseParallelGC -cp tla2tools.jar tlc2.TLC \
  -workers auto -metadir "$META_DIR/RoomLockProtocol" \
  -simulate num=500 -depth 50 -seed 1 \
  -config formal/RoomLockProtocol.cfg formal/RoomLockProtocol.tla

# Exhaustive BFS model check matching CI:
java -XX:+UseParallelGC -cp tla2tools.jar tlc2.TLC \
  -workers auto -metadir "$META_DIR/MultitrackRecorderLifecycle" \
  -config formal/MultitrackRecorderLifecycle.cfg formal/MultitrackRecorderLifecycle.tla

rm -rf "$META_DIR"
```

## 3. CBMC Bounded Model Checking (`cbmc_invariants.cpp`)

Verifies `SoftLimiter::clampParams`, `RoomAudioBufferCapacity` biconditional,
`RoomStreamBridge` prepare/render bounds, and `RoomLockState` allow-list codec.

Under CBMC:

```bash
cbmc --bounds-check --pointer-check --undefined-behavior-check \
  -ISource formal/cbmc_invariants.cpp
```

Standalone boundary test (ASan + UBSan, run in CI):

```bash
clang++ -O1 -g -std=c++17 -Wall -Wextra -Werror -ISource \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  formal/cbmc_invariants.cpp -o /tmp/cbmc_invariants && /tmp/cbmc_invariants
```

## 4. GenMC Lock-Free Memory Ordering (`genmc_lockfree.cpp`)

Verifies C++11/RC11 acquire/release/seq_cst orderings of `AudioGate`,
`DestinationDirtyFlag`, `obs::RingBuffer`, and `StemRingBuffer`.

Under GenMC:

```bash
genmc -- formal/genmc_lockfree.cpp
```

Standalone production-header stress test (TSan, run in CI):

```bash
clang++ -O1 -g -std=c++17 -pthread -Wall -Wextra -Werror -ISource \
  -fsanitize=thread -fno-omit-frame-pointer \
  formal/genmc_lockfree.cpp -o /tmp/genmc_lockfree && /tmp/genmc_lockfree
```
