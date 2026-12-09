# Taipei–Tokyo online rehearsal benchmark

**Question:** Is SonoRoom a better choice than SonoBus or Yamaha SYNCROOM for musicians in Taipei and Tokyo? This round checks SonoRoom against **38.5 ms one-way p95 on City** and looks for audio gaps. The original **under 30 ms** goal is a stricter reference, not the pass bar. Server RTT is not audio latency. A relay that makes a session possible is a different win from a relay that makes it faster.

**Verdict:** In this VM fixture, SonoRoom met the **38.5 ms City p95 target in 5/5 trials** versus 3/5 for SonoBus, and delivered audio in **3/3 blocked-direct trials versus 0/3**. It also had lower latency and fewer gaps in Stress, though one short zero run there was classified as an application gap. SonoBus reported lower latency on its surviving forced-outage markers but lost substantially more audio. These are measured advantages on the tested paths, not a proven win on live Taipei–Tokyo connections or over SYNCROOM.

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

Sources: SonoRoom main `160d81be05120ed50320cdbbecdda1c045c09225` (includes the outage and latency fixes from #27 and #33), SonoBus `35f1062dab196b9838a4bb529c4bf6592b7f5987` (same baseline as the earlier round), and [aooserver](https://github.com/essej/aooserver) `81a4cf94cfc0b25a7efa8fdbb4d53a0ecf00f10b` with SonoRoom's server extension. Both apps use that same local server to hold signalling and placement constant; neither uses the public lobby. Release standalone builds, headless, on a Linux VM with non-realtime JACK2 dummy at 48 kHz / 128 samples and no physical ADC/DAC. Same host and sample clock; the network namespaces are isolated. The automatic-buffer trials used fresh per-peer settings except for forcing JACK. The outage trials requested a fixed 15 ms peer buffer on both apps and dropped receiver ingress for 50 or 80 ms on top of Stress.

| Profile | Effective emulated Taipei leg in each direction | Topology |
| --- | --- | --- |
| City | 18 ms delay ± 1 ms netem normal jitter; no injected loss | Direct allowed; a lower-latency route consistent with several observed probes |
| Stress | 28 ms delay ± 8 ms netem normal jitter; 1% independent injected packet loss | Direct allowed; synthetic, not an estimate of typical loss |
| Blocked direct | Same as City | Peer-to-peer UDP dropped in both directions; server TCP/UDP still allowed |

Delay is applied in both directions on the Taipei link. The server and second peer share the emulated Tokyo switch without a separate Tokyo metro/access delay. This models one cross-city leg whether direct or relayed, not the delay of the deployed relay. Blocking direct UDP is a test of one failure class, not a full emulation of every NAT. No ports were opened on a shared server.

**City latency budget:** 18 ms network + 2.67 ms capture period + 2.50 ms Opus lookahead + 6.10–6.50 ms jitter reserve + 2.67 ms output period ≈ **31.9–32.3 ms one way**. The reserve uses the positive packet-spacing p99 from four earlier City traces (3.44–3.83 ms above the nominal 2.50 ms Opus interval), plus one 2.67 ms callback. This is an engineering budget for this fixture, not a measured component split for this round or a floor that every marker must exceed. It does not include physical interfaces or guarantee survival of longer jitter bursts.

One sender transmits a continuous seven-tone signal (30, 40, 55, 80, 110, 160 and 200 Hz) and an 8 ms deterministic broadband marker once a second. A JACK client generates the signal and captures the remote output on the same sample clock. The runner waits 12 s after launching both peers, then captures 25 s. Analysis discards the first three and last one seconds. It reports marker-derived one-way latency (normalized cross-correlation, threshold 0.35), relative tone gains in the second half of each successfully aligned second, and the fraction of 10 ms windows more than 20 dB below median receive RMS. This last measure catches near-silence, not every audible glitch: packet concealment, clipping and short discontinuities can escape it, and JACK xruns and networking can both contribute. Signal gain includes application pan/mix; compare the shape over frequency as well as absolute levels. A silent output is a connection failure for this test, not zero latency or zero dropouts.

### Results

One sequential round: five City pairs, six Stress pairs, three blocked-direct pairs, and one pair at each outage duration. Latency and near-silence are ranges across **per-trial** summaries for trials with audio, not pooled percentiles. Zero runs are totals over the full scored intervals of those trials. Marker totals include failed trials; percentiles exclude missing markers. See [all 32 trial records](../scripts/bench/results-2026-12-08.jsonl).

| Profile | App | Audio received | One-way median (ms) | One-way p95 (ms) | Near-silent 10 ms windows (%) | App-classified / JACK-aligned zero runs | Markers |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| City | SonoRoom | 5/5 | 27.31–30.21 | 31.00–32.20 | 0.000 | 0 / 6 | 100/105 |
| City | SonoBus | 5/5 | 29.50–42.50 | 34.17–42.67 | 0.000–0.048 | 29 / 2 | 105/105 |
| Stress | SonoRoom | 6/6 | 63.77–65.94 | 65.68–70.69 | 0.000 | 1 / 4 | 123/126 |
| Stress | SonoBus | 5/6 | 125.17–172.17 | 178.05–207.05 | 4.810–8.095 | 89 / 4 | 97/126 |
| Blocked direct | SonoRoom | 3/3 | 28.66–30.41 | 31.60–32.33 | 0.000 | 0 / 1 | 60/63 |
| Blocked direct | SonoBus | 0/3 | — | — | — | — | 0/63 |
| Forced 50 ms | SonoRoom | 1/1 | 54.44 | 59.15 | 0.000 | 0 / 1 | 20/21 |
| Forced 50 ms | SonoBus | 1/1 | 46.50 | 52.08 | 6.476 | 735 / 1 | 11/21 |
| Forced 80 ms | SonoRoom | 1/1 | 54.75 | 60.88 | 0.048 | 0 / 1 | 21/21 |
| Forced 80 ms | SonoBus | 1/1 | 50.33 | 56.09 | 5.667 | 694 / 5 | 11/21 |

- **City:** Median of trial medians was **28.98 ms vs 34.67 ms**; SonoRoom had the lower median in all five pairs. Neither app had a trial p95 under 30 ms. The seven-tone gain spread within a City trial was 0.59–1.16 dB for SonoRoom and 0.08–0.13 dB for SonoBus. This is a tone-level measurement, not a listening test or evidence of better bass in a mix.
- **Stress:** One SonoRoom trial had a **128-frame (2.67 ms)** zero run that the harness did not classify as JACK-aligned. The JACK frame counter advanced by 512 frames into that block instead of 128; without a receiver output trace, the cause is unresolved. One SonoBus trial captured no audio. The narrower SonoRoom latency range does not mean the Stress profile meets the City rehearsal target.
- **Blocked direct:** The peer-to-peer IPv4 UDP drop rules counted 98 packets per peer in all six trials. SonoRoom got audio through without port forwarding; SonoBus received none. The test does not establish the reachability, speed or capacity of the deployed relay.
- **Forced outages:** In the window from just before each outage to 150 ms after reopening, SonoRoom had **no exact-zero runs**, versus **7 and 8 app-classified runs** for SonoBus. SonoBus's lower measured latency describes only the markers it recovered (11/21 in each trial), not the missing audio. One trial per app and outage duration does not establish a general recovery guarantee.

For a Taipei–Tokyo rehearsal, try SonoRoom first if a compatible relay is available and direct UDP cannot connect. For a latency-critical performance, measure the actual devices and links before booking; this test used one VM, not residential endpoints, and did not record SYNCROOM.

## Which differences are in the products?

| | SonoRoom | SonoBus | Yamaha SYNCROOM (vendor docs only) |
| --- | --- | --- | --- |
| Join workflow | Nickname and host-configured server; room code / `sonoroom://join/…` link carries the server address for joiners | Nickname and private/public group; default connection server and shareable link already exist ([guide](https://github.com/sonosaurus/sonobus/blob/35f1062dab196b9838a4bb529c4bf6592b7f5987/doc/SonoBus%20User%20Guide.md)) | Yamaha Music ID; rooms and room management server |
| Audio path | Direct first; two supported peers can fall back via a compatible UDP relay | Peer-to-peer; guide suggests a direct connection or port forwarding when NAT interferes | Yamaha says its room server handles entry and exit; audio between members is normally direct. Yamaha documents IPv6 and UPnP considerations, not a general-purpose fallback guarantee |
| Audio and buffers | Default **Opus 128 kbps/ch**, not PCM. Automatic safe latency guards flagged formats and adapts device buffers; per-peer jitter handling probes and reacts to observed loss. PCM options are also available. | Default **Opus 96 kbps/ch**; PCM options and automatic jitter sizing are already present. | 44.1/48 kHz, lossless/uncompressed/compressed modes, and adaptive jitter buffering. Yamaha's suggested ASIO setting (64–128 samples, described as 2–4 ms) is a device setting, not Taipei–Tokyo end-to-end latency. |
| Taiwan | Requires a reachable host-configured server; Taiwan–Japan residential coverage not established here | Public lobby responded to sampled TCP probes; that does not prove peer audio will connect | [Yamaha's global FAQ](https://syncroom.yamaha.com/global/v2/play/faq/index_pc.html) describes service for **Japan and South Korea** (dated June 2023) and disclaims responsibility outside them. That is not evidence that use in Taiwan is technically blocked. |

Sources: [SonoRoom relay and safe latency](tokyo-relay.md), [Yamaha NETDUETTO overview](https://syncroom.yamaha.com/global/about/), [Yamaha FAQ](https://syncroom.yamaha.com/global/v2/play/faq/index_pc.html), [Yamaha desktop manual](https://syncroom.yamaha.com/v2/play/manual/index_pc.html), [Yamaha supported platforms](https://syncroom.yamaha.com/global/v2/play/dl/). The cited Yamaha material does not establish a wire codec name or a production server location. Yamaha does not supply a supported Linux client, so there are no SYNCROOM lab audio numbers.

In Wai's real Taipei-to-Japan relay session on SonoRoom **1.7.8**, the other player reported that SonoRoom felt clearly laggier than SYNCROOM, which displayed **51 ms**. Yamaha's desktop manual (§4-7-2) describes the display as delay when sending and receiving audio but does not specify whether it is one-way or round-trip, or whether audio interface latency is included. The older [NETDUETTO technical article](https://www.jas-audio.or.jp/journal-pdf/2020/05/202005_005-009.pdf) labels its 20–35 ms good-condition figure one-way but does not tie that definition to the current display. The field report is not a matched recording, and the local VM results neither refute it nor rank the apps against SYNCROOM.

## Reproduce

Clone both apps at the pinned revisions and build `SonoBus_Standalone` in Release as in [Linux building](../linux/BUILDING.md). For the private test server, follow [the aooserver build recipe](tokyo-relay.md#building-the-headless-server) with the **SonoBus revision above** as the diff base in place of `v1.7.4`; do not deploy it. Use a Linux machine with JACK2 (`jackd2` and `libjack-jackd2-dev`), a C compiler, NumPy/SciPy, `iproute2`, `iptables`, a working X display, and passwordless sudo for creating disposable network namespaces:

```sh
python3 scripts/bench/network.py                  # Replay public results while retained by the API
python3 scripts/bench/network.py --fresh          # Resample only the public endpoints above

out="$HOME/bench-$(date +%s)"
mkdir "$out"
bench() {
  python3 scripts/bench/run_audio.py \
    --sonoroom /path/to/SonoRoom --sonobus /path/to/SonoBus \
    --server /path/to/aooserver "$@"
}
bench --out "$out/city" --profiles city --trials 5 &&
bench --out "$out/stress" --profiles stress --trials 6 &&
bench --out "$out/blocked" --profiles blocked --trials 3 &&
bench --out "$out/outage-50" --profiles stress --trials 1 --outage-ms 50 &&
bench --out "$out/outage-80" --profiles stress --trials 1 --outage-ms 80
python3 -m unittest discover -s scripts/bench
```

The runner writes raw audio, logs and traffic counters to the output directory and emits JSON lines to stdout. JACK reported memory-lock and realtime-thread permission failures. Exact-zero runs at least as long as a JACK period are reported alongside the quiet-window metric. A single callback aligned to a repeated JACK frame or a nearby xrun is classified as JACK-aligned; others are classified as application gaps by the harness, not independently proven to originate in the app. No listening test was performed. The numbers include JACK scheduling and both apps but cannot substitute for physical interface measurements. For a latency-critical booking, use the actual interfaces and links, measure both directions and repeat with the full ensemble. A synchronized capture on supported Windows/macOS hardware would enable a direct SYNCROOM comparison.

For controlled outages, `--outage-ms` adds 100% netem loss at receiver ingress around 10 seconds into the capture, without replacing Stress delay, jitter or loss. Output includes the bounds on outage duration from the two `tc` calls, the exact-zero runs through 150 ms after the gate reopens, and netem drop counters in `routing.log`. The runner starts one app at a time and alternates the app order on successive trials of the same profile. Omit `--outage-ms` to use default jitter settings.
