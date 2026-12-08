
# SonoRoom

SonoRoom is a GPLv3 fork of [SonoBus](https://github.com/sonosaurus/sonobus) by Jesse Chappell and contributors.

In the desktop app, enter your name and a **Server address** (for example, `your-server.example` or `your-server.example:10999`) before creating a room or opening the **Lobby**. SonoRoom remembers it and uses port `10998` if you omit the port. There is no default server.

Choose **Create room**, then use **Copy code** (`room:CODE@your-server.example[:port]`) or **Copy link** (`sonoroom://join/CODE@your-server.example[:port]`). Invitees can paste either into SonoRoom to join without typing the address. Old codes and links without an address still use the **Server address** field. **Advanced** opens the full mixer and connection settings. macOS, the Linux desktop launcher, and the Windows installer register the link scheme.

SonoBus is an easy to use application for streaming high-quality, low-latency peer-to-peer audio between devices over the internet or a local network.

Simply choose a unique group name (with optional password), and instantly connect multiple people together to make music, remote sessions, podcasts, etc. Easily record the audio from everyone, as well as playback any audio content to the whole group.

Connects multiple users together to send and receive audio among all in a group, with fine-grained control over latency, quality and overall mix. Includes optional input compression, noise gate, and EQ effects, along with a master reverb. All settings are dynamic, network statistics are clearly visible.

Works as a standalone application on macOS, Windows, iOS, and Linux, and as an audio plugin (AU, VST) on macOS and Windows. Use it on your desktop or in your DAW, or on your mobile device.

Easy to setup and use, yet still provides all the details that audio nerds want to see. Audio quality can be instantly adjusted from full uncompressed PCM (16, 24, or 32 bit) or with various compressed bitrates (16-256 kbps per channel) using the low-latency Opus codec, and you can do this independently for any of the users you are connected with in a group.


<img src="https://sonobus.net/assets/images/sonobus_screenshot.png" width="871" />

**IMPORTANT TIPS**

SonoBus does not use any echo cancellation, or automatic noise
reduction in order to maintain the highest audio quality. As a result, if you have a live microphone signal you will need to also use headphones to prevent echos and/or feedback.

For best results, and to achieve the lowest latencies, connect your computer with wired ethernet to your router if you can. Although it will work with WiFi, the added network jitter and packet loss will require you to use a bigger safety buffer to maintain a quality audio signal, which results in higher latencies.

SonoBus does NOT currently use any encryption for the data
communication, so while it is unlikely that it will be
intercepted, please keep that in mind. Audio is sent directly between peers
when possible, with a fallback through the connection server if it supports audio relay.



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

Installed copies can download and run a verified update after you approve it;
portable copies open the release page instead. You can disable the launch check
in Settings; there is no background update service.

For a Windows source build, extract [Steinberg's ASIO SDK 2.3.4](https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.4_2025-10-15.zip)
(used under GPLv3), then build with Visual Studio 2022:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DASIO_SDK_DIR=C:/path/to/ASIOSDK"
cmake --build build --config Release --target SonoBus_Standalone
```

## Try SonoRoom on Mac

Download `SonoRoom-mac.dmg` or `SonoRoom-mac.zip` from [GitHub Releases](https://github.com/arWai-CW/SonoRoom/releases). Open the DMG or unzip the ZIP, then move `SonoRoom.app` to Applications.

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

There are packages available for Debian-based Linux distributions as well as a Snap package. See installation instructions at [sonobus.net/linux.html](https://sonobus.net/linux.html).

Or if you prefer, you can build it yourself following the [build instructions](#on-linux) below.

## Send your mix to OBS

Keep your headphones or interface selected as the main output in the desktop app's
**Audio Settings**. Under **Stream output**, select a separate stereo destination:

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

The original GitHub repository for this project is at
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

You will need [CMake](https://cmake.org) >= 3.15, and  Visual Studio 2017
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

SonoBus was written by Jesse Chappell, and it is licensed under the GPLv3, the full license text is in the LICENSE file. Some of the dependencies have their own more permissive licenses.

It is built using JUCE 6 (slightly modified on a public fork), and AOO (Audio over OSC), which also uses the Opus codec. I'm using the very handy tool `git-subrepo` to include the source code for my forks of those software libraries in this repository.


My github forks of these that are referenced via `git-subrepo` in this repository are:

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
 
