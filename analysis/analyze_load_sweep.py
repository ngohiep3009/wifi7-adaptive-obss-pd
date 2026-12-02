import csv
import re
import xml.etree.ElementTree as ET
from pathlib import Path

folder = Path(__file__).resolve().parent.parent / "results" / "load-sweep"

intervals = [4, 2, 1, 0.8, 0.5, 0.4, 0.25, 0.2]


def time_to_ms(value):
    match = re.fullmatch(
        r"([+-]?[\d.]+(?:[eE][+-]?\d+)?)(ns|us|ms|s|ps|fs)",
        value
    )

    if not match:
        raise ValueError(f"Unknown time format: {value}")

    number = float(match.group(1))
    unit = match.group(2)

    factors = {
        "s": 1000,
        "ms": 1,
        "us": 1e-3,
        "ns": 1e-6,
        "ps": 1e-9,
        "fs": 1e-12
    }

    return number * factors[unit]


def read_log_value(log, label):
    match = re.search(
        rf"{re.escape(label)}\s*([\d.]+)",
        log
    )

    if not match:
        raise ValueError(f"Missing log value: {label}")

    return float(match.group(1))


results = []

for interval in intervals:

    xml_path = folder / f"interval_{interval}.xml"
    log_path = folder / f"interval_{interval}.log"

    root = ET.parse(xml_path).getroot()
    log = log_path.read_text()

    udp_ids = {
        flow.attrib["flowId"]
        for flow in root.findall("./Ipv4FlowClassifier/Flow")
        if flow.attrib["protocol"] == "17"
        and 9000 <= int(flow.attrib["destinationPort"]) <= 9005
    }

    flows = [
        flow
        for flow in root.findall("./FlowStats/Flow")
        if flow.attrib["flowId"] in udp_ids
    ]

    if len(flows) != 6:
        raise ValueError(
            f"Interval {interval}: expected 6 UDP flows, "
            f"found {len(flows)}"
        )

    tx = sum(int(f.attrib["txPackets"]) for f in flows)
    rx = sum(int(f.attrib["rxPackets"]) for f in flows)

    delay_sum = sum(
        time_to_ms(f.attrib["delaySum"])
        for f in flows
    )

    jitter_sum = sum(
        time_to_ms(f.attrib["jitterSum"])
        for f in flows
    )

    jitter_samples = sum(
        max(0, int(f.attrib["rxPackets"]) - 1)
        for f in flows
    )

    offered = read_log_value(log, "Total offered load:")
    throughput = read_log_value(log, "Total throughput:")

    resets = int(read_log_value(
        log, "Total OBSS/PD reset events:"
    ))

    row = {
        "Interval_ms": interval,
        "Offered_load_Mbps": offered,
        "Throughput_Mbps": throughput,
        "Tx_packets": tx,
        "Rx_packets": rx,
        "Mean_delay_ms": round(delay_sum / rx, 6) if rx else "",
        "Mean_jitter_ms": round(
            jitter_sum / jitter_samples, 6
        ) if jitter_samples else "",
        "Packet_loss_percent": round(
            (tx - rx) / tx * 100, 6
        ) if tx else "",
        "Delivery_ratio_percent": round(
            rx / tx * 100, 6
        ) if tx else "",
        "Reset_events": resets
    }

    results.append(row)

    print(
        f"Interval={interval:>4} ms | "
        f"Load={offered:>7.3f} Mbps | "
        f"Throughput={throughput:>7.3f} Mbps | "
        f"Delay={row['Mean_delay_ms']} ms | "
        f"Loss={row['Packet_loss_percent']}%"
    )

output = folder / "summary.csv"

with output.open("w", newline="") as f:
    writer = csv.DictWriter(
        f, fieldnames=results[0].keys()
    )

    writer.writeheader()
    writer.writerows(results)

print(f"\nSaved: {output}")
