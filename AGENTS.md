# SonoRoom Contributor & Agent Guide

This guide documents the local build, lint, formatting, and test commands matching CI (`.github/workflows/lint.yml`, `.github/workflows/macos.yml`, `.github/workflows/sanitizers.yml`, and `.github/workflows/realtime-sanitizer.yml`).

## Pre-commit & C++ Formatting

Formatting rules are defined in `.clang-format` (C++17) with vendored code and generated Faust DSP headers excluded via `.clang-format-ignore` (`deps/`, `Source/faust*.h`, `Source/zitaRev.h`).

Install pre-commit hooks so diff-scoped `git-clang-format` (staged lines only; requires `clang-format` / `git-clang-format` on `PATH`) and whitespace/YAML checks run on staged files:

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

Run the exact diff-scoped formatting check enforced by `.github/workflows/lint.yml` against a base branch (for example `origin/main` or `HEAD~1`):

```bash
base_sha="$(git merge-base HEAD origin/main)"
git-clang-format --style=file --diff "$base_sha" HEAD -- Source/ scripts/ plugins/obs-source/ ':!Source/faust*.h' ':!Source/zitaRev.h'
```

## Quick Standalone Header Unit Tests

Run the 33 standalone C++17 header tests in parallel with content-hash binary caching (compiled with `-O1 -std=c++17 -pthread -Wall -Wextra -Werror`):

```bash
bash scripts/run_room_tests.sh
```

Set `SONOROOM_NO_CACHE=1` to force a cold rebuild (bypassing `${SONOROOM_TEST_CACHE_DIR:-${TMPDIR:-/tmp}/sonoroom-room-tests-cache}`):

```bash
SONOROOM_NO_CACHE=1 bash scripts/run_room_tests.sh
```

Optionally override concurrency with `SONOROOM_TEST_JOBS=<n>` (defaults to CPU count, capped at 8).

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

All 33 header tests plus JUCE, AOO, and Opus CTest targets are registered in `CMakeLists.txt` behind `-DSONOROOM_BUILD_TESTS=ON` (46 targets on macOS/Linux including `aoo_transport_mode`, and 45 cross-platform targets on Windows).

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

## Realtime Sanitizer Audio Callback Test (Linux)

```bash
cmake --preset rt-sanitize
cmake --build build/rt-sanitize --target sonoroom_rt_test
xvfb-run -a ctest --test-dir build/rt-sanitize --output-on-failure -R '^sonoroom_rt$'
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

## Notes

- `scripts/test_aoo_relay.py` and `scripts/test_shared_reverb.py` require a live `aoo_server` process running on localhost and are not run in standard CI.
- Do not weaken compiler warnings or skip failing tests when fixing CI failures.
