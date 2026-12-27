#!/usr/bin/env python3

import argparse
import csv
import hashlib
import json
import math
import os
import re
import shlex
import shutil
import signal
import statistics
import subprocess
import sys
import time
import fcntl

from pathlib import Path
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from threading import Event
from xml.etree import ElementTree as ET

ROOT = Path.home() / "wifi7-research"
NS = ROOT / "ns-3-dev"

PROGS = [
    "wifi7-two-bss",
    "wifi7-shift-r3"
]

METHODS = ["B1", "B2", "B3", "R3"]

S1 = [4, 2, 1, 0.8, 0.5, 0.4, 0.25, 0.2]

S2 = [
    (0.35, 1),
    (0.25, 1),
    (0.20, 1),
    (0.35, 0.35),
    (0.25, 0.35)
]

S3 = [
    (1, 0.35),
    (1, 0.25),
    (2, 0.35),
    (3, 0.20),
    (2, 0.25)
]

CASES = {
    f"S{i}-{j:02d}": value
    for i, group in enumerate([S1, S2, S3], 1)
    for j, value in enumerate(group, 1)
}

METRICS = [
    "App_Mbps",
    "IP_Mbps",
    "Delay_ms",
    "P95_ms",
    "Loss_pct",
    "Jain",
    "Norm_Jain",
    "D1_ms",
    "D2_ms"
]

# Student t critical values for 95% confidence intervals.
# Index corresponds to sample size.

T = [
    0, 0,
    12.7062, 4.30265, 3.18245, 2.77645,
    2.57058, 2.44691, 2.36462, 2.30600,
    2.26216, 2.22814, 2.20099, 2.17881,
    2.16037, 2.14479, 2.13145, 2.11991,
    2.10982, 2.10092, 2.09302, 2.08596,
    2.07961, 2.07387, 2.06866, 2.06390,
    2.05954, 2.05553, 2.05183, 2.04841,
    2.04523, 2.04227, 2.03951
]

stop = Event()


def sha(path):

    h = hashlib.sha256()

    with path.open("rb") as f:

        for block in iter(
            lambda: f.read(1048576), b""
        ):
            h.update(block)

    return h.hexdigest()


def atomic(path, text):

    temp = path.with_suffix(".part")

    temp.write_text(text)

    temp.replace(path)


def command(key):

    run, distance, case, method = key

    scenario = case[:2]

    value = CASES[case]

    interval = value if scenario == "S1" else 1

    options = {

        "scenario": scenario,

        "apDistance": distance,

        "interval1": interval,

        "interval2": interval,

        "simDuration": 15 if scenario == "S3" else 10,

        "obssPd": -62 if method == "B2" else -82,

        "baseline3": int(method == "B3"),

        "baseline4": int(method == "R3"),

        "RngSeed": 1,

        "RngRun": run
    }

    if scenario == "S2":

        options.update({

            "s2ChangeTime": 5,

            "s2Interval1": value[0],

            "s2Interval2": value[1]
        })

    if scenario == "S3":

        options.update({

            "s3Mode": value[0],

            "s3PeakInterval": value[1]
        })

    if method == "R3":

        options.update({

            "fastBaseline": 1,

            "yieldBaseline": 1
        })

    executable = bins[1] if method == "R3" else bins[0]

    return [str(executable)] + [

        f"--{k}={v}"

        for k, v in options.items()
    ]


def jain(a, b):

    denominator = 2 * (a*a + b*b)

    return (a+b)**2 / denominator if denominator else 0


