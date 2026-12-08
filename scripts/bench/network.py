#!/usr/bin/env python3
import argparse
import csv
import json
import sys
import time
from urllib.request import Request, urlopen


API = "https://api.globalping.io/v1/measurements"
PUBLIC_RUNS = (
    ("2kmLEHrcvuVA77ule00021e5f", "ping", "hnd-jp-ping.vultr.com", 4, 3, {"packets": 12}),
    ("2HkC3LfWr6TW4gmhp00021e5f", "mtr", "hnd-jp-ping.vultr.com", 4, 3, {"packets": 8}),
    ("2iRoOf5QOAoEoHkAU00021e5f", "ping", "aoo.sonobus.net", 4, 3, {"packets": 12}),
    ("2EDWOkGIjQNN8WCBT00021e5f", "mtr", "aoo.sonobus.net", 3, 2,
     {"packets": 8, "protocol": "TCP", "port": 10998}),
)


def request(url, body=None):
    if body is not None:
        url = Request(url, data=json.dumps(body).encode(), headers={"content-type": "application/json"})
    with urlopen(url, timeout=20) as response:
        return json.load(response)


def collect(measurement_id):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        measurement = request(f"{API}/{measurement_id}")
        if measurement["status"] == "finished":
            return measurement
        time.sleep(3)
    raise TimeoutError(f"Globalping did not finish: {measurement_id}")


def rows(measurement, options):
    for entry in measurement["results"]:
        result, probe = entry["result"], entry["probe"]
        if "hops" in result:
            stats = next((hop["stats"] for hop in reversed(result["hops"])
                          if hop["resolvedAddress"] and hop["resolvedAddress"] == result.get("resolvedAddress")), {})
        else:
            stats = result.get("stats", {})
        yield (measurement["id"], measurement["createdAt"], measurement["target"], measurement["type"],
               options.get("protocol", "ICMP"), result["status"], probe["city"], probe["asn"],
               options["packets"], stats.get("rcv", 0), stats.get("min"), stats.get("avg"),
               stats.get("max"), stats.get("jAvg"))


def main():
    parser = argparse.ArgumentParser(description="Replay the benchmark's public Globalping results")
    parser.add_argument("--fresh", action="store_true", help="submit the same public targets as new measurements")
    args = parser.parse_args()
    table = csv.writer(sys.stdout)
    table.writerow(("id", "utc", "target", "method", "protocol", "status", "city", "asn", "probes_sent",
                    "destination_replies", "min_ms", "mean_ms", "max_ms", "mtr_mean_jitter_ms"))
    for ident, method, target, taipei, tokyo, options in PUBLIC_RUNS:
        if args.fresh:
            ident = request(API, {"type": method, "target": target, "measurementOptions": options,
                                  "locations": [{"magic": "Taipei", "limit": taipei},
                                                {"magic": "Tokyo", "limit": tokyo}]})["id"]
        table.writerows(rows(collect(ident), options))


if __name__ == "__main__":
    main()
