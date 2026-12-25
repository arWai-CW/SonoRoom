# Shared reverb

All players who want the wet return need a SonoRoom build with Shared reverb,
and the room must be on a signaling server built with this feature. Older
clients can continue to exchange their normal audio but do not receive the
shared return. An older server cannot grant the host slot.

1. Join the room and open **Shared reverb** from the Simple Room drawer (or **Mixer** in the Advanced view).
2. **Scan installed plugins** and choose a stereo reverb. SonoRoom hosts VST3
   on desktop, AU on macOS, and LV2 on Linux. Scan results are remembered
   across restarts and app updates; scan again after installing or updating
   plugins. Only the person hosting needs to install and license the plugin.
3. Use **Open plugin editor** to set the plugin output to 100% wet, then
   confirm **Plugin is set to 100% wet** and **Start hosting**. Plugins do not
   have a common wet/dry parameter, so SonoRoom cannot set or verify this
   for you. A dry component in the plugin output will arrive as delayed dry audio.
4. Each player can change their own wet level or turn off **Hear shared
   reverb** without changing what anyone else hears. The host can also toggle
   **Pre-fader send** (globally or per participant) to feed the shared reverb
   before participant volume faders.

The signaling server grants the slot to the first room member to claim it
and releases it when they stop hosting or leave. The return travels on a
separate stereo Opus stream via each peer's existing direct or relayed
connection. It is mixed into local playback, never back into the send bus.

The host sends the same wet mix to every listener. If you stop sending to
one player but keep sending to the host, that player can still hear your
reverb through the host's return. To keep your audio out of the shared wet
mix, stop sending to the host too.

Build the headless signaling server from the shared-reverb revision using
[the aooserver build and smoke-test instructions](tokyo-relay.md#building-the-headless-server).
Run the relay and room-ownership tests against the new binary before deploying it.
