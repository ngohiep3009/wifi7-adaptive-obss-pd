import csv
import xml.etree.ElementTree as ET
from pathlib import Path
from collections import defaultdict

ROOT = Path("results/s1-baseline3")
OUTPUT = ROOT / "summary.csv"

rows = []

for xml_file in sorted(ROOT.glob("interval_*/wifi7-flowmon.xml")):
    interval = float(xml_file.parent.name.replace("interval_", ""))

    tree = ET.parse(xml_file)
    root = tree.getroot()

    classifiers = {}
    for flow in root.findall(".//Ipv4FlowClassifier/Flow"):
        classifiers[flow.attrib["flowId"]] = int(flow.attrib["destinationPort"])

    stats = defaultdict(lambda: {
        "tx": 0, "rx": 0, "tx_bytes": 0,
        "rx_bytes": 0, "delay": 0.0
    })

    for flow in root.findall(".//FlowStats/Flow"):
        flow_id = flow.attrib["flowId"]
        port = classifiers.get(flow_id)

        if port is None:
            continue

        bss = 1 if 9000 <= port <= 9002 else (
            2 if 9003 <= port <= 9005 else None
        )

        if bss is None:
            continue

        s = stats[bss]
        s["tx"] += int(flow.attrib["txPackets"])
        s["rx"] += int(flow.attrib["rxPackets"])
        s["tx_bytes"] += int(flow.attrib["txBytes"])
        s["rx_bytes"] += int(flow.attrib["rxBytes"])
        s["delay"] += (
            float(flow.attrib["delaySum"].removesuffix("ns")) * 1e-9
        )

    total_tx = sum(s["tx"] for s in stats.values())
    total_rx = sum(s["rx"] for s in stats.values())
    total_rx_bytes = sum(s["rx_bytes"] for s in stats.values())
    total_delay = sum(s["delay"] for s in stats.values())

    bss1_tp = stats[1]["rx_bytes"] * 8 / 9_000_000
    bss2_tp = stats[2]["rx_bytes"] * 8 / 9_000_000

    total_bss_tp = bss1_tp + bss2_tp
    fairness = (
        (total_bss_tp ** 2) /
        (2 * (bss1_tp ** 2 + bss2_tp ** 2))
        if total_bss_tp else 0
    )

    control_file = xml_file.parent / "baseline3-control.csv"

    with control_file.open(newline="", encoding="utf-8") as f:
        control_rows = list(csv.DictReader(f))

    thresholds = [
        float(r["New_OBSS_PD_dBm"]) for r in control_rows
    ]

    control_delays = [
        float(r["Network_mean_delay_ms"])
        for r in control_rows
        if float(r["Network_mean_delay_ms"]) >= 0
    ]

    increase_count = sum(r["Action"] == "INCREASE" for r in control_rows)
    decrease_count = sum(r["Action"] == "DECREASE" for r in control_rows)

    row = {
        "Interval_ms": interval,
        "Offered_load_Mbps": 49.152 / interval,
        "Tx_packets": total_tx,
        "Rx_packets": total_rx,
        "Throughput_Mbps": total_rx_bytes * 8 / 9_000_000,
        "Payload_Throughput_Mbps": total_rx * 1024 * 8 / 9_000_000,
        "Mean_delay_ms": total_delay / total_rx * 1000 if total_rx else 0,
        "Packet_loss_percent": (
            (total_tx - total_rx) / total_tx * 100 if total_tx else 0
        ),
        "BSS1_Throughput_Mbps": bss1_tp,
        "BSS2_Throughput_Mbps": bss2_tp,
        "BSS1_Mean_delay_ms": (
            stats[1]["delay"] / stats[1]["rx"] * 1000
            if stats[1]["rx"] else 0
        ),
        "BSS2_Mean_delay_ms": (
            stats[2]["delay"] / stats[2]["rx"] * 1000
            if stats[2]["rx"] else 0
        ),
        "Jain_Fairness_Index": fairness,
        "Initial_OBSS_PD_dBm": -82,
        "Final_OBSS_PD_dBm": thresholds[-1] if thresholds else -82,
        "Mean_OBSS_PD_dBm": (
            sum(thresholds) / len(thresholds) if thresholds else -82
        ),
        "Increase_Count": increase_count,
        "Decrease_Count": decrease_count,
        "Mean_control_delay_ms": (
            sum(control_delays) / len(control_delays)
            if control_delays else 0
        ),
    }

    rows.append(row)

if len(rows) != 8:
    raise SystemExit(
        f"Expected 8 XML files, but processed {len(rows)}. "
        "Check the result directories."
    )

rows.sort(key=lambda r: r["Interval_ms"])

with OUTPUT.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

print(f"Successfully processed: {len(rows)} experiments")
print(f"Output: {OUTPUT}")
