#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

CXX="${CXX:-clang++}"
CXXFLAGS="-std=c++17 -Wall -Wextra -Werror"

TESTS=(
    "test_room_audio_gate.cpp"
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
    "test_room_obs_transport.cpp"
    "test_room_obs_installer.cpp"
    "test_room_peer_transfer_rate.cpp"
    "test_room_peer_network_history.cpp"
    "test_room_peer_receive_audio.cpp"
    "test_room_mixer_pan.cpp"
    "test_room_input_mute.cpp"
    "test_room_loudness_meter.cpp"
    "test_room_reconnect_state.cpp"
    "test_room_fx_chain_preset.cpp"
    "test_room_vca_group.cpp"
    "test_room_shared_aux_bus.cpp"
    "test_room_multitrack_recorder.cpp"
    "test_room_lock_state.cpp"
    "test_room_mix_snapshot.cpp"
)

for test_file in "${TESTS[@]}"; do
    src="$ROOT_DIR/scripts/$test_file"
    bin="$TMP_DIR/${test_file%.cpp}"
    echo "[test] compiling $test_file"
    "$CXX" $CXXFLAGS "$src" -o "$bin"
    echo "[test] running   $test_file"
    "$bin"
done

if [[ $# -gt 0 ]]; then
    echo "[test] running   test_room_plugin_scan.py"
    CXX="$CXX" python3 "$ROOT_DIR/scripts/test_room_plugin_scan.py" "$1"
fi

echo "All SonoRoom unit tests passed."
