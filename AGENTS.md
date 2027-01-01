# SonoRoom Contributor & Agent Guide

This guide documents the local build, lint, formatting, and test commands matching CI (`.github/workflows/lint.yml`, `.github/workflows/macos.yml`, `.github/workflows/realtime-sanitizer.yml`, `.github/workflows/sanitizers.yml`, and `.github/workflows/bench-tests.yml`).

## Pre-commit & C++ Formatting

Formatting rules are defined in `.clang-format` (C++17) with vendored code and generated Faust DSP headers excluded via `.clang-format-ignore` (`deps/`, `Source/faust*.h`, `Source/zitaRev.h`). `.pre-commit-config.yaml` shares the same exclusion pattern and defines `trailing-whitespace`, `end-of-file-fixer`, `check-yaml`, `git-clang-format`, and `python-syntax-check` (`scripts/**/*.py`).

Install pre-commit hooks so diff-scoped `git-clang-format` (staged lines only; requires `clang-format` / `git-clang-format` on `PATH`), whitespace/EOF checks, YAML checks, and `scripts/` Python syntax checks run on staged files:

```bash
pre-commit install
```

Run pre-commit on staged changes before committing:

```bash
pre-commit run
```

Format modified C/C++ lines in staged changes without reformatting unrelated legacy lines:

```bash
git-clang-format --style=file --staged -- Source/ scripts/ plugins/obs-source/
```

`.github/workflows/lint.yml` enforces both diff-scoped C/C++ formatting (`clang-format` job) and diff-scoped whitespace/EOF checks plus repository-wide YAML and `scripts/` Python syntax checks (`pre-commit-and-python` job). Run the exact CI checks locally against a base branch (for example `origin/main` or `HEAD~1`):

```bash
base_sha="$(git merge-base HEAD origin/main)"
git-clang-format --style=file --diff "$base_sha" HEAD -- Source/ scripts/ plugins/obs-source/ ':!Source/faust*.h' ':!Source/zitaRev.h'
pre-commit run trailing-whitespace --from-ref "$base_sha" --to-ref HEAD --show-diff-on-failure
pre-commit run end-of-file-fixer --from-ref "$base_sha" --to-ref HEAD --show-diff-on-failure
pre-commit run check-yaml --all-files --show-diff-on-failure
pre-commit run python-syntax-check --all-files
```

## Quick Standalone Header Unit Tests

Run the 43 standalone C++17 header tests in parallel with content-hash binary caching (compiled with `-O1 -std=c++17 -pthread -Wall -Wextra -Werror`):

```bash
bash scripts/run_room_tests.sh
```

Set `SONOROOM_NO_CACHE=1` to force a cold rebuild (bypassing `${SONOROOM_TEST_CACHE_DIR:-${TMPDIR:-/tmp}/sonoroom-room-tests-cache}`):

```bash
SONOROOM_NO_CACHE=1 bash scripts/run_room_tests.sh
```

Optionally override concurrency with `SONOROOM_TEST_JOBS=<n>` (defaults to CPU count, capped at 8), append extra compiler flags with `SONOROOM_EXTRA_CXXFLAGS="..."` (included in the cache key), or run a subset of tests with `SONOROOM_TEST_FILTER="test_room_lock_state test_room_audio_gate"` (space- or comma-separated, with or without `.cpp`).

To also run the VST3 plugin scan worker integration test (`scripts/test_room_plugin_scan.py`) against a built standalone binary:

```bash
bash scripts/run_room_tests.sh /path/to/SonoRoom
```

Or invoke it directly:

```bash
# macOS
python3 scripts/test_room_plugin_scan.py build/SonoBus_artefacts/Release/Standalone/SonoRoom.app/Contents/MacOS/SonoRoom

# Linux
python3 scripts/test_room_plugin_scan.py build/SonoBus_artefacts/Release/Standalone/SonoRoom
```

## Full CTest Suite (`SONOROOM_BUILD_TESTS=ON`)

All 43 header tests plus JUCE, AOO, and Opus CTest targets are registered in `CMakeLists.txt` behind `-DSONOROOM_BUILD_TESTS=ON` (63 targets on macOS/Linux including `aoo_transport_mode`, and 62 cross-platform targets on Windows).

### macOS

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUniversalBinary=ON -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
```

For faster single-architecture local iterations on macOS, pass `-DUniversalBinary=OFF`.

### Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
```

