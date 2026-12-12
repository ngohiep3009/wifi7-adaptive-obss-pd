import csv
import xml.etree.ElementTree as ET
from pathlib import Path

intervals = [0.2, 0.25, 0.4, 0.5, 0.8, 1, 2, 4]
base_dir = Path("results/s1-baseline4")
summary_rows = []

for iv in intervals:
    iv_dir = base_dir / f"interval_{iv}"
    xml_path = iv_dir / "wifi7-flowmon.xml"
    ctrl_path = iv_dir / "baseline4-control.csv"

    tree = ET.parse(xml_path)
    root = tree.getroot()

    flow_ports = {}
    classifier = root.find("Ipv4FlowClassifier")
    for flow in classifier.findall("Flow"):
        fid = flow.attrib["flowId"]
        proto = int(flow.attrib.get("protocol", 0))
        dport = int(flow.attrib.get("destinationPort", 0))
        if proto == 17 and 9000 <= dport <= 9005:
            flow_ports[fid] = dport

    bss1_tx = bss1_rx = bss2_tx = bss2_rx = 0
    total_delay_ns = 0.0

    flow_stats = root.find("FlowStats")
    for flow in flow_stats.findall("Flow"):
        fid = flow.attrib["flowId"]
        if fid not in flow_ports:
            continue
        dport = flow_ports[fid]
        tx = int(flow.attrib["txPackets"])
        rx = int(flow.attrib["rxPackets"])
        delay_str = flow.attrib["delaySum"].replace("+", "").replace("ns", "")
        delay_ns = float(delay_str)

        total_delay_ns += delay_ns
        if dport < 9003:
            bss1_tx += tx
            bss1_rx += rx
        else:
            bss2_tx += tx
            bss2_rx += rx

    total_tx = bss1_tx + bss2_tx
    total_rx = bss1_rx + bss2_rx
    bss1_tp = bss1_rx * 1052.0 * 8.0 / 9.0 / 1e6
    bss2_tp = bss2_rx * 1052.0 * 8.0 / 9.0 / 1e6
    total_tp = bss1_tp + bss2_tp
    mean_delay_ms = (total_delay_ns / total_rx / 1e6) if total_rx > 0 else 0.0
    loss_pct = (100.0 * (total_tx - total_rx) / total_tx) if total_tx > 0 else 0.0
    jain = (total_tp ** 2 / (2.0 * (bss1_tp ** 2 + bss2_tp ** 2))) if total_tp > 0 else 0.0
    offered_mbps = 2.0 * 24.576 / float(iv)

    # Thong ke hanh vi dieu khien tu baseline4-control.csv
    adjustments = 0
    rollbacks = 0
    final_pd = {1: -82.0, 2: -82.0}
    with ctrl_path.open(newline="", encoding="utf-8") as f:
        for r in csv.DictReader(f):
            bss = int(r["BSS"])
            act = r["Action"]
            if act in ("INCREASE", "DECREASE"):
                adjustments += 1
            elif act == "ROLLBACK":
                rollbacks += 1
            final_pd[bss] = float(r["New_OBSS_PD_dBm"])

    summary_rows.append({
        "Interval_ms": float(iv),
        "Offered_load_Mbps": round(offered_mbps, 4),
        "Throughput_Mbps": round(total_tp, 4),
        "Mean_delay_ms": round(mean_delay_ms, 4),
        "Packet_loss_percent": round(loss_pct, 4),
        "BSS1_Throughput_Mbps": round(bss1_tp, 4),
        "BSS2_Throughput_Mbps": round(bss2_tp, 4),
        "Jain_Fairness_Index": round(jain, 6),
        "Adjustments": adjustments,
        "Rollbacks": rollbacks,
        "Final_OBSS_PD_BSS1": final_pd[1],
        "Final_OBSS_PD_BSS2": final_pd[2],
    })

summary_file = base_dir / "summary.csv"
with summary_file.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=summary_rows[0].keys())
    writer.writeheader()
    writer.writerows(summary_rows)

# Gop voi Baseline 1, 2, 3 tu comparison_s1.csv
comp_b3_file = Path("results/s1-baseline3/comparison_s1.csv")
all_rows = []
with comp_b3_file.open(newline="", encoding="utf-8") as f:
    for r in csv.DictReader(f):
        all_rows.append({
            "Method": r["Method"],
            "Interval_ms": float(r["Interval_ms"]),
            "Offered_load_Mbps": float(r["Offered_load_Mbps"]),
            "Throughput_Mbps": float(r["Throughput_Mbps"]),
            "Mean_delay_ms": float(r["Mean_delay_ms"]),
            "Packet_loss_percent": float(r["Packet_loss_percent"]),
            "BSS1_Throughput_Mbps": float(r["BSS1_Throughput_Mbps"]),
            "BSS2_Throughput_Mbps": float(r["BSS2_Throughput_Mbps"]),
            "Jain_Fairness_Index": float(r["Jain_Fairness_Index"]),
            "OBSS_PD_dBm": r["OBSS_PD_dBm"],
        })

for r in summary_rows:
    all_rows.append({
        "Method": "Baseline 4",
        "Interval_ms": r["Interval_ms"],
        "Offered_load_Mbps": r["Offered_load_Mbps"],
        "Throughput_Mbps": r["Throughput_Mbps"],
        "Mean_delay_ms": r["Mean_delay_ms"],
        "Packet_loss_percent": r["Packet_loss_percent"],
        "BSS1_Throughput_Mbps": r["BSS1_Throughput_Mbps"],
        "BSS2_Throughput_Mbps": r["BSS2_Throughput_Mbps"],
        "Jain_Fairness_Index": r["Jain_Fairness_Index"],
        "OBSS_PD_dBm": f"QoS-Adaptive ({int(r['Final_OBSS_PD_BSS1'])}/{int(r['Final_OBSS_PD_BSS2'])})",
    })

all_rows.sort(key=lambda x: (x["Interval_ms"], x["Method"]))
comp_all_file = base_dir / "comparison_s1_all.csv"
with comp_all_file.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=all_rows[0].keys())
    writer.writeheader()
    writer.writerows(all_rows)

print("=== SUMMARY BASELINE 4 (S1) ===")
for r in summary_rows:
    print(f"iv={r['Interval_ms']:<4} | Load={r['Offered_load_Mbps']:<7} | TP={r['Throughput_Mbps']:<7} | Delay={r['Mean_delay_ms']:<8} ms | Loss={r['Packet_loss_percent']:<6}% | Jain={r['Jain_Fairness_Index']:.4f} | Adj={r['Adjustments']}, RB={r['Rollbacks']}, EndPD=({r['Final_OBSS_PD_BSS1']},{r['Final_OBSS_PD_BSS2']})")

print("\n=== COMPARISON ALL 4 BASELINES (S1) ===")
for r in all_rows:
    print(f"iv={r['Interval_ms']:<4} | {r['Method']:<10} | TP={r['Throughput_Mbps']:<7} | Delay={r['Mean_delay_ms']:<8} ms | Loss={r['Packet_loss_percent']:<6}% | Jain={r['Jain_Fairness_Index']:.4f} | PD={r['OBSS_PD_dBm']}")