def parse(folder, key):

    run, distance, case, method = key

    root = ET.parse(
        folder / "wifi7-flowmon.xml"
    )

    ports = {

        f.get("flowId"): int(f.get("destinationPort"))

        for f in root.findall(
            "./Ipv4FlowClassifier/Flow"
        )

        if f.get("protocol") == "17"

        and 9000 <= int(f.get("destinationPort")) <= 9005
    }

    if (
        len(ports) != 6
        or set(ports.values()) != set(range(9000, 9006))
    ):

        raise ValueError("Invalid UDP flows")

    tx = [0, 0]

    rx = [0, 0]

    delay = [0.0, 0.0]

    histogram = defaultdict(int)

    sent = {}

    size = 0

    for f in root.findall("./FlowStats/Flow"):

        port = ports.get(f.get("flowId"))

        if port is None:
            continue

        b = 0 if port < 9003 else 1

        t = int(f.get("txPackets"))

        r = int(f.get("rxPackets"))

        ds = f.get("delaySum")

        if (
            port in sent
            or not 0 <= r <= t
            or t <= 0
            or not ds.endswith("ns")
        ):

            raise ValueError("Invalid FlowStats")

        sent[port] = t

        tx[b] += t

        rx[b] += r

        size += int(f.get("rxBytes"))

        delay[b] += float(ds[:-2]) / 1e6

        for item in f.findall("./delayHistogram/bin"):

            upper = round(

                1000 * (

                    float(item.get("start"))

                    + float(item.get("width"))

                ), 9

            )

            histogram[upper] += int(item.get("count"))

    total_rx = sum(rx)

    total_tx = sum(tx)

    if (
        len(sent) != 6
        or min(rx) == 0
        or sum(histogram.values()) != total_rx
    ):

        raise ValueError(
            "Missing RX packets or delay histogram"
        )

    cumulative = 0

    p95 = 0.0

    for upper in sorted(histogram):

        cumulative += histogram[upper]

        if 100 * cumulative >= 95 * total_rx:

            p95 = upper

            break

    duration = 14 if case.startswith("S3") else 9

    log = (folder / "run.log").read_text(
        errors="replace"
    )

    match = re.search(

        r"Total OBSS/PD reset events:\s*(\d+)",

        log
    )

    if not match:

        raise ValueError("Missing final simulation report")

    resets = int(match.group(1))

    return {

        "Distance": distance,

        "Case": case,

        "Seed": 1,

        "Run": run,

        "Method": method,

        "TX_ports": "|".join(
            str(sent[k]) for k in sorted(sent)
        ),

        "TX": total_tx,

        "RX": total_rx,

        "App_Mbps": total_rx * 8192 / duration / 1e6,

        "IP_Mbps": size * 8 / duration / 1e6,

        "Delay_ms": sum(delay) / total_rx,

        "P95_ms": p95,

        "Loss_pct": 100 * (total_tx-total_rx) / total_tx,

        "Jain": jain(rx[0], rx[1]),

        "Norm_Jain": jain(

            rx[0] / tx[0],

            rx[1] / tx[1]
        ),

        "D1_ms": delay[0]/rx[0],

        "D2_ms": delay[1]/rx[1],

        "Resets": resets
    }


def location(key):

    run, distance, case, method = key

    return (

        out

        / "raw"

        / f"{distance}m"

        / case

        / f"run-{run:02d}"

        / method
    )


def files(folder):

    return {

        name: sha(folder / name)

        for name in (

            "wifi7-flowmon.xml",

            "run.log"
        )
    }


def cached(key):

    folder = location(key)

    stamp = folder / "done.json"

    if not stamp.exists():

        return None

    obj = json.loads(stamp.read_text())

    if (
        obj["cmd"] != command(key)
        or obj["hash"] != files(folder)
    ):

        raise ValueError(
            f"Changed cached files: {folder}"
        )

    return parse(folder, key)


def worker(key):

    if stop.is_set():

        return None

    folder = location(key)

    folder.mkdir(
        parents=True,
        exist_ok=True
    )

    if shutil.disk_usage(folder).free < 1024**3:

        raise RuntimeError("Disk free space below 1 GiB")

    cmd = command(key)

    (folder / "command.txt").write_text(

        shlex.join(cmd) + "\n"
    )

    (folder / "wifi7-flowmon.xml").unlink(

        missing_ok=True
    )

    with (folder / "run.log").open("w") as log:

        result = subprocess.run(

            cmd,

            cwd=folder,

            stdout=log,

            stderr=subprocess.STDOUT,

            env=dict(os.environ, LC_ALL="C"),

            start_new_session=True
        )

    if result.returncode != 0:

        raise RuntimeError(

            f"Exit {result.returncode}: "

            f"{folder}/run.log"
        )

    row = parse(folder, key)

    atomic(

        folder / "done.json",

        json.dumps({

            "cmd": cmd,

            "hash": files(folder)
        })
    )

    return row


