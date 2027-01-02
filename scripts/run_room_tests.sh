#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"

TESTS=(
    "test_room_audio_gate.cpp"
    "test_room_shared_reverb_host.cpp"
    "test_room_shared_reverb_send.cpp"
    "test_room_shared_reverb_sync.cpp"
    "test_room_device_buffer.cpp"
    "test_room_jitter_tuning.cpp"
    "test_room_session_mode.cpp"
    "test_room_title.cpp"
    "test_room_safety_guard.cpp"
    "test_room_audio_watchdog.cpp"
    "test_room_codec_policy.cpp"
    "test_room_net_qos.cpp"
    "test_room_stream_bridge.cpp"
    "test_room_stream_demand.cpp"
    "test_room_obs_transport.cpp"
    "test_room_obs_installer.cpp"
    "test_room_peer_transfer_rate.cpp"
    "test_room_peer_network_history.cpp"
    "test_room_peer_receive_audio.cpp"
    "test_room_mixer_pan.cpp"
    "test_room_input_mute.cpp"
    "test_room_input_gain.cpp"
    "test_room_loudness_meter.cpp"
    "test_room_reconnect_state.cpp"
    "test_room_xml_helpers.cpp"
    "test_room_fx_chain_preset.cpp"
    "test_room_vca_group.cpp"
    "test_room_shared_aux_bus.cpp"
    "test_room_multitrack_recorder.cpp"
    "test_room_lock_state.cpp"
    "test_room_mix_snapshot.cpp"
    "test_room_pbt_audio.cpp"
    "test_room_pbt_stateful.cpp"
    "test_room_pbt_parsers.cpp"
    "test_room_plugin_scan_manifest.cpp"
    "test_room_peer_roster.cpp"
    "test_room_peer_dispatch_index.cpp"
    "test_room_direct_invite_policy.cpp"
    "test_room_backing_track.cpp"
    "test_room_persistent_state.cpp"
    "test_room_endpoint_table.cpp"
    "test_room_status_policy.cpp"
    "test_room_mic_test_latency.cpp"
    "test_room_drawer_layout.cpp"
    "test_room_tile_layout.cpp"
    "test_room_tap_tempo.cpp"
    "test_room_live_mode.cpp"
    "test_room_avatar_store.cpp"
)

run_hash_stdin() {
    if [[ "$_SR_HASH_BIN" == "sha256sum" ]]; then
        sha256sum | awk '{print $1}'
    else
        shasum -a 256 | awk '{print $1}'
    fi
}

run_hash_files() {
    if [[ "$_SR_HASH_BIN" == "sha256sum" ]]; then
        sha256sum "$@"
    else
        shasum -a 256 "$@"
    fi
}

parse_depfile() {
    local dep_in="$1"
    local dep_out="$2"
    awk '
        {
            sub(/\r$/, "")
            line = $0
            if (line ~ /\\$/) {
                sub(/\\$/, " ", line)
                buf = buf line
                next
            }
            full = buf line
            buf = ""
            # Strip leading target: prefix (first unescaped colon)
            if (!saw_colon) {
                len = length(full)
                for (i = 1; i <= len; ++i) {
                    c = substr(full, i, 1)
                    if (c == "\\" && i < len) {
                        ++i
                        continue
                    }
                    if (c == ":") {
                        full = substr(full, i + 1)
                        saw_colon = 1
                        break
                    }
                }
            }
            len = length(full)
            tok = ""
            for (i = 1; i <= len; ++i) {
                c = substr(full, i, 1)
                if (c == "\\" && i < len) {
                    nxt = substr(full, i + 1, 1)
                    if (nxt == " " || nxt == "\t" || nxt == "\\" || nxt == "#" || nxt == ":") {
                        tok = tok nxt
                        ++i
                        continue
                    }
                }
                if (c == " " || c == "\t") {
                    if (tok != "") {
                        print tok
                        tok = ""
                    }
                } else {
                    tok = tok c
                }
            }
            if (tok != "") {
                print tok
            }
        }
    ' "$dep_in" | LC_ALL=C sort -u > "$dep_out"
}

