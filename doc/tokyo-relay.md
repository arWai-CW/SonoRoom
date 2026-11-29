# Automatic audio relay and safe latency

On an updated connection server, two updated SonoRoom clients try direct UDP first.
If the peer handshake times out, they try a two-way handshake through the connection
server's existing UDP port. The peer row shows **Direct** or **Relayed**. An established
relayed link stays relayed until the peers reconnect. Users do not have to expose or
forward a local port, but both must be able to send and receive UDP on the server port.
No default connection-server address has changed.

Legacy clients can still use the lobby and direct audio. Both endpoints must support
relay for a pair to fall back. The server negotiates the capability on the existing TCP
connection and uses session keys and a UDP challenge to verify return reachability
at each client's UDP IP and port. The UDP IP need not match the TCP peer IP:
carrier-grade NAT can assign different public IPs to TCP and UDP. Forwarding still
requires the verified UDP endpoint and current shared room membership. The 2 MiB/s
cap (128 KiB burst) applies per sender across all recipients; incoming streams don't
share a receiver's quota. The transport does not add encryption to AOO.

**Audio Settings → Automatic safe latency** is enabled by default in the standalone
app. It avoids send formats flagged for bass dropouts and starts device-buffer
tuning at the lowest supported setting of at least 128 samples. After device xruns it
tries the next larger setting; it probes downward after a stable window. It does not
restart the device during a server session, peer connection, or recording. Network
jitter is tuned independently for each peer in **Auto**: it can step up on drops and
probe down after the stream stabilizes. Choose **Manual** in the peer receive options
to override jitter tuning. Plugin hosts remain in charge of their own device buffer.
Codec restrictions are a guardrail, not a live measurement of bass in someone else's
performance.

## Building the headless server

The regular [aooserver](https://github.com/essej/aooserver) console application
has an additional IP blocklist API; keep that checkout's server changes rather than
replacing its entire AOO directory. With a clean aooserver checkout at
`81a4cf94cfc0b25a7efa8fdbb4d53a0ecf00f10b`, run from the SonoRoom relay branch
(`AOO_SERVER` points to the aooserver checkout):

```sh
git diff v1.7.4 HEAD -- deps/aoo/lib/src/server.cpp deps/aoo/lib/src/server.hpp \
  | git -C "$AOO_SERVER" apply --check -
git diff v1.7.4 HEAD -- deps/aoo/lib/src/server.cpp deps/aoo/lib/src/server.hpp \
  | git -C "$AOO_SERVER" apply -
cp deps/aoo/lib/src/relay_protocol.hpp "$AOO_SERVER/deps/aoo/lib/src/"
make -C "$AOO_SERVER/Builds/LinuxMakefile" CONFIG=Release -j2
```

Build on the target architecture. Before replacing the running service binary, keep
the current binary for rollback, smoke-test the new binary on a private test port,
and check that the existing port, blocklist, service user and restart policy are
unchanged. To test legacy signaling, relay authentication, room isolation and the cap
on a local instance, run `python3 scripts/test_aoo_relay.py <local-port>`.
