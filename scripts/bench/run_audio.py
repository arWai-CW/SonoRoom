#!/usr/bin/env python3
import argparse
import contextlib
import csv
import json
import os
from pathlib import Path
import subprocess as sp
import time

import numpy as np

from audio import RATE, measure, stimulus

BASE = Path(__file__).resolve().parent
A, B, SERVER = ("192.0.2.10", "192.0.2.20", "192.0.2.30")
APP_NAMES = {"sonoroom": "SonoRoom", "sonobus": "SonoBus"}
PROFILES = {
    "city": ["delay", "18ms", "1ms", "distribution", "normal"],
    "stress": ["delay", "28ms", "8ms", "distribution", "normal", "loss", "1%"],
    "blocked": ["delay", "18ms", "1ms", "distribution", "normal"],
}


def run(*cmd, **kwargs):
    return sp.run(cmd, check=True, text=True, **kwargs)


def net(*cmd, **kwargs):
    return run("sudo", "-n", *cmd, **kwargs)


@contextlib.contextmanager
def network(token, profile):
    a, b, s, switch = [f"{token}{end}" for end in ("a", "b", "s", "w")]
    created = []
    try:
        for ns in (a, b, s, switch):
            net("ip", "netns", "add", ns)
            created.append(ns)
            net("ip", "-n", ns, "link", "set", "lo", "up")
        net("ip", "-n", switch, "link", "add", "benchbr", "type", "bridge")
        net("ip", "-n", switch, "link", "set", "benchbr", "up")
        for index, (ns, address) in enumerate(zip((a, b, s), (A, B, SERVER))):
            port = f"p{index}"
            net("ip", "-n", ns, "link", "add", "eth0", "type", "veth", "peer", "name", port, "netns", switch)
            net("ip", "-n", ns, "addr", "add", address + "/24", "dev", "eth0")
            net("ip", "-n", ns, "link", "set", "eth0", "up")
            net("ip", "-n", switch, "link", "set", port, "master", "benchbr")
            net("ip", "-n", switch, "link", "set", port, "up")
        for ns, port in ((a, "eth0"), (switch, "p0")):
            net("ip", "netns", "exec", ns, "tc", "qdisc", "add", "dev", port, "root", "netem", *PROFILES[profile])
        if profile == "blocked":
            for ns, peer in ((a, B), (b, A)):
                net("ip", "netns", "exec", ns, "iptables", "-I", "INPUT", "-i", "eth0",
                    "-s", peer, "-p", "udp", "-j", "DROP")
        yield a, b, s, switch
    finally:
        for ns in reversed(created):
            net("ip", "netns", "delete", ns)


@contextlib.contextmanager
def process(cmd, env, log, ns=None):
    if ns:
        keys = ("DISPLAY", "HOME", "XDG_CONFIG_HOME", "JACK_DEFAULT_SERVER", "XAUTHORITY")
        cmd = ["sudo", "-n", "ip", "netns", "exec", ns, "setpriv", "--reuid", str(os.getuid()),
               "--regid", str(os.getgid()), "--init-groups", "env",
               *[f"{key}={env[key]}" for key in keys if key in env], *cmd]
    with log.open("w") as output:
        child = sp.Popen(cmd, stdout=output, stderr=sp.STDOUT, env=env)
        try:
            yield child
        finally:
            if child.poll() is None:
                if ns:
                    pids = net("ip", "netns", "pids", ns, capture_output=True).stdout.split()
                    if pids:
                        net("kill", "-KILL", *pids)
                else:
                    child.terminate()
                try:
                    child.wait(timeout=5)
                except sp.TimeoutExpired:
                    child.kill()
                    child.wait()


def wait_for(probe, child, description):
    until = time.monotonic() + 12
    while time.monotonic() < until and child.poll() is None:
        value = probe()
        if value:
            return value
        time.sleep(0.2)
    raise RuntimeError(f"{description} not ready (status {child.poll()}); see trial logs")


def ports(env):
    p = sp.run(["jack_lsp"], capture_output=True, text=True, env=env)
    return set(p.stdout.splitlines()) if p.returncode == 0 else set()