compute_key_from_deps() {
    local dep_list="$1"
    local src="$2"
    local deps=()
    local line
    while IFS= read -r line; do
        [[ -n "$line" ]] || continue
        [[ -f "$line" ]] || return 1
        deps+=("$line")
    done < "$dep_list"

    if [[ ${#deps[@]} -eq 0 ]]; then
        deps=("$src")
    fi

    {
        printf 'ENV:%s\n' "$_SR_ENV_KEY"
        run_hash_files "${deps[@]}"
    } | run_hash_stdin
}

run_one_worker() {
    local test_file="$1"
    local base="${test_file%.cpp}"
    local src="$_SR_ROOT/scripts/$test_file"
    local log_file="$_SR_WORK_DIR/${base}.log"
    local status_file="$_SR_WORK_DIR/${base}.status"
    local run_bin=""
    local mode="built"

    : > "$log_file"

    if [[ "$_SR_NO_CACHE" != "1" && -n "$_SR_CACHE_DIR" ]]; then
        local cached_bin="$_SR_CACHE_DIR/${base}.bin"
        local cached_key="$_SR_CACHE_DIR/${base}.key"
        local cached_deps="$_SR_CACHE_DIR/${base}.deps"

        if [[ -x "$cached_bin" && -f "$cached_key" && -f "$cached_deps" ]]; then
            local expected_key=""
            local actual_key=""
            expected_key="$(cat "$cached_key")"
            if actual_key="$(compute_key_from_deps "$cached_deps" "$src" 2>/dev/null)" && [[ -n "$actual_key" && "$actual_key" == "$expected_key" ]]; then
                run_bin="$cached_bin"
                mode="cached"
            fi
        fi

        if [[ -z "$run_bin" ]]; then
            local bin_tmp
            local dep_raw
            local dep_tmp
            local key_tmp
            bin_tmp="$(mktemp "$_SR_CACHE_DIR/${base}.bin.XXXXXX")"
            dep_raw="$(mktemp "$_SR_WORK_DIR/${base}.d.XXXXXX")"
            dep_tmp="$(mktemp "$_SR_CACHE_DIR/${base}.deps.XXXXXX")"
            key_tmp="$(mktemp "$_SR_CACHE_DIR/${base}.key.XXXXXX")"

            # shellcheck disable=SC2086
            if ! "$_SR_CXX" $_SR_CXXFLAGS -MMD -MF "$dep_raw" "$src" -o "$bin_tmp" >> "$log_file" 2>&1; then
                rm -f "$bin_tmp" "$dep_raw" "$dep_tmp" "$key_tmp"
                printf 'FAIL compile\n' > "$status_file"
                return 0
            fi

            parse_depfile "$dep_raw" "$dep_tmp"
            rm -f "$dep_raw"

            local new_key=""
            if new_key="$(compute_key_from_deps "$dep_tmp" "$src" 2>>"$log_file")" && [[ -n "$new_key" ]]; then
                printf '%s\n' "$new_key" > "$key_tmp"
                mv -f "$bin_tmp" "$cached_bin"
                mv -f "$dep_tmp" "$cached_deps"
                mv -f "$key_tmp" "$cached_key"
                run_bin="$cached_bin"
            else
                rm -f "$dep_tmp" "$key_tmp"
                run_bin="$bin_tmp"
            fi
            mode="built"
        fi
    else
        local tmp_bin="$_SR_TMP_DIR/$base"
        # shellcheck disable=SC2086
        if ! "$_SR_CXX" $_SR_CXXFLAGS "$src" -o "$tmp_bin" >> "$log_file" 2>&1; then
            printf 'FAIL compile\n' > "$status_file"
            return 0
        fi
        run_bin="$tmp_bin"
        mode="built"
    fi

    if ! "$run_bin" >> "$log_file" 2>&1; then
        printf 'FAIL run %s\n' "$mode" > "$status_file"
        return 0
    fi

    printf 'PASS %s\n' "$mode" > "$status_file"
    return 0
}

if [[ "${1:-}" == "--__worker" ]]; then
    shift
    run_one_worker "$1"
    exit 0
fi

CXX="${CXX:-clang++}"
CXXFLAGS="-O1 -std=c++17 -pthread -Wall -Wextra -Werror"
if [[ -n "${SONOROOM_EXTRA_CXXFLAGS:-}" ]]; then
    CXXFLAGS="$CXXFLAGS ${SONOROOM_EXTRA_CXXFLAGS}"
fi
NO_CACHE="${SONOROOM_NO_CACHE:-0}"

SELECTED_TESTS=()
if [[ -n "${SONOROOM_TEST_FILTER:-}" ]]; then
    raw_filter="${SONOROOM_TEST_FILTER//,/ }"
    requested_tokens=()
    # shellcheck disable=SC2206
    requested_tokens=($raw_filter)
    if [[ ${#requested_tokens[@]} -eq 0 ]]; then
        SELECTED_TESTS=("${TESTS[@]}")
    else
        normalized_tokens=()
        for tok in "${requested_tokens[@]}"; do
            norm="${tok%.cpp}.cpp"
            found=0
            for known in "${TESTS[@]}"; do
                if [[ "$known" == "$norm" ]]; then
                    found=1
                    break
                fi
            done
            if [[ "$found" -ne 1 ]]; then
                echo "[error] unknown test in SONOROOM_TEST_FILTER: $tok" >&2
                exit 1
            fi
            normalized_tokens+=("$norm")
        done

        for known in "${TESTS[@]}"; do
            for norm in "${normalized_tokens[@]}"; do
                if [[ "$known" == "$norm" ]]; then
                    SELECTED_TESTS+=("$known")
                    break
                fi
            done
        done
    fi
else
    SELECTED_TESTS=("${TESTS[@]}")
fi

TMP_BASE="${TMPDIR:-/tmp}"
TMP_BASE="${TMP_BASE%/}"
CACHE_DIR="${SONOROOM_TEST_CACHE_DIR:-$TMP_BASE/sonoroom-room-tests-cache}"

if [[ "$NO_CACHE" != "1" ]]; then
    if ! mkdir -p "$CACHE_DIR" 2>/dev/null || [[ ! -w "$CACHE_DIR" ]]; then
        echo "[warn] cache dir unavailable ($CACHE_DIR), running without cache" >&2
        NO_CACHE="1"
    fi
fi

if command -v sha256sum >/dev/null 2>&1; then
    HASH_BIN="sha256sum"
elif command -v shasum >/dev/null 2>&1; then
    HASH_BIN="shasum"
else
    echo "[warn] neither sha256sum nor shasum found, running without cache" >&2
    HASH_BIN=""
    NO_CACHE="1"
fi

detect_cpus() {
    local n=""
    if command -v nproc >/dev/null 2>&1; then
        n="$(nproc 2>/dev/null || true)"
    elif command -v sysctl >/dev/null 2>&1; then
        n="$(sysctl -n hw.ncpu 2>/dev/null || true)"
    fi
    if [[ -z "$n" || ! "$n" =~ ^[0-9]+$ || "$n" -lt 1 ]]; then
        n=4
    fi
    if [[ "$n" -gt 8 ]]; then
        n=8
    fi
    echo "$n"
}

JOBS="${SONOROOM_TEST_JOBS:-$(detect_cpus)}"
if [[ ! "$JOBS" =~ ^[0-9]+$ || "$JOBS" -lt 1 ]]; then
    JOBS=1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

WORK_DIR="$TMP_DIR/work"
mkdir -p "$WORK_DIR"

CXX_VERSION="$("$CXX" --version 2>&1 | head -n 1 || echo "unknown")"
UNAME_INFO="$(uname -srm 2>/dev/null || echo "unknown")"
_SR_HASH_BIN="$HASH_BIN"
ENV_KEY="$(printf 'CXX=%s\nVER=%s\nFLAGS=%s\nUNAME=%s\n' "$CXX" "$CXX_VERSION" "$CXXFLAGS" "$UNAME_INFO")"
if [[ -n "$HASH_BIN" ]]; then
    ENV_KEY="$(printf '%s\n' "$ENV_KEY" | run_hash_stdin)"
fi

export _SR_ROOT="$ROOT_DIR"
export _SR_WORK_DIR="$WORK_DIR"
export _SR_CACHE_DIR="$CACHE_DIR"
export _SR_TMP_DIR="$TMP_DIR"
export _SR_NO_CACHE="$NO_CACHE"
export _SR_CXX="$CXX"
export _SR_CXXFLAGS="$CXXFLAGS"
export _SR_ENV_KEY="$ENV_KEY"
export _SR_HASH_BIN="$HASH_BIN"

# Start heaviest tests first (LPT scheduling) while reporting in canonical SELECTED_TESTS order.
HEAVY_TESTS=(
    "test_room_stream_bridge.cpp"
    "test_room_loudness_meter.cpp"
    "test_room_obs_transport.cpp"
)
DISPATCH_TESTS=()
for heavy in "${HEAVY_TESTS[@]}"; do
    for t in "${SELECTED_TESTS[@]}"; do
        if [[ "$t" == "$heavy" ]]; then
            DISPATCH_TESTS+=("$t")
            break
        fi
    done
done
for t in "${SELECTED_TESTS[@]}"; do
    case "$t" in
        "test_room_stream_bridge.cpp"|"test_room_loudness_meter.cpp"|"test_room_obs_transport.cpp") ;;
        *) DISPATCH_TESTS+=("$t") ;;
    esac
done

printf '%s\0' "${DISPATCH_TESTS[@]}" | xargs -0 -n 1 -P "$JOBS" bash "$0" --__worker || true

passed=0
failed=0
cached=0
built=0
failed_tests=()

for test_file in "${SELECTED_TESTS[@]}"; do
    base="${test_file%.cpp}"
    status_file="$WORK_DIR/${base}.status"
    log_file="$WORK_DIR/${base}.log"
    if [[ ! -f "$status_file" ]]; then
        echo "[fail] $test_file (worker missing status)"
        failed=$((failed + 1))
        failed_tests+=("$test_file")
        continue
    fi

    status_line="$(cat "$status_file")"
    case "$status_line" in
        "PASS cached")
            echo "[pass] $test_file (cached)"
            passed=$((passed + 1))
            cached=$((cached + 1))
            ;;
        "PASS built")
            echo "[pass] $test_file (built)"
            passed=$((passed + 1))
            built=$((built + 1))
            ;;
        FAIL*)
            echo "[fail] $test_file ($status_line)"
            failed=$((failed + 1))
            failed_tests+=("$test_file")
            if [[ -s "$log_file" ]]; then
                echo "----- $test_file output -----"
                cat "$log_file"
                echo "-----------------------------"
            fi
            ;;
        *)
            echo "[fail] $test_file (unknown status: $status_line)"
            failed=$((failed + 1))
            failed_tests+=("$test_file")
            ;;
    esac
done

if [[ $failed -gt 0 ]]; then
    echo "SonoRoom unit tests failed: $failed/${#SELECTED_TESTS[@]} failed (${passed} passed, ${cached} cached, ${built} built, jobs=$JOBS)."
    exit 1
fi

if [[ $# -gt 0 ]]; then
    echo "[test] running   test_room_plugin_scan.py"
    CXX="$CXX" python3 "$ROOT_DIR/scripts/test_room_plugin_scan.py" "$1"
fi

echo "All ${#SELECTED_TESTS[@]} SonoRoom unit tests passed (${cached} cached, ${built} built, jobs=$JOBS)."
