# SonoRoom

SonoRoom is a GPLv3 fork of [SonoBus](https://github.com/sonosaurus/sonobus) by Jesse Chappell and contributors. It keeps SonoBus's low-latency audio engine, but reshapes the product around self-hosted online rehearsal rooms: fast joining, clearer room state, relay recovery, and network diagnostics for musicians playing together in real time.

![SonoRoom dark-room rehearsal interface](images/sonoroom-readme-hero.png)

## How SonoRoom differs from SonoBus

| Area | SonoRoom | Upstream SonoBus |
| --- | --- | --- |
| Focus | Online band rehearsal and jam sessions, with bass and other low instruments in mind | General-purpose low-latency audio for music, podcasts, sessions, and remote recording |
| Joining a room | A room code or `sonoroom://join/...` link carries both the room and its server, so invitees can paste or open it without copying network settings | Group name or link, normally using the default connection server |
| Server model | No default server: the host enters `host[:port]` explicitly; port `10998` is assumed when omitted | Built-in public connection server by default, with optional custom servers |
| NAT and relay | Direct peer audio first, with hardened fallback through a compatible UDP relay when direct UDP cannot connect | Peer-to-peer audio first, with relay support dependent on the connection server and deployment |
| Latency and loss | Opus 128 kbps/ch by default, adaptive jitter buffering driven by measured variation and loss, packet-reorder tolerance, brief-loss concealment, and automatic reconnection | Opus 96 kbps/ch by default, manual and automatic latency controls, and the upstream packet recovery behavior |
| Room interface | A simple dark-room surface with participant tiles, live meters, mute and volume controls, connection badges, per-peer latency/jitter, and a mic test | The full mixer and connection-oriented interface up front |
| Shared effects | One room member can host a shared stereo reverb plugin for the whole room; listeners control their own wet level | Each client uses its local master reverb |
| Streaming | Optional stereo stream output for OBS without giving up the main monitoring device | No dedicated OBS stream-output path |
| Language and platform polish | Multi-language room UI (`en`, `zh-hant`, `zh-hans`, `ja`, etc.), UI scaling, desktop audio-device settings, Windows/macOS installers, in-place auto-updates, and deep-link registration | Broader upstream platform and plugin coverage, including mobile releases |

## Simple Room UI and Mixer (1.11–1.16)

SonoRoom centres the desktop app on a single dark-room Simple view. The first screen is only for joining or creating a room; once inside, participant tiles combine meters, mute and volume controls, direct/relay badges, latency, jitter and loss diagnostics. A built-in mic test, shared reverb (including per-peer and global pre-fader send), Studio One-style participant mixer (with per-user receive insert chains, Master FX strip, effect presets, dual L/R peak meters, Send Channels, and non-destructive stereo pan width), per-user metronome controls, language switcher, and UI scaling stay in the same window, while **Advanced** still opens the full SonoBus-style mixer and connection settings.

![Simple Room participant tile with live network diagnostics](images/sonoroom-readme-simple-room.png)

SonoRoom is not a drop-in replacement for every SonoBus use case. If you want the upstream mobile apps, the public SonoBus server, or the exact upstream interface, use [sonobus.net](https://sonobus.net).

## What remains SonoBus underneath

SonoRoom still uses the SonoBus audio core: high-quality peer-to-peer audio, uncompressed PCM or Opus compression, per-user quality and latency controls, input compression, noise gate, EQ, recording, soundboard playback, and detailed network statistics. It also keeps SonoBus's important constraints:

- Use headphones with a live microphone. SonoRoom does not use echo cancellation or automatic noise reduction.
- Wired ethernet is strongly recommended. WiFi jitter and packet loss require larger safety buffers.
- Audio data is not encrypted. Audio goes directly between peers when possible, with relay fallback through the connection server when supported.

## Room links and servers

In the desktop app, enter your name and a **Server address** (for example, `your-server.example` or `your-server.example:10999`) before creating a room or opening the **Lobby**. SonoRoom remembers it and uses port `10998` if you omit the port. There is no default server.

Choose **Create room**, then use **Copy code** (`room:CODE@your-server.example[:port]`) or **Copy link** (`sonoroom://join/CODE@your-server.example[:port]`). Invitees can paste either into SonoRoom to join without typing the address. Old codes and links without an address still use the **Server address** field. **Advanced** opens the full mixer and connection settings. macOS, the Linux desktop launcher, and the Windows installer register the link scheme.

![SonoRoom connection model diagram](images/sonoroom-readme-connection.png)

Technical details: [automatic audio relay and safe latency](doc/tokyo-relay.md) · [shared reverb](doc/shared-reverb.md)

## Measured network differences

The controlled Taipei–Tokyo VM benchmark compares pinned SonoRoom and SonoBus builds on the same local signalling server. In that fixture, SonoRoom reached the 38.5 ms City p95 target in 5/5 trials versus 3/5 for SonoBus, and delivered audio in 3/3 blocked-direct trials versus 0/3. These are not guarantees for residential connections, but they show which networking differences are intentional and testable. See [the full benchmark, methodology, and caveats](doc/benchmark-taipei-tokyo.md).

# Installing

## Try SonoRoom on Windows

Download `SonoRoom-windows-x64-setup.exe` from [GitHub Releases](https://github.com/arWai-CW/SonoRoom/releases).
Setup installs into your account's Local AppData folder and adds a Start menu
shortcut without requiring administrator rights. Or extract
`SonoRoom-windows-x64.zip` and open `SonoRoom.exe` without installing it.
Unsigned builds may trigger a Windows warning about an unknown publisher.
See the [Code signing policy](CODE_SIGNING.md) for signing status and privacy details.

SonoRoom tries an installed ASIO driver on first launch and falls back to WASAPI
if none is usable. You can change the audio device in Settings. The shared
reverb scanner looks in `%CommonProgramFiles%\VST3` and
`%LOCALAPPDATA%\Programs\Common\VST3` for x64 VST3 effects. Only the host needs
to install the reverb plugin.

Installed copies and writable portable copies can download and run a verified
in-place update after you approve it (non-writable portable folders open the
release page instead). You can disable the launch check in Settings; there is
no background update service.

For a Windows source build, extract [Steinberg's ASIO SDK 2.3.4](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip)
(used under GPLv3), then build with Visual Studio 2022:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=C:/path/to/ASIOSDK"
cmake --build build --config Release --target SonoBus_Standalone
```

## Try SonoRoom on Mac

Download `SonoRoom-mac.dmg` or `SonoRoom-mac.zip` from [GitHub Releases](https://github.com/arWai-CW/SonoRoom/releases) (requires macOS 10.15 or later). Open the DMG or unzip the ZIP, then move `SonoRoom.app` to Applications. Standalone copies installed in a writable folder (not App Translocated) also support approved in-place updates.

The preview is ad-hoc signed, not notarized by Apple. Only follow these steps for a copy you downloaded from this project's GitHub Releases:

1. Open SonoRoom from Applications. If macOS shows **SonoRoom Not Opened** with only **Move to Trash** and **Done**, choose **Done**.
2. Open Terminal and run the following for the copy installed in Applications, then reopen SonoRoom. This removes quarantine only from that app; it does not disable Gatekeeper.

   ```sh
   xattr -dr com.apple.quarantine "/Applications/SonoRoom.app"
   ```

3. Alternatively, open **System Settings → Privacy & Security**, scroll to **Security**, and click **Open Anyway** next to the SonoRoom message. This may require an administrator password. Confirm **Open**.

For clear bass, start at **48 kHz / 128 samples** in Audio Settings, plug the bass into your interface's **Hi-Z/instrument input** or a **DI box**, and use **wired headphones**. On a stable connection, try 16-bit PCM; if that drops out, try Opus at 96–128 kbps per channel.

Upstream SonoBus builds are still available at [sonobus.net](https://sonobus.net).

## Linux

SonoRoom does not currently publish a Linux binary release. Build it yourself following the [build instructions](#on-linux) below. The Debian and Snap packages at [sonobus.net/linux.html](https://sonobus.net/linux.html) are upstream SonoBus packages, not SonoRoom builds.

## Send your mix to OBS

Keep your headphones or interface selected as the main output in the desktop app's
**Audio Settings**. Under **Stream output**, you have two ways to send your stereo mix:

### Option 1: OBS Direct (Recommended — No VB-CABLE or BlackHole needed)

Both the Windows installer / Portable ZIP (`obs-plugin/`) and macOS `.app` bundle
include the native **SonoRoom Audio** OBS Studio source plugin (OBS Direct is
available on macOS and Windows; Linux uses Option 2 below). Nothing is installed
into OBS until you choose to:

1. Under **Stream output**, select **OBS Direct**.
2. Click **Install OBS Plugin** (on Windows, this prompts once for permission to copy
   the plugin into `C:\ProgramData\obs-studio\plugins\`; if you use Portable OBS, click
   **Portable OBS...** to pick its folder without admin rights; on macOS, it installs
   directly into `~/Library/Application Support/obs-studio/plugins/`).
3. Restart OBS Studio, click **+** under **Sources**, and add **SonoRoom Audio**.

Your main ASIO / CoreAudio device continues running untouched while SonoRoom streams
48 kHz stereo audio directly to OBS via shared memory.

### Option 2: Virtual audio device (VB-CABLE / BlackHole / ALSA / JACK)

- **Windows:** if VB-CABLE is not installed, click **Get VB-CABLE** next to
  **Stream output** to open the [official download page](https://vb-audio.com/Cable/).
  After installing, reopen Audio Settings or restart SonoRoom. Keep your ASIO
  interface as the main device and select **CABLE Input (Windows Audio)** under
  **Stream output**. In OBS, add **CABLE Output** as an **Audio Input Capture**
  source. The stream uses shared-mode WASAPI independently of the ASIO device.
- **macOS:** install a virtual device such as BlackHole 2ch. Select it in SonoRoom
  and add the same device as an **Audio Input Capture** source in OBS.
- **Linux:** select an ALSA loopback playback device or a JACK capture client
  (for example, an OBS JACK Input Client with two channels). For ALSA, capture
  the corresponding loopback input in OBS.

SonoRoom does not install a virtual audio driver. The stream includes the first
two channels of your main mix, including peers and any local input you monitor.
It follows your existing levels, mute and solo settings. Use headphones and
leave OBS monitoring off to avoid echo or feedback. Select **Off** to stop
streaming audio to the device.

# Building

The upstream SonoBus repository is at
[github.com/sonosaurus/sonobus](https://github.com/sonosaurus/sonobus).

To build from source on macOS and Windows, all of the dependencies are a part of this GIT repository, including prebuilt Opus libraries. 
The build now uses [CMake](https://cmake.org) 3.15 or above on macOS, Windows, and Linux platforms, see
details below.

### On macOS

Make sure you have [CMake](https://cmake.org) >= 3.15 and XCode. Then run:
```
./setupcmake.sh
./buildcmake.sh
``` 
The resulting application and plugins will end up under `build/SonoBus_artefacts/Release`
when the build completes. If you would rather have an Xcode project to look
at, use `./setupcmakexcode.sh` instead and use the Xcode project that gets
produced at `buildXcode/SonoBus.xcodeproj`.

### On Windows

You will need [CMake](https://cmake.org) >= 3.15, and  Visual Studio 2022
installed. You'll also need Cygwin installed if you want to use the scripts
below, but you can also use CMake in other ways if you prefer.

```
./setupcmakewin.sh
./buildcmake.sh
``` 
The resulting application and plugins will end up under `build/SonoBus_artefacts/Release`
when the build completes. The MSVC project/solution can be found in
build/SonoBus_artefacts as well after the cmake setup step.


### On Linux

The first thing to do in a terminal is go to the Linux directory:

    cd linux

And read the [BUILDING.md](linux/BUILDING.md) file for
further instructions.


# License and 3rd Party Software

SonoBus was written by Jesse Chappell and is licensed under the GPLv3; SonoRoom remains GPLv3 as a fork. The full license text is in the LICENSE file. Some dependencies have their own more permissive licenses.

It is built using JUCE 6 (slightly modified on a public fork) and AOO (Audio over OSC), which also uses the Opus codec. The source for those forks is included in this repository with `git-subrepo`.


The upstream fork references are:

> https://github.com/essej/JUCE  in the sono6good branch.

> https://github.com/essej/aoo.git   in the sono branch.


To run your own connection server, you can build the headless aooserver code at

> https://github.com/essej/aooserver

The standalone SonoBus application also provides a connection server internally,
which you can connect to on port 10999, or port forward TCP/UDP 10999 from your internet
router to the machine you are running it on.


# Thanks

Thanks for everyone involved in testing, especially to Christof Ressi for
the AOO library.

### Software development credits:

- For designing and implementing the Soundboard feature:
    - Sten Wessel
    - Hannah Schellekens

### Documentation credits:
 - Michael Eskin
 - Tony Becker

### Translation credits:
 - RelationLife (Taewook Yang)
 