### Windows (PowerShell / Visual Studio 2022)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=$sdk" -DSONOROOM_BUILD_TESTS=ON
cmake --build build --config Release --parallel 3
ctest --test-dir build -C Release --output-on-failure
```

## Clang Thread-Safety Static Analysis (`-Wthread-safety`)

CMake automatically enables `-Wthread-safety -Wthread-safety-negative -Werror=thread-safety -Werror=thread-safety-negative` on all first-party `SonoBus` sources and first-party CMake test targets when building with Clang or AppleClang (excluding clang-cl/MSVC frontend).

To run the exact standalone and JUCE-header static checks enforced by `.github/workflows/sanitizers.yml` (`thread-safety-and-formal`) without a full JUCE build:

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

clang++ -fsyntax-only "${FLAGS[@]}" \
  -Ideps/juce/modules \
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

## Realtime Sanitizer Audio Callback Test (Linux)

```bash
cmake --preset rt-sanitize
cmake --build build/rt-sanitize --target sonoroom_rt_test
xvfb-run -a ctest --test-dir build/rt-sanitize --output-on-failure -R '^sonoroom_rt$'
```

## Sanitizers, Thread Safety & Formal Harnesses

Run the exact sanitizer, Clang thread-safety, and formal harness checks enforced by `.github/workflows/sanitizers.yml`.

### ASan + UBSan (standalone header/PBT tests + AOO tests)

```bash
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:strict_string_checks=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
CXX=clang++ \
SONOROOM_NO_CACHE=1 \
SONOROOM_EXTRA_CXXFLAGS="-g -fsanitize=address,undefined -fno-omit-frame-pointer" \
  bash scripts/run_room_tests.sh