def write(name, data):

    if not data:

        return

    path = report / name

    temp = path.with_suffix(".tmp")

    with temp.open("w", newline="") as f:

        writer = csv.DictWriter(

            f,

            fieldnames=list(data[0].keys())
        )

        writer.writeheader()

        writer.writerows(data)

    temp.replace(path)


def stats(data, keys):

    groups = defaultdict(list)

    for row in data:

        key = tuple(row[k] for k in keys)

        groups[key].append(row)

    result = []

    for key, group in sorted(groups.items()):

        n = len(group)

        record = dict(zip(keys, key))

        record["N"] = n

        for metric in METRICS:

            values = [

                row[metric]

                for row in group
            ]

            average = statistics.mean(values)

            record[metric] = average

            sd = (

                statistics.stdev(values)

                if n > 1 else None
            )

            record[metric + "_sd"] = sd

            half = (

                T[n] * sd / math.sqrt(n)

                if n > 1 else 0
            )

            record[metric + "_lo95"] = (

                average-half if n > 1 else None
            )

            record[metric + "_hi95"] = (

                average+half if n > 1 else None
            )

        result.append(record)

    return result


def export(rows):

    raw = [

        rows[key]

        for key in sorted(rows)
    ]

    write("all_results.csv", raw)

    paired = []

    complete = []

    groups = sorted({

        key[:3]

        for key in rows
    })

    for run, distance, case in groups:

        group = [

            rows.get((run, distance, case, method))

            for method in METHODS
        ]

        if not all(group):

            continue

        if len({

            row["TX_ports"]

            for row in group

        }) != 1:

            raise ValueError(

                f"TX mismatch: {run} {distance} {case}"
            )

        complete.extend(group)

        proposed = group[3]

        for baseline in group[:3]:

            pair = {

                "Distance": distance,

                "Case": case,

                "Run": run,

                "Baseline": baseline["Method"]
            }

            for metric in METRICS:

                lower_better = metric in (

                    "Delay_ms",

                    "P95_ms",

                    "Loss_pct",

                    "D1_ms",

                    "D2_ms"
                )

                sign = -1 if lower_better else 1

                pair[metric] = sign * (

                    proposed[metric] - baseline[metric]
                )

            paired.append(pair)

    write(

        "summary.csv",

        stats(

            complete,

            ["Distance", "Case", "Method"]
        )
    )

    write("paired.csv", paired)

    write(

        "vs_baselines.csv",

        stats(

            paired,

            ["Distance", "Case", "Baseline"]
        )
    )

    byrun = defaultdict(list)

    for row in paired:

        byrun[

            row["Run"],

            row["Baseline"]

        ].append(row)

    overall = []

    for (run, baseline), group in byrun.items():

        if len(group) != 36:

            continue

        record = {

            "Run": run,

            "Baseline": baseline
        }

        for metric in METRICS:

            record[metric] = statistics.mean(

                row[metric]

                for row in group
            )

        overall.append(record)

    write(

        "overall.csv",

        stats(overall, ["Baseline"])
    )


def halt(*args):

    stop.set()

    print(

        "\nStopping after active simulations finish...",

        flush=True
    )


