# Automatic audio relay and safe latency

On an updated connection server, two updated SonoRoom clients try direct UDP first.
If the peer handshake times out, they try a two-way handshake through the connection
server's existing UDP port. The peer row shows **Direct** or **Relayed**. An established
relayed link stays relayed until the peers reconnect. Users do not have to expose or
forward a local port, but both must be able to send and receive UDP on the server port.
The host enters the connection-server address, for example `your-server.example`.
Room codes and invite links include it, so joiners don't need to enter it separately.
Omit the port to use 10998. Old codes without an address still use the Server address field.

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
replacing its entire AOO directory. The same build includes shared reverb when
run from a SonoRoom revision that contains it. Use a fresh checkout of aooserver
at `81a4cf94cfc0b25a7efa8fdbb4d53a0ecf00f10b`. From the SonoRoom checkout, with
`HEAD` at the revision to deploy:

```sh
AOO_SERVER="$HOME/src/aooserver"
git clone https://github.com/essej/aooserver.git "$AOO_SERVER"
git -C "$AOO_SERVER" switch --detach 81a4cf94cfc0b25a7efa8fdbb4d53a0ecf00f10b

server_patch() {
  git diff -U1 v1.7.4 HEAD -- deps/aoo/lib/src/server.cpp deps/aoo/lib/src/server.hpp \
    deps/aoo/lib/aoo/aoo_net.hpp
}
server_patch | git -C "$AOO_SERVER" apply --check - &&
server_patch | git -C "$AOO_SERVER" apply - &&
cp deps/aoo/lib/src/relay_protocol.hpp "$AOO_SERVER/deps/aoo/lib/src/" &&
make -C "$AOO_SERVER/Builds/LinuxMakefile" CONFIG=Release -j2
```

Choose another empty path if the existing checkout contains deployment changes.
Do not patch `aoo_net.h` or copy SonoRoom's client sources: their changes are for
the app, not the headless server. The C++ client extension methods in
`aoo_net.hpp` default to unsupported when the upstream client does not implement them.

Build on the target architecture. Before replacing the running service binary, keep
the current binary for rollback, smoke-test the new binary on a private test port,
and check that the existing port, blocklist, service user and restart policy are
unchanged. For example, start the new server in a separate terminal:

```sh
"$HOME/src/aooserver/Builds/LinuxMakefile/build/aooserver" -p 10999
```

Run these from the SonoRoom checkout (the second test requires shared reverb):

```sh
python3 scripts/test_aoo_relay.py 10999
python3 scripts/test_shared_reverb.py 10999
```

## Provisioning a replacement relay VM

Use a fresh Ubuntu 24.04 LTS ARM64 VM when the provider offers ARM64 at the
chosen location. The current relay is an Oracle VM running Ubuntu 24.04.4 LTS
on `aarch64`; its public address is not part of the service configuration and
must be replaced wherever clients or invite links use it.

Create a dedicated, non-login service account and install the basic build and
runtime tools as `root` or through `sudo`:

```sh
sudo apt update
sudo apt install -y build-essential git iptables-persistent netfilter-persistent
sudo useradd --system --user-group --home-dir /home/aooserver --shell /usr/sbin/nologin aooserver
sudo install -d -o aooserver -g aooserver /var/log/aooserver
```

Build on the replacement host itself. Do not copy an ARM64 binary to a host
with another architecture. Follow **Building the headless server** above, and
keep the source revision and the relay protocol header in the deployment notes.

### Firewall and service

The relay needs both protocols on port `10998`. Insert these rules without
flushing or reordering the existing rules on a shared host:

```sh
sudo iptables -I INPUT 1 -p udp --dport 10998 -j ACCEPT
sudo iptables -I INPUT 2 -p tcp --dport 10998 -j ACCEPT
sudo netfilter-persistent save
sudo systemctl enable netfilter-persistent
```

The current host persists the rules in `/etc/iptables/rules.v4` using
`iptables-persistent`; `ufw` is not installed. Verify the saved file contains
both rules and inspect the provider's cloud security list as well. The Oracle
security list must allow inbound TCP and UDP `10998`; host iptables alone is
not sufficient.

Install the built binary and create `/etc/systemd/system/aooserver.service`:

```ini
[Unit]
Description=SonoRoom AOO connection server
After=network-online.target
Wants=network-online.target
[Service]
User=aooserver
ExecStart=/usr/local/bin/aooserver -p 10998 -l /var/log/aooserver
Restart=always
RestartSec=2
NoNewPrivileges=true
[Install]
WantedBy=multi-user.target
```

Then enable and start it:

```sh
sudo install -o root -g root -m 0755 Builds/LinuxMakefile/build/aooserver /usr/local/bin/aooserver
sudo systemctl daemon-reload
sudo systemctl enable --now aooserver
sudo systemctl status aooserver --no-pager
sudo ss -lntup | grep 10998
```

Before cutover, keep the old binary as `/usr/local/bin/aooserver.previous`,
start the new build on a private test port such as `10999`, and run both smoke
tests from the SonoRoom checkout. Stop the test process cleanly after the
checks. Do not use `pkill -f` over SSH: this is a shared box and can terminate
unrelated processes.

### Cutover and rollback

1. Provision and validate the replacement VM, including both provider rules
   and host firewall rules.
2. Confirm `systemctl is-enabled aooserver` reports `enabled`, and save the
   output of `systemctl cat aooserver`, `iptables -S INPUT`, and
   `systemctl status aooserver` for the handoff.
3. Test TCP and UDP `10998` from a network outside the VM, then update the
   canonical server address used by the app's room codes, invite links, and
   any DNS record. If DNS is used, lower its TTL before the change.
4. Keep the old relay running until the new endpoint accepts connections and a
   real room can connect and relay audio. Existing rooms may need to reconnect
   because the server address is embedded in new codes and links.
5. After the observation window, stop and disable the old service using its
   normal service name. Do not terminate processes by pattern on a shared
   machine.

To roll back, point DNS/configuration back to the old address, or restore the
previous binary on the same VM, then run `systemctl restart aooserver` and
repeat the external TCP/UDP and room smoke tests. Keep the old VM and binary
until rollback has been verified.
