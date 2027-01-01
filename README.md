<div align="center">

# SonoRoom

**English** | [繁體中文](README.zh-TW.md) | [日本語](README.ja.md)

[![Release v2.0.0](https://img.shields.io/badge/release-v2.0.0-6147ad?style=flat-square)](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0)
[![License: GPLv3](https://img.shields.io/badge/license-GPLv3-3ea6ff?style=flat-square)](LICENSE)
[![Platforms](https://img.shields.io/badge/platforms-macOS%20Universal%20%7C%20Windows%20x64%20%7C%20Linux%20Source-2ea67a?style=flat-square)](#downloading--installing-v200)
[![Engine](https://img.shields.io/badge/engine-JUCE%208%20%2B%20Opus%201.6.1-d9a426?style=flat-square)](#audio--network-foundation)

**A standalone, low-latency online band rehearsal room with a 60fps dark console mixer, VST3/AU/LV2 plugin hosting, dual shared effect buses, and one-click lossless multi-track stem recording.**

</div>

SonoRoom is an open-source (GPLv3) fork of [SonoBus](https://github.com/sonosaurus/sonobus) by Jesse Chappell and contributors. Built on SonoBus's real-time peer-to-peer AOO audio core, SonoRoom 2.0.0 reshapes the desktop experience around self-hosted online rehearsals—combining fast room joining, automatic UDP relay fallback, a modern low-fatigue mixing console, and DAW-ready multi-track recording in one standalone application.

![SonoRoom 2.0.0 dark console mixer and rehearsal room interface](images/sonoroom-readme-hero.png)

---

## What's New in SonoRoom 2.0.0

- **Focused Standalone Desktop App**: Native macOS Universal (`arm64` + `x86_64`) and Windows `x64` desktop builds (plus Linux source build), hosting **VST3 / AU / LV2** effect plugins directly inside SonoRoom. Obsolete mobile targets, DAW plugin exports, and legacy UI screens have been removed for a faster, unified workspace.
- **Professional 60fps Dark Console Mixer**: Low-fatigue dark console layout with pixel-aligned channel strips, 60fps dual L/R peak meters, LUFS loudness metering, a configurable Master Soft Limiter, **8-slot Insert Racks** per channel, **drag-and-drop insert copy**, **FX Chain Presets**, **A/B compare**, full **Undo/Redo**, **Live Smooth** fader glide, **4 VCA Group faders (A–D)**, and an integrated **Headphone Cue Mix** vertical meter-fader (`-60` to `+6 dB`).
- **Dual Shared Effect Buses**:
  - **Shared Aux 1 (Shared Reverb)**: One room member hosts a stereo VST3/AU/LV2 reverb plugin for the whole room; each listener sets their own wet return level and Hear toggle, with global and per-peer Pre-Fader send support.
  - **Shared Aux 2 (Shared Delay / Glue Bus)**: Full 8-slot Insert Rack with drag-and-drop, FX Chain Presets, A/B compare, editable bus label, per-strip send bars, and independent `MON` / `STR` routing toggles.
- **One-Click Lossless Multi-Track Stem Recording**: Lock-free, real-time-safe recording engine capturing **24-bit (or 16-bit) lossless WAV & FLAC** with sample-accurate timeline alignment (`00_Master`, `01_Self` Pre/Post-FX, `02_<Peer>` for up to 32 peers, `Aux1_SharedReverb`, `Aux2_SharedAux2`, and optional `MixMinusSelf`). Drop the entire folder into **any DAW** with zero manual alignment.
- **Room Lock & Member Mix Ratio Snapshots**: Host-enforced P2P **Room Lock** blocks unexpected newcomers via an allow-list and automatically unlocks if the host leaves. **Mix Snapshots** save and recall your full room balance (peer levels, pans, mutes/solos, Aux sends, VCA assignments, and bus states) matched by member name.
- **Modern Audio Foundation (JUCE 8 + Opus 1.6.1)**:
  - **JUCE 8.0.18** brings Direct2D GPU-accelerated rendering on Windows and HarfBuzz typography for sharp CJK and Japanese interfaces.
  - **Opus 1.6.1** powers two selectable session modes: **Low Latency (Music)** for zero-added-latency rehearsal (with optional 16-bit PCM) and **Chat Mode** with **Opus DRED + Deep PLC + in-band FEC** for resilient voice conversations under packet loss.
- **Complete Localization & Live Room Polish**: Native Traditional Chinese (`zh-hant`), Simplified Chinese (`zh-hans`), Japanese (`ja`), English (`en`), and 8 additional locales with instant language switching and UI scaling—plus Room Rename, in-room Chat bubble, translucent Picture-in-Picture (PiP) HUD, synced Metronome, Soundboard, Mic Test, and native **OBS Direct** shared-memory streaming.

---

## Dark-Room Rehearsal Surface & Live Diagnostics

When you want an uncluttered view during rehearsal, the dark-room surface puts every bandmate's speaking status, `Direct UDP` / `UDP Relayed` badge, real-time latency/ping/jitter sparkline, codec readout, volume control, and Shared Reverb wet dock in one glance—with single-click toggles for **Console Mixer**, **Room Lock**, **Low Latency / Chat Mode**, **PiP HUD**, and **Room Chat**.

![SonoRoom 2.0.0 dark-room participant tiles and live network diagnostics](images/sonoroom-readme-simple-room.png)

---

## Signal Flow, Dual Shared Aux & Multi-Track Recording

Every channel strip runs in a RealtimeSanitizer-verified audio engine with zero heap allocations on the audio thread. Monitor balance (Headphone Cue Mix), live broadcast output (OBS Direct), and lossless multi-track stem recording operate independently so your personal headphone adjustments never alter your stream or recorded stems.

![SonoRoom 2.0.0 signal flow, dual shared aux buses, and multitrack stem recording pipeline](images/sonoroom-readme-signal-flow.png)

---

## How SonoRoom Differs from Upstream SonoBus

| Area | SonoRoom 2.0.0 | Upstream SonoBus |
| --- | --- | --- |
| Focus | Standalone online band rehearsal & remote jam sessions with low-end clarity and studio-grade mixing | General-purpose low-latency audio across desktop, DAW plugins, and mobile |
| Joining & server model | No default server; enter `host[:port]` (default `10998`). Room codes & `sonoroom://join/...` deep links embed the server address | Built-in public connection server by default, with optional custom servers |
| NAT traversal & relay | Direct UDP peer-to-peer first, with hardened automatic UDP relay fallback and manual per-peer transport toggle | Peer-to-peer first; relay depends on connection server deployment |
| Audio engine & codecs | JUCE 8.0.18 + Opus 1.6.1 (`128 kbps/ch` default); zero-added-latency Music mode + Chat mode (DRED & Deep PLC); adaptive jitter & safe-latency tuning | Upstream JUCE / Opus stack (`96 kbps/ch` default) and manual/auto latency controls |
| Mixing console & plugin host | Integrated 60fps dark console mixer with 8-slot VST3/AU/LV2 inserts, drag-and-drop copy, FX Chain Presets, A/B compare, Undo/Redo, 4 VCA groups, LUFS + Soft Limiter, and Headphone Cue Mix | Classic mixer & connection UI; built-in per-channel dynamics/EQ |
| Shared effect buses | **Dual Shared Aux**: Shared Aux 1 (room-wide hosted stereo reverb) + Shared Aux 2 (8-slot shared delay/glue bus with MON/STR routing) | Local master reverb per client |
| Recording & room control | One-click 24-bit WAV/FLAC sample-aligned stem recorder (`Master`, `Self`, `Peers`, `Aux 1/2`), host-enforced **Room Lock**, and **Mix Ratio Snapshots** | Built-in recording without shared-aux stem separation, room lock, or mix ratio snapshots |
| Streaming & localization | Native **OBS Direct** shared-memory source plugin (macOS/Windows), complete `zh-hant` / `zh-hans` / `ja` / `en` UI, live language switch, UI scaling, and in-place auto-updates | Broader upstream plugin/mobile targets; no dedicated OBS shared-memory plugin |

> SonoRoom is not intended to replace every SonoBus workflow. If you need DAW plugin exports (VST3/AU/AAX), mobile apps, or the public SonoBus server, use upstream [sonobus.net](https://sonobus.net).

---

## Room Links, Self-Hosted Servers & Room Lock

In the desktop app, enter your display name and a **Server address** (for example `connect.example.com` or `connect.example.com:10998`) before creating a room or opening the **Lobby**. SonoRoom remembers your server address and assumes port `10998` when omitted. There is no default cloud server.

Choose **Create room**, then use **Copy code** (`room:CODE@connect.example.com:10998`) or **Copy link** (`sonoroom://join/CODE@connect.example.com:10998`). Invitees paste the code or click the link to join directly without typing any network settings. Once everyone is in the room, the host can click the **Room Lock** icon to prevent unexpected joins; if the host disconnects, the room unlocks automatically.

![SonoRoom 2.0.0 connection model, automatic UDP relay fallback, and room lock](images/sonoroom-readme-connection.png)

Technical deep dives:
- [Automatic audio relay, safe latency & self-hosting `aooserver`](doc/tokyo-relay.md)
- [Shared reverb host & listener guide](doc/shared-reverb.md)
- [Controlled Taipei–Tokyo VM network benchmark & caveats](doc/benchmark-taipei-tokyo.md)

### Important Audio & Network Guidelines

- **Use wired headphones with a live microphone.** SonoRoom intentionally avoids echo cancellation and automatic noise suppression to preserve musical fidelity.
- **Use wired Ethernet whenever possible.** Wi-Fi jitter and packet loss force larger jitter buffers and higher latency.
- **Audio streams are unencrypted.** Audio flows directly between peers when possible, falling back through your signaling server's UDP relay when strict NAT blocks direct UDP.

---

## Downloading & Installing (v2.0.0)

Prebuilt desktop releases and SHA-256 checksums are published on [GitHub Releases (`v2.0.0`)](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0).

### Windows (`x64`)

- Download **`SonoRoom-windows-x64-setup.exe`** (per-user installer into Local AppData, Start menu shortcut, deep-link registration, no administrator rights required) or **`SonoRoom-windows-x64.zip`** (portable folder with `SonoRoom.exe`).
- Release binaries are currently unsigned and may trigger a Windows SmartScreen prompt. See [CODE_SIGNING.md](CODE_SIGNING.md) for signing status and verification details.
- **Audio & Plugins**: SonoRoom automatically tries installed **ASIO** drivers on first launch and falls back to **WASAPI**. VST3 plugins are scanned from `%CommonProgramFiles%\VST3` and `%LOCALAPPDATA%\Programs\Common\VST3` (`x64`). Only the host of a shared effect needs the plugin installed.
- **Updates**: Installed and writable portable copies support user-approved, checksum-verified in-place updates (can be disabled via **Automatically check for updates** in **Audio Settings**; no background service).

### macOS (Universal `arm64` + `x86_64`, macOS 10.15+)

- Download **`SonoRoom-mac.dmg`** or **`SonoRoom-mac.zip`** from [v2.0.0 Releases](https://github.com/arWai-CW/SonoRoom/releases/tag/v2.0.0) and copy `SonoRoom.app` into `/Applications`.
- Builds are ad-hoc signed and not notarized by Apple. For copies downloaded from official GitHub Releases:
  1. Launch `SonoRoom.app` once; if macOS displays **SonoRoom Not Opened**, click **Done**.
  2. Remove quarantine from `SonoRoom.app` in Terminal, then reopen:
     ```sh
     xattr -dr com.apple.quarantine "/Applications/SonoRoom.app"
     ```
  3. Alternatively, open **System Settings → Privacy & Security → Security** and click **Open Anyway**.
- **Plugins & Low-End Clarity**: SonoRoom hosts both **AU** and **VST3** plugins on macOS. For tight bass and rhythm rehearsals, start at **48 kHz / 128 samples**, plug instruments into a Hi-Z input or DI box, and monitor on wired headphones.

### Linux

SonoRoom does not currently ship prebuilt Linux binaries. Build from source following the [Linux build guide](linux/BUILDING.md) (hosts **LV2** and **VST3** plugins; supports ALSA and JACK).

---

## Streaming Your Mix to OBS

Keep your headphones or audio interface as your primary output in **Audio Settings**. Under **Stream output**, choose one of two paths:

### Option 1: OBS Direct (Recommended — macOS & Windows)

Both the Windows release (`obs-plugin/`) and macOS `.app` bundle include the native **SonoRoom Audio** OBS Studio source plugin—no VB-CABLE or BlackHole required:

1. In SonoRoom **Audio Settings → Stream output**, select **OBS Direct**.
2. Click **Install OBS Plugin** (Windows prompts once for `C:\ProgramData\obs-studio\plugins\`, or choose **Portable OBS...** without admin rights; macOS installs to `~/Library/Application Support/obs-studio/plugins/`).
3. Restart OBS Studio, click **+** under **Sources**, and add **SonoRoom Audio**.

SonoRoom streams 48 kHz stereo audio straight to OBS via shared memory while your ASIO / CoreAudio interface runs untouched.

### Option 2: Virtual Audio Device (All Platforms)

- **Windows**: Install [VB-CABLE](https://vb-audio.com/Cable/) (accessible via **Get VB-CABLE** in Audio Settings), select **CABLE Input (Windows Audio)** as Stream output, and capture **CABLE Output** in OBS.
- **macOS**: Install BlackHole 2ch, select it as Stream output, and capture it in OBS.
- **Linux**: Select an ALSA loopback device or a 2-channel JACK capture client (such as OBS JACK Input Client).

> Keep OBS audio monitoring turned **Off** for the captured source to avoid echo or feedback loops.

---

## Building from Source

SonoRoom 2.0.0 uses **CMake 3.22+**. JUCE 8.0.18 (`deps/juce`), AOO (`deps/aoo`), and `ff_meters` (`deps/ff_meters`) are vendored in this repository; **Opus 1.6.1** is automatically fetched and SHA-256 verified via CMake `FetchContent` (for offline builds, pass `-DFETCHCONTENT_SOURCE_DIR_OPUS=/path/to/opus-1.6.1`).

### macOS

Requires Xcode and CMake >= 3.22:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUniversalBinary=ON -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

Pass `-DUniversalBinary=OFF` for faster single-architecture local builds. The app bundle outputs to `build/SonoBus_artefacts/Release/Standalone/SonoRoom.app`.

### Windows (Visual Studio 2022)

Extract [Steinberg ASIO SDK 2.3.4](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip) (used under GPLv3), then run in PowerShell:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=C:/path/to/ASIOSDK" -DSONOROOM_BUILD_TESTS=ON
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

### Linux

Install system dependencies and build via [linux/BUILDING.md](linux/BUILDING.md), or configure directly with CMake:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSONOROOM_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

### Standalone Unit Tests & Self-Hosted Server

- Run the 20 standalone C++17 unit tests (`-Wall -Wextra -Werror`) without building JUCE:
  ```sh
  bash scripts/run_room_tests.sh
  ```
- To deploy your own signaling + UDP relay + shared-reverb server, follow [Building the headless `aooserver`](doc/tokyo-relay.md#building-the-headless-server).

---

## Audio & Network Foundation

- **Framework**: [JUCE 8.0.18](deps/juce) (vendored with desktop audio/UI patches)
- **Transport**: [AOO (Audio over OSC)](deps/aoo) with SonoRoom UDP relay, shared-reverb, and room-lock extensions
- **Codec**: [Opus 1.6.1](https://opus-codec.org/) with DRED + Deep PLC (Chat mode) and low-delay native SIMD builds (NEON / SSE / AVX2)
- **Realtime Safety**: Continuously verified with LLVM RealtimeSanitizer (RTSan) across randomized audio callback block sizes

---

## License & Credits

SonoBus was originally created by **Jesse Chappell** and contributors and is licensed under the **GPLv3**; SonoRoom remains **GPLv3** (see [LICENSE](LICENSE) and [LICENSE_EXCEPTION](LICENSE_EXCEPTION)).

- **Upstream Repository**: [github.com/sonosaurus/sonobus](https://github.com/sonosaurus/sonobus)
- **AOO Library**: Christof Ressi
- **Soundboard Feature**: Sten Wessel, Hannah Schellekens
- **Documentation & Translations**: Michael Eskin, Tony Becker, RelationLife (Taewook Yang), and community contributors