```

AOO tests (`test_aoo_sink_detach`, `test_aoo_sink_needs_send`, `test_aoo_sink_limits`, `test_aoo_sink_channel_bounds`, `test_aoo_codec_change`, and `test_aoo_packet_bounds`) under ASan + UBSan:

```bash
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:strict_string_checks=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
bash -euo pipefail -c '
  BIN_DIR="$(mktemp -d)"
  trap "rm -rf \"$BIN_DIR\"" EXIT
  AOO_OBJ_DIR="$BIN_DIR/aoo_objs"
  mkdir -p "$AOO_OBJ_DIR"
  BASE_FLAGS=(-O1 -g -std=c++17 -pthread -fsanitize=address,undefined -fno-omit-frame-pointer)
  FLAGS=("${BASE_FLAGS[@]}" -Wall -Wextra -Werror)
  AOO_FLAGS=(-Ideps/aoo/lib -Ideps/aoo/deps -DUSE_CODEC_OPUS=0 -DAOO_TIMEFILTER_CHECK=0 -DAOO_STATIC)
  AOO_SOURCES=(
    deps/aoo/lib/src/sink.cpp deps/aoo/lib/src/source.cpp deps/aoo/lib/src/common.cpp
    deps/aoo/lib/src/codec_pcm.cpp deps/aoo/lib/src/sync.cpp deps/aoo/lib/src/time.cpp
    deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp
    deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp
    deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp
    deps/aoo/deps/oscpack/osc/OscTypes.cpp
  )
  for src in "${AOO_SOURCES[@]}"; do
    clang++ "${BASE_FLAGS[@]}" -w "${AOO_FLAGS[@]}" -c "$src" -o "$AOO_OBJ_DIR/${src//\//_}.o"
  done
  for t in test_aoo_sink_detach test_aoo_sink_needs_send test_aoo_sink_limits test_aoo_sink_channel_bounds test_aoo_codec_change test_aoo_packet_bounds; do
    clang++ "${FLAGS[@]}" -ISource "${AOO_FLAGS[@]}" -c "scripts/${t}.cpp" -o "$BIN_DIR/${t}.o"
    clang++ "${BASE_FLAGS[@]}" "$BIN_DIR/${t}.o" "$AOO_OBJ_DIR"/*.o -o "$BIN_DIR/$t"
    "$BIN_DIR/$t"
  done
'
```

### TSan (concurrency/PBT tests + AOO tests)

```bash
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
CXX=clang++ \
SONOROOM_NO_CACHE=1 \
SONOROOM_EXTRA_CXXFLAGS="-g -fsanitize=thread -fno-omit-frame-pointer" \
SONOROOM_TEST_FILTER="test_room_audio_gate test_room_peer_roster test_room_shared_reverb_host test_room_shared_reverb_sync test_room_obs_transport test_room_peer_dispatch_index test_room_multitrack_recorder test_room_stream_bridge test_room_lock_state test_room_pbt_audio test_room_pbt_stateful test_room_endpoint_table" \
  bash scripts/run_room_tests.sh
```

For AOO sink tests under TSan, run the AOO sink command above with `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1` and `-fsanitize=thread` in `BASE_FLAGS`.

### Clang Thread Safety Analysis (`-Wthread-safety -Wthread-safety-negative`)

See [Clang Thread-Safety Static Analysis (`-Wthread-safety`)](#clang-thread-safety-static-analysis--wthread-safety) above for the exact CMake flags and standalone + JUCE-header static check commands enforced by `.github/workflows/sanitizers.yml` (`thread-safety-and-formal`).

### Formal Harnesses (`formal/cbmc_invariants.cpp` & `formal/genmc_lockfree.cpp`)

```bash
# formal/cbmc_invariants.cpp under ASan + UBSan
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:strict_string_checks=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
bash -euo pipefail -c '
  BIN_DIR="$(mktemp -d)"
  trap "rm -rf \"$BIN_DIR\"" EXIT
  clang++ -O1 -g -std=c++17 -pthread -Wall -Wextra -Werror -Wthread-safety -Wthread-safety-negative \
    -fsanitize=address,undefined -fno-omit-frame-pointer -ISource \
    formal/cbmc_invariants.cpp -o "$BIN_DIR/cbmc_invariants"
  "$BIN_DIR/cbmc_invariants"
'

# formal/genmc_lockfree.cpp under TSan
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
bash -euo pipefail -c '
  BIN_DIR="$(mktemp -d)"
  trap "rm -rf \"$BIN_DIR\"" EXIT
  clang++ -O1 -g -std=c++17 -pthread -Wall -Wextra -Werror -Wthread-safety -Wthread-safety-negative \
    -fsanitize=thread -fno-omit-frame-pointer -ISource \
    formal/genmc_lockfree.cpp -o "$BIN_DIR/genmc_lockfree"
  "$BIN_DIR/genmc_lockfree"
'
```

## DSP Hot-Path Micro-Benchmark

Build and run the zero-dependency C++17 RT hot-path benchmark (`128` and `256` sample blocks at 48 kHz; supports `--json`). `.github/workflows/macos.yml` (`unit-tests`) compiles this benchmark with strict warnings and validates `--json` output on every PR and push to `main`:

```bash
clang++ -O2 -std=c++17 -Wall -Wextra -Werror -ISource -Ideps/aoo/lib/src scripts/bench_room_dsp.cpp -o /tmp/bench_room_dsp
/tmp/bench_room_dsp
/tmp/bench_room_dsp --json | python3 -m json.tool >/dev/null
```

## Thread Safety & Formal Verification (TLA+ / CBMC / GenMC)

`.github/workflows/sanitizers.yml` (`thread-safety-and-formal`) runs Clang `-Wthread-safety` checks, `formal/cbmc_invariants.cpp` (ASan+UBSan), `formal/genmc_lockfree.cpp` (TSan), and TLA+ TLC checks for `formal/RoomLockProtocol.tla` and `formal/MultitrackRecorderLifecycle.tla` using pinned `tla2tools.jar` `v1.7.4`. See `formal/README.md` for full local verification commands, including `-metadir` usage:

```bash
META_DIR="$(mktemp -d)"
java -XX:+UseParallelGC -cp tla2tools.jar tlc2.TLC \
  -workers auto -metadir "$META_DIR/RoomLockProtocol" \
  -simulate num=500 -depth 50 -seed 1 \
  -config formal/RoomLockProtocol.cfg formal/RoomLockProtocol.tla
java -XX:+UseParallelGC -cp tla2tools.jar tlc2.TLC \
  -workers auto -metadir "$META_DIR/MultitrackRecorderLifecycle" \
  -config formal/MultitrackRecorderLifecycle.cfg formal/MultitrackRecorderLifecycle.tla
rm -rf "$META_DIR"
```

## Audio Benchmark Unit Tests

Run the 6 standalone Python `unittest` tests under `scripts/bench/` (matching `.github/workflows/bench-tests.yml`; no `aoo_server`, JACK, or compiled SonoRoom binary required). Both `numpy` and `scipy` must be installed (see `doc/benchmark-taipei-tokyo.md`):

```bash
# With system Python packages (e.g., on Ubuntu: sudo apt-get install -y --no-install-recommends python3-numpy python3-scipy)
python3 -m unittest discover -s scripts/bench -v

# Or using uv without modifying the system Python environment
uv run --with numpy --with scipy python -m unittest discover -s scripts/bench -v
```

## Notes

- `scripts/test_aoo_relay.py` and `scripts/test_shared_reverb.py` require a live `aoo_server` process running on localhost and are not run in standard CI.
- Do not weaken compiler warnings or skip failing tests when fixing CI failures.
