# SPDX-License-Identifier: AGPL-3.0-or-later

"""Convert matched benchmark runs to one CSV row per case and direction."""

import argparse
import csv
import json
from pathlib import Path
import sys


def rows(directory):
    layout = json.loads((directory / "upf-layout.json").read_text())
    worker_count = layout.get("worker_count", len(layout["worker_cpus"]))
    for line in (directory / "measurements.jsonl").read_text().splitlines():
        case = json.loads(line)
        if case["mode"].startswith("tcp"):
            continue
        threads = case["upf_threads"].values()
        worker_cpu = {
            thread["name"]: thread["cpu_percent"] for thread in threads
            if thread["name"].startswith("ecg-fwd-")
        }
        for direction in ("uplink", "downlink"):
            if direction not in case:
                continue
            leg = case[direction]
            receiver = leg["receiver"]
            packets = {
                worker: counters.get(direction + "_packets", 0)
                for worker, counters in case["upf_worker_counters"].items()
            }
            yield {
                "run": directory.name,
                "backend": "native" if worker_count else "socket",
                "workers": worker_count or 1,
                "case": case["name"],
                "direction": direction,
                "flows": case["flows"],
                "inner_bytes": case["inner_bytes"],
                "target_pps": case["pps_target_per_direction"],
                "sent_pps": leg["sent_pps"],
                "received_pps": leg["received_pps"],
                "inner_mbps": leg["inner_mbps"],
                "application_mbps": leg["application_mbps"],
                "loss_percent": leg["loss_percent"],
                "reordered": receiver["reordered"],
                "p99_us": receiver["p99_us"],
                "upf_rss_kib": case["upf_process"].get("VmRSS"),
                "upf_cpu_seconds": round(sum(case["upf_cpu_seconds"].values()), 4),
                "active_forwarding_workers": sum(value > 0 for value in packets.values()) if packets else None,
                "packets_by_worker": json.dumps(packets, sort_keys=True),
                "cpu_percent_by_worker": json.dumps(worker_cpu, sort_keys=True),
            }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", type=Path, nargs="+")
    options = parser.parse_args()
    measurements = [row for run in options.runs for row in rows(run)]
    if not measurements:
        parser.error("the supplied runs contain no UDP measurements")
    writer = csv.DictWriter(sys.stdout, fieldnames=measurements[0].keys(), lineterminator="\n")
    writer.writeheader()
    writer.writerows(measurements)


if __name__ == "__main__":
    main()