def peer_ports(current, before, app_name):
    new = current - before
    for port in sorted(new):
        client, _, channel = port.partition(":")
        if channel != "in_1" or not (client == app_name or client.startswith(app_name + "-")):
            continue
        required = tuple(f"{client}:{channel}" for channel in ("in_1", "in_2", "out_1"))
        if set(required) <= new:
            return required
    return None


def zero_runs(audio, cycles, xruns, start, end):
    edges = np.flatnonzero(np.diff(np.r_[False, audio[start:end] == 0, False])) + start
    runs = []
    for a, b in zip(edges[::2], edges[1::2]):
        if b - a < 128:
            continue
        frame = cycles.get(int(a) // 128 * 128)
        aligned = a % 128 == 0 and b - a == 128 and frame is not None and (
            frame in (cycles.get(a - 128), cycles.get(a + 128))
            or any(abs(x - frame) <= 128 for x in xruns))
        runs.append({"start_ms": round(1000 * a / RATE, 3), "frames": int(b - a),
                     "jack_aligned": bool(aligned)})
    return runs


def run_trial(app, profile, index, binary, server, out, sampler, stem, display, outage_ms=None):
    out.mkdir()
    token = f"{stem}{app[-1]}{profile[0]}{index}"
    env = dict(os.environ, JACK_DEFAULT_SERVER=token, DISPLAY=display)
    authority = Path.home() / ".Xauthority"
    if authority.is_file():
        env.setdefault("XAUTHORITY", str(authority))
    ref = stimulus()
    recorded, input_file = out / "receive.f32", out / "stimulus.f32"
    ref.tofile(input_file)
    outage = None
    with network(token, profile) as (a, b, s, switch), contextlib.ExitStack() as jobs:
        start = lambda cmd, log, env=env, ns=None: jobs.enter_context(process(cmd, env, out / log, ns))
        jack = start(["jackd", "--no-realtime", "--name", token, "-d", "dummy", "-r", "48000", "-p", "128"], "jack.log")
        wait_for(lambda: ports(env), jack, "JACK dummy")
        server_proc = start([str(server)], "server.log", ns=s)
        wait_for(lambda: "10998" in net("ip", "netns", "exec", s, "ss", "-ltn", capture_output=True).stdout,
                 server_proc, "AOO server")
        selected = []
        for role, ns in (("send", a), ("recv", b)):
            home = out / role
            config = home / ".config" / "sonobus"
            config.mkdir(parents=True)
            fixed_buffer = ('<VALUE name="filterStateXML"><SonoBusAoO>'
                            '<PARAM id="defnetauto" value="0"/><PARAM id="defnetbuf" value="0.015"/>'
                            '</SonoBusAoO></VALUE>' if outage_ms else "")
            (config / f"{APP_NAMES[app]}.settings").write_text(
                '<PROPERTIES><VALUE name="audioSetup"><DEVICESETUP deviceType="JACK" '
                'audioDeviceName="system" audioDeviceRate="48000" audioDeviceBufferSize="128"/>'
                f'</VALUE>{fixed_buffer}</PROPERTIES>', encoding="utf-8")
            before = ports(env)
            peer_env = dict(env, HOME=str(home), XDG_CONFIG_HOME=str(home / ".config"))
            peer = start([str(binary), "--headless", f"--connectionserver={SERVER}",
                          "--group=benchroom", f"--username={role}"], role + ".log", peer_env, ns)
            selected.append(wait_for(lambda: peer_ports(ports(env), before, APP_NAMES[app]),
                                     peer, f"{role} JACK ports"))
        time.sleep(12)
        tx1, tx2, _ = selected[0]
        _, _, rx = selected[1]
        with (out / "routing.log").open("w") as routing:
            run("jack_lsp", "-c", env=env, stdout=routing)
            command = [str(sampler), str(input_file), str(recorded), tx1, rx, tx2]
            if outage_ms:
                gate = ("ip", "netns", "exec", switch, "tc")
                net(*gate, "qdisc", "add", "dev", "p1", "root", "netem", "loss", "0%")
                with process(command, env, out / "probe.log") as probe:
                    time.sleep(10)
                    before = time.monotonic_ns() // 1000
                    net(*gate, "qdisc", "change", "dev", "p1", "root", "netem", "loss", "100%")
                    started = time.monotonic_ns() // 1000
                    time.sleep(outage_ms / 1000)
                    ending = time.monotonic_ns() // 1000
                    net(*gate, "qdisc", "change", "dev", "p1", "root", "netem", "loss", "0%")
                    stopped = time.monotonic_ns() // 1000
                    outage = (before, started, ending, stopped)
                    if probe.wait(timeout=20) != 0:
                        raise RuntimeError("JACK probe did not complete")
                net(*gate, "-s", "qdisc", "show", "dev", "p1", stdout=routing)
            else:
                run(*command, env=env)
            for ns in (a, b):
                net("ip", "netns", "exec", ns, "iptables", "-nvxL", "INPUT", stdout=routing)
            for ns, port in ((a, "eth0"), (switch, "p0")):
                net("ip", "netns", "exec", ns, "tc", "-s", "qdisc", "show", "dev", port, stdout=routing)
    captured = np.fromfile(recorded, dtype=np.float32)
    result = measure(ref, captured)
    rows = list(csv.reader(recorded.with_suffix(".f32.jack.csv").read_text().splitlines()))
    cycles = {int(row[1]): int(row[2]) for row in rows if row[0] == "cycle"}
    xruns = [int(row[1]) for row in rows if row[0] == "xrun"]
    if result["received"]:
        result["zero_runs"] = zero_runs(captured, cycles, xruns, 3 * RATE, 24 * RATE)
    if outage:
        before, started, ending, stopped = outage
        first = next(int(row[1]) for row in rows if row[0] == "cycle" and int(row[3]) >= before)
        last = next(int(row[1]) for row in rows if row[0] == "cycle" and int(row[3]) >= stopped + 150_000)
        result["outage"] = {"requested_ms": outage_ms, "start_ms": round(1000 * first / RATE, 3),
                            "duration_bounds_ms": [(ending - started) / 1000, (stopped - before) / 1000],
                            "zero_runs": zero_runs(captured, cycles, xruns, first, last) if result["received"] else None}
        (out / "outage.json").write_text(json.dumps(outage) + "\n")
    return result


def main():
    p = argparse.ArgumentParser(description="Isolated two-peer JACK/netem audio benchmark")
    for arg in ("sonoroom", "sonobus", "server", "out"):
        p.add_argument("--" + arg, required=True, type=lambda path: Path(path).resolve())
    p.add_argument("--trials", default=3, type=int, choices=range(1, 11))
    p.add_argument("--profiles", nargs="+", choices=PROFILES, default=list(PROFILES))
    p.add_argument("--apps", nargs="+", choices=APP_NAMES, default=list(APP_NAMES))
    p.add_argument("--display", default=os.environ.get("DISPLAY", ":0"))
    p.add_argument("--baseline", type=lambda path: Path(path).resolve(), help="interleave a second SonoRoom build")
    p.add_argument("--outage-ms", type=int, choices=range(1, 101), metavar="1..100",
                   help="drop all packets arriving at the receiver during a Stress trial with a fixed 15 ms buffer")
    args = p.parse_args()
    if args.outage_ms and args.profiles != ["stress"]:
        p.error("--outage-ms requires --profiles stress")
    args.out.mkdir()
    sampler = args.out / "jack_probe"
    run("cc", "-O2", "-Wall", "-Wextra", "-Werror", str(BASE / "jack_probe.c"), "-ljack", "-o", str(sampler))
    for index in range(1, args.trials + 1):
        for profile in args.profiles:
            apps = args.apps if index % 2 else reversed(args.apps)
            for app in apps:
                name = f"{profile}-{app}-{index}"
                if args.outage_ms:
                    name += f"-outage-{args.outage_ms}ms"
                builds = [(name, getattr(args, app))]
                if args.baseline and app == "sonoroom":
                    builds.append((f"{name}-baseline", args.baseline))
                for label, binary in builds if index % 2 else reversed(builds):
                    result = run_trial(app, profile, index, binary, args.server, args.out / label,
                                       sampler, f"sb{os.getpid()}", args.display, args.outage_ms)
                    print(json.dumps({"trial": label, **result}), flush=True)


if __name__ == "__main__":
    main()
