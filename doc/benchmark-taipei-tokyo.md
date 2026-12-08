# Taipei–Tokyo online rehearsal benchmark

**Question:** Is SonoRoom a better choice than SonoBus or Yamaha SYNCROOM for musicians in Taipei and Tokyo? The target is **under 30 ms one-way audio**, with audible bass and reliable setup. Server RTT is not audio latency. A relay that makes a session possible is a different win from a relay that makes it faster.

**Verdict:** SonoRoom's clearest advantage is **getting audio through when direct UDP is blocked**: 3/3 trials carried audio via the relay, versus 0/3 for SonoBus. On the good route it was slightly faster overall, but neither app reliably came in under 30 ms; bass was similar. Both struggled under jitter and loss, with more near-silent audio in SonoRoom. Yamaha does not officially cover Taiwan in the cited FAQ, but we did not measure SYNCROOM audio, so a three-way performance win is not established.

## Public network measurements — 2026-12-08, 05:11 UTC

[Globalping](https://globalping.io/) sampled multiple networks in Taipei and Tokyo. The Tokyo endpoint is Vultr's **public** Tokyo test host, not the SonoRoom relay or a musician's connection. The Taipei-to-Tokyo test measures round trips, not the direction-specific delay. Probes may be in data centers; this is not a representative sample of residential ISPs.

| Public target / measurement | Taipei | Tokyo |
| --- | --- | --- |
| [Tokyo reference, ICMP ping](https://api.globalping.io/v1/measurements/2kmLEHrcvuVA77ule00021e5f) | Per-probe mean RTT **32.2, 43.6, 54.9, 133.8 ms**; 48/48 replies | **1.0–1.5 ms** per-probe means; 36/36 replies |
| [Tokyo reference, ICMP MTR](https://api.globalping.io/v1/measurements/2HkC3LfWr6TW4gmhp00021e5f) | Destination mean RTT **30.3–55.4 ms**; per-probe mean jitter **0.1–1.2 ms**; 32/32 replies | **1.7–1.8 ms** RTT; **0.2–1.3 ms** jitter; 24/24 replies |
| [SonoBus public lobby, ICMP ping](https://api.globalping.io/v1/measurements/2iRoOf5QOAoEoHkAU00021e5f) | 0/48 ICMP replies; no RTT observation | 0/36 ICMP replies; no RTT observation |
| [SonoBus public lobby, TCP MTR on 10998](https://api.globalping.io/v1/measurements/2EDWOkGIjQNN8WCBT00021e5f) | Destination mean RTT **174.4–190.5 ms** with 9/24 destination replies | **172.1–173.6 ms** with 16/16 destination replies |

TCP MTR reply counts are not a measured application packet-loss rate. The SonoBus public lobby is for signalling; its higher RTT is not added to steady-state direct audio. No verified public Yamaha endpoint was used, and no private relay address was sent to Globalping. On the slowest observed reference route, halving RTT gives about **67 ms**, already over the 30 ms goal before buffers **if** the path is symmetric. No single profile can stand for all Taipei–Tokyo routes.

## Controlled audio test

Sources: SonoRoom `754aec3200c4c201ff7e27acef1e380cbd7f0556`, SonoBus `35f1062dab196b9838a4bb529c4bf6592b7f5987` (also their merge base), and [aooserver](https://github.com/essej/aooserver) `81a4cf94cfc0b25a7efa8fdbb4d53a0ecf00f10b` with SonoRoom's server extension. Both apps use that same local server to hold signalling and placement constant; neither uses the public lobby. Release standalone builds, headless, fresh per-peer settings except for forcing native JACK, Linux 6.8, JACK2 dummy at 48 kHz / 128 samples, no physical ADC/DAC. Same host and sample clock; the network namespaces are isolated.

| Profile | Effective emulated Taipei leg in each direction | Topology |
| --- | --- | --- |
| City | 18 ms delay ± 1 ms netem normal jitter; no injected loss | Direct allowed; a lower-latency route consistent with several observed probes |
| Stress | 28 ms delay ± 8 ms netem normal jitter; 1% independent injected packet loss | Direct allowed; synthetic, not an estimate of typical loss |
| Blocked direct | Same as City | Peer-to-peer UDP dropped in both directions; server TCP/UDP still allowed |

Delay is applied in both directions on the Taipei link. The server and second peer share the emulated Tokyo switch without a separate Tokyo metro/access delay. This models one cross-city leg whether direct or relayed, not the delay of the deployed relay. Blocking direct UDP is a test of one failure class, not a full emulation of every NAT. No ports were opened on a shared server.

One sender transmits a continuous seven-tone signal (30, 40, 55, 80, 110, 160 and 200 Hz) and an 8 ms deterministic broadband marker once a second. A JACK client generates the signal and captures the remote output on the same sample clock. The runner waits 12 s after launching both peers, then captures 25 s. Analysis discards the first three and last one seconds. It reports marker-derived one-way latency (normalized cross-correlation, threshold 0.35), relative tone gains in the second half of each successfully aligned second, and the fraction of 10 ms windows more than 20 dB below median receive RMS. This last measure catches near-silence, not every audible glitch: packet concealment, clipping and short discontinuities can escape it, and JACK xruns and networking can both contribute. Signal gain includes application pan/mix; compare the shape over frequency as well as absolute levels. A silent output is a connection failure for this test, not zero latency or zero dropouts.

### Results

Three fresh trials per app and profile. The latency columns are ranges across **per-trial** summaries, not pooled percentiles. All per-trial values, marker counts and tone gains are in [the raw metrics](../scripts/bench/results-2026-12-08.jsonl).

| Profile | App | Audio established | One-way median (ms) | One-way p95 (ms) | Near-silent 10 ms windows |
| --- | --- | ---: | ---: | ---: | ---: |
| City | SonoRoom | 3/3 | **28.83–33.17** | 35.50–37.67 | 0–0.048% |
| City | SonoBus | 3/3 | **30.83–36.17** | 33.33–42.17 | 0–0.095% |
| Stress | SonoRoom | 3/3 | 140.00–177.33 | 191.28–211.83 | **6.952–8.238%** |
| Stress | SonoBus | 3/3 | 127.92–171.58 | 152.79–208.33 | **5.810–7.476%** |
| Blocked direct | SonoRoom | **3/3** | 36.50–40.67 | 37.50–46.00 | 0–0.190% |
| Blocked direct | SonoBus | **0/3** | — | — | — |

- **City:** Median of the three trial medians was **32.33 ms vs 34.17 ms**. SonoRoom had the lower median in two of three matched trials. All 63 latency markers were found per app, but neither app achieved p95 below 30 ms in any trial. The median gain across the seven bass tones varied by at most **0.09 dB within any City trial** for either app; this test shows no meaningful low-frequency level advantage between these Opus defaults. It does not compare PCM, bass transients or subjective audibility in a mix.
- **Stress:** Each app yielded 58 of 63 markers; missing markers aren't counted in latency percentiles, so the table can understate disruption. SonoRoom had more near-silent windows in each matched trial. This profile exceeded the rehearsal latency goal for both apps; a reachable room is not necessarily playable in time.
- **Blocked direct:** Both apps joined the room on the test server in all six trials. The direct-UDP drop rules counted 98 packets per peer in each trial; a packet-header spot check in the third SonoRoom trial also showed sustained traffic through server UDP/10998. SonoRoom recovered audio without port forwarding; SonoBus received none. This confirms fallback on the isolated fixture, not reachability, speed or capacity of the deployed service.

For a Taipei–Tokyo rehearsal, try SonoRoom first if a compatible relay is available and the players' networks cannot connect directly. For a latency-critical performance, test the actual pair of connections before booking: on direct-capable links the small City difference does not show a decisive advantage, and on a poor path neither app met the latency goal.

## Which differences are in the products?

| | SonoRoom | SonoBus | Yamaha SYNCROOM (vendor docs only) |
| --- | --- | --- | --- |
| Join workflow | Nickname and host-configured server; room code / `sonoroom://join/…` link carries the server address for joiners | Nickname and private/public group; default connection server and shareable link already exist ([guide](https://github.com/sonosaurus/sonobus/blob/35f1062dab196b9838a4bb529c4bf6592b7f5987/doc/SonoBus%20User%20Guide.md)) | Yamaha Music ID; rooms and room management server |
| Audio path | Direct first; two supported peers can fall back via a compatible UDP relay | Peer-to-peer; guide suggests a direct connection or port forwarding when NAT interferes | Yamaha says its room server handles entry and exit; audio between members is normally direct. Yamaha documents IPv6 and UPnP considerations, not a general-purpose fallback guarantee |
| Audio and buffers | Default **Opus 128 kbps/ch**, not PCM. Automatic safe latency guards flagged formats and adapts device buffers; per-peer jitter handling probes and reacts to observed loss. PCM options are also available. | Default **Opus 96 kbps/ch**; PCM options and automatic jitter sizing are already present. | 44.1/48 kHz, lossless/uncompressed/compressed modes, and adaptive jitter buffering. Yamaha's suggested ASIO setting (64–128 samples, described as 2–4 ms) is a device setting, not Taipei–Tokyo end-to-end latency. |
| Taiwan | Requires a reachable host-configured server; Taiwan–Japan residential coverage not established here | Public lobby responded to sampled TCP probes; that does not prove peer audio will connect | [Yamaha's global FAQ](https://syncroom.yamaha.com/global/v2/play/faq/index_pc.html) describes service for **Japan and South Korea** (dated June 2023) and disclaims responsibility outside them. That is not evidence that use in Taiwan is technically blocked. |

Sources: [SonoRoom relay and safe latency](tokyo-relay.md), [Yamaha NETDUETTO overview](https://syncroom.yamaha.com/global/about/), [Yamaha FAQ](https://syncroom.yamaha.com/global/v2/play/faq/index_pc.html), [Yamaha desktop manual](https://syncroom.yamaha.com/global/v2/play/manual/index_pc.html), [Yamaha supported platforms](https://syncroom.yamaha.com/global/v2/play/dl/). The cited Yamaha material does not establish a wire codec name or a production server location. Yamaha does not supply a supported Linux client, so there are no SYNCROOM lab audio numbers.

## Reproduce

Clone both apps at the pinned revisions and build `SonoBus_Standalone` in Release as in [Linux building](../linux/BUILDING.md). For the private test server, follow [the aooserver build recipe](tokyo-relay.md#building-the-headless-server) with the **SonoBus revision above** as the diff base in place of `v1.7.4`; do not deploy it. Use a Linux machine with JACK2 (`jackd2` and `libjack-jackd2-dev`), a C compiler, NumPy/SciPy, `iproute2`, `iptables`, a working X display, and passwordless sudo for creating disposable network namespaces:

```sh
python3 scripts/bench/network.py                  # Replay public results while retained by the API
python3 scripts/bench/network.py --fresh          # Resample only the public endpoints above

python3 scripts/bench/run_audio.py \
  --sonoroom /path/to/SonoRoom --sonobus /path/to/SonoBus \
  --server /path/to/aooserver --out "$HOME/bench-$(date +%s)"
python3 -m unittest discover -s scripts/bench
```

The runner writes raw audio, logs and traffic counters to the output directory and emits JSON lines to stdout. The benchmark used non-real-time JACK with a 256 MiB process memlock limit. Exact-zero runs at least as long as a JACK period are reported alongside the quiet-window metric; a single callback aligned to a repeated JACK frame or a nearby xrun is marked separately, not subtracted. The numbers include JACK scheduling and both apps but cannot substitute for physical interface measurements. To validate a performance booking, run both endpoints with the **actual** interfaces and wired links, verify connection state and the one-way audio path in both directions, and repeat over several minutes with the full ensemble. A synchronized capture on supported Windows/macOS hardware would enable a direct SYNCROOM comparison.

For a controlled outage on SonoRoom, add `--apps sonoroom --profiles stress --outage-ms 50` (or `80`) to the command above. This fixes the peer jitter buffer at 15 ms and adds 100% netem loss at receiver ingress around 10 seconds into the capture, without replacing the Stress path's delay, jitter or random loss. Output includes the bounds on outage duration from the two `tc` calls, the exact-zero runs through 150 ms after the gate reopens, and netem drop counters in `routing.log`. For A/B, add `--baseline /path/to/baseline/sonobus`; the runner starts one build at a time and alternates the order on successive trials. Omit `--outage-ms` to compare the builds with their default jitter settings.
