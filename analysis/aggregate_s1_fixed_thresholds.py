import csv
import re
import xml.etree.ElementTree as ET
from pathlib import Path
from collections import defaultdict

ROOT = Path("results/s1-fixed-thresholds")
OUTPUT = ROOT / "summary.csv"

rows = []

for xml_file in sorted(ROOT.glob("obss_pd_*/*.xml")):
    match = re.search(r"obss_pd_(-?\d+)", str(xml_file))
    if not match:
        continue

    threshold = int(match.group(1))
    interval_match = re.search(r"interval_([\d.]+)\.xml$", xml_file.name)
    if not interval_match:
        continue

    interval = float(interval_match.group(1))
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
        s["delay"] += float(flow.attrib["delaySum"].removesuffix("ns")) * 1e-9

    total_tx = sum(s["tx"] for s in stats.values())
    total_rx = sum(s["rx"] for s in stats.values())
    total_rx_bytes = sum(s["rx_bytes"] for s in stats.values())
    total_delay = sum(s["delay"] for s in stats.values())

    row = {
        "OBSS_PD_dBm": threshold,
        "Interval_ms": interval,
        "Offered_load_Mbps": 49.152 / interval,
        "Tx_packets": total_tx,
        "Rx_packets": total_rx,
        "Throughput_Mbps": total_rx_bytes * 8 / 9_000_000,
        "Payload_Throughput_Mbps": total_rx * 1024 * 8 / 9_000_000,
        "Mean_delay_ms": total_delay / total_rx * 1000 if total_rx else 0,
        "Packet_loss_percent": (total_tx - total_rx) / total_tx * 100 if total_tx else 0,
    }

    for bss in (1, 2):
        s = stats[bss]
        row[f"BSS{bss}_Tx_packets"] = s["tx"]
        row[f"BSS{bss}_Rx_packets"] = s["rx"]
        row[f"BSS{bss}_Throughput_Mbps"] = s["rx_bytes"] * 8 / 9_000_000
        row[f"BSS{bss}_Mean_delay_ms"] = (
            s["delay"] / s["rx"] * 1000 if s["rx"] else 0
        )

    rows.append(row)

if len(rows) != 40:
    raise SystemExit(
        f"Expected 40 XML files, but successfully processed {len(rows)}. "
        "Check the result directories."
    )

rows.sort(key=lambda r: (r["OBSS_PD_dBm"], r["Interval_ms"]))

with OUTPUT.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

print(f"Successfully processed: {len(rows)} experiments")
print(f"Output: {OUTPUT}")