def main():

    global bins, out, report

    parser = argparse.ArgumentParser()

    parser.add_argument(

        "--jobs",

        type=int,

        default=3,

        choices=range(1, 17)
    )

    parser.add_argument(

        "--runs",

        type=int,

        default=32,

        choices=range(1, 33)
    )

    parser.add_argument(

        "--pilot",

        action="store_true"
    )

    args = parser.parse_args()

    out = ROOT / "results" / "report-r3-32"

    report = out / (

        "pilot"

        if args.pilot

        else f"runs-1-{args.runs}"
    )

    report.mkdir(

        parents=True,

        exist_ok=True
    )

    lock = (out / ".lock").open("a")

    try:

        fcntl.flock(

            lock,

            fcntl.LOCK_EX | fcntl.LOCK_NB
        )

    except BlockingIOError:

        sys.exit("Report already running")

    bins = [

        NS / "build/scratch" / f"ns3.47-{name}-default"

        for name in PROGS
    ]

    inputs = bins + [

        NS / "scratch" / f"{name}.cc"

        for name in PROGS
    ]

    if any(

        not os.access(path, os.X_OK)

        for path in bins

    ):

        sys.exit("Missing B1-B3 or Shift-R3 executable")

    version = {

        path.name: sha(path)

        for path in inputs + [Path(__file__)]
    }

    manifest = out / "versions.json"

    if manifest.exists():

        previous = json.loads(

            manifest.read_text()
        )

        if previous != version:

            sys.exit(

                "Version changed. "

                "Restore original files before resuming."
            )

    atomic(

        manifest,

        json.dumps(version, indent=2)
    )

    signal.signal(signal.SIGINT, halt)

    signal.signal(signal.SIGTERM, halt)

    rows = {}

    todo = []

    total = 4 if args.pilot else 144 * args.runs

    print("=" * 85)

    print("WIFI 7 - REPORT EXPERIMENT")

    print("Methods:", METHODS)

    print("Parallel jobs:", args.jobs)

    print("RngSeed: 1")

    print("Total simulations:", total)

    print("Reports:", report)

    print("=" * 85)

    print("Checking completed simulations...", flush=True)

    run_range = (

        range(1, 2)

        if args.pilot

        else range(1, args.runs+1)
    )

    distances = [55] if args.pilot else [35, 55]

    cases = ["S3-02"] if args.pilot else CASES

    for run in run_range:

        missing = []

        for distance in distances:

            for case in cases:

                for method in METHODS:

                    key = (

                        run,

                        distance,

                        case,

                        method
                    )

                    hit = cached(key)

                    if hit:

                        rows[key] = hit

                    else:

                        missing.append(key)

        if missing:

            todo.append(missing)

    print(

        "Cached:", len(rows), "of", total,

        flush=True
    )

    start = time.monotonic()

    new = 0

    errors = []

    with ThreadPoolExecutor(

        max_workers=args.jobs

    ) as pool:

        for batch in todo:

            if stop.is_set():

                break

            if any(

                sha(path) != version[path.name]

                for path in inputs

            ):

                raise RuntimeError(

                    "Build or source changed"
                )

            futures = {

                pool.submit(worker, key): key

                for key in batch
            }

            for future in as_completed(futures):

                key = futures[future]

                try:

                    row = future.result()

                except Exception as e:

                    errors.append(

                        f"{location(key)} {e}"
                    )

                    print(

                        "ERROR:",

                        errors[-1],

                        flush=True
                    )

                    stop.set()

                    continue

                if row is None:

                    continue

                rows[key] = row

                new += 1

                elapsed = time.monotonic()-start

                eta = (

                    elapsed

                    * (total-len(rows))

                    / new

                    / 3600
                )

                run, distance, case, method = key

                print(

                    f"[{len(rows)}/{total}] "

                    f"{len(rows)/total:.2%} | "

                    f"Run={run:02d} | "

                    f"{distance}m | "

                    f"{case} | "

                    f"{method:<3} | "

                    f"TP={row['App_Mbps']:.4f} Mbps | "

                    f"Delay={row['Delay_ms']:.4f} ms | "

                    f"Loss={row['Loss_pct']:.4f}% | "

                    f"ETA={eta:.2f} h",

                    flush=True
                )

            export(rows)

            print(

                f"Saved current results: {len(rows)}/{total}",

                flush=True
            )

    if not todo:

        export(rows)

    if errors or len(rows) != total:

        sys.exit(

            "Incomplete. Repeat command to resume."
        )

    print("=" * 85)

    print(f"DONE {len(rows)}/{total}")

    print("New simulations:", new)

    print("Cached simulations:", total-new)

    print("Results:", report)

    print("=" * 85)


if __name__ == "__main__":

    main()

