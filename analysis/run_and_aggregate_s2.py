import csv
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path

ns3_dir = Path.home() / "wifi7-research/ns-3-dev"
bin_path = ns3_dir / "build/scratch/ns3.47-wifi7-two-bss-debug"
out_base = Path.home() / "wifi7-research/wifi7-adaptive-obss-pd/results/s2-sudden-surge"
out_base.mkdir(parents=True, exist_ok=True)

cases = [
    ("35m_S2_BSS1_0.35ms", 35.0, 1.0, 1.0, 0.35, 1.0),
    ("35m_S2_BSS1_0.25ms", 35.0, 1.0, 1.0, 0.25, 1.0),
    ("35m_S2_BSS1_0.20ms", 35.0, 1.0, 1.0, 0.20, 1.0),
    ("35m_S2_Both_0.35ms", 35.0, 1.0, 1.0, 0.35, 0.35),
    ("55m_S2_BSS1_0.35ms", 55.0, 1.0, 1.0, 0.35, 1.0),
    ("55m_S2_BSS1_0.25ms", 55.0, 1.0, 1.0, 0.25, 1.0),
    ("55m_S2_BSS1_0.20ms", 55.0, 1.0, 1.0, 0.20, 1.0),
    ("55m_S2_Both_0.35ms", 55.0, 1.0, 1.0, 0.35, 0.35),
]

methods = [
    ("Baseline 1", ["--obssPd=-82"]),
    ("Baseline 2", ["--obssPd=-62"]),
    ("Baseline 3", ["--baseline3=1"]),
    ("Baseline 4", ["--baseline4=1"]),
]

summary_rows = []
total_runs = len(cases) * len(methods)
idx = 0

for case_name, dist, iv1, iv2, s2_iv1, s2_iv2 in cases:
    case_dir = out_base / case_name
    case_dir.mkdir(parents=True, exist_ok=True)
    for m_name, m_args in methods:
        idx += 1
        print(f"[{idx}/{total_runs}] Dang chay {case_name} | {m_name} ...", flush=True)
        tag = m_name.lower().replace(" ", "")
        run_dir = case_dir / tag
        run_dir.mkdir(parents=True, exist_ok=True)

        cmd = [
            str(bin_path),
            "--scenario=S2",
            *m_args,
            f"--apDistance={dist}",
            f"--interval1={iv1}",
            f"--interval2={iv2}",
            f"--s2Interval1={s2_iv1}",
            f"--s2Interval2={s2_iv2}",
        ]
        res = subprocess.run(cmd, cwd=ns3_dir, capture_output=True, text=True, check=True)
        (run_dir / "run.log").write_text(res.stdout, encoding="utf-8")

        for fname in ["wifi7-qos-windows.csv", "wifi7-flowmon.xml", "baseline3-control.csv", "baseline4-control.csv"]:
            src_f = ns3_dir / fname
            if src_f.exists():
                (run_dir / fname).write_bytes(src_f.read_bytes())

        root = ET.parse(run_dir / "wifi7-flowmon.xml").getroot()
        flow_ports = {}
        for flow in root.find("Ipv4FlowClassifier").findall("Flow"):
            fid = flow.attrib["flowId"]
            if int(flow.attrib.get("protocol", 0)) == 17:
                dport = int(flow.attrib.get("destinationPort", 0))
                if 9000 <= dport <= 9005:
                    flow_ports[fid] = dport

        b1_tx = b1_rx = b2_tx = b2_rx = 0
        delay_ns = 0.0
        for flow in root.find("FlowStats").findall("Flow"):
            fid = flow.attrib["flowId"]
            if fid not in flow_ports:
                continue
            tx = int(flow.attrib["txPackets"])
            rx = int(flow.attrib["rxPackets"])
            delay_ns += float(flow.attrib["delaySum"].replace("+", "").replace("ns", ""))
            if flow_ports[fid] < 9003:
                b1_tx += tx
                b1_rx += rx
            else:
                b2_tx += tx
                b2_rx += rx

        tot_tx = b1_tx + b2_tx
        tot_rx = b1_rx + b2_rx
        b1_tp = b1_rx * 1052.0 * 8.0 / 9.0 / 1e6
        b2_tp = b2_rx * 1052.0 * 8.0 / 9.0 / 1e6
        tot_tp = b1_tp + b2_tp
        mean_delay = (delay_ns / tot_rx / 1e6) if tot_rx > 0 else 0.0
        loss_pct = (100.0 * (tot_tx - tot_rx) / tot_tx) if tot_tx > 0 else 0.0
        jain = (tot_tp ** 2 / (2.0 * (b1_tp ** 2 + b2_tp ** 2))) if tot_tp > 0 else 0.0

        summary_rows.append({
            "Scenario_Case": case_name,
            "AP_Distance_m": dist,
            "Method": m_name,
            "Throughput_Mbps": round(tot_tp, 4),
            "Mean_delay_ms": round(mean_delay, 4),
            "Packet_loss_percent": round(loss_pct, 4),
            "BSS1_Throughput_Mbps": round(b1_tp, 4),
            "BSS2_Throughput_Mbps": round(b2_tp, 4),
            "Jain_Fairness_Index": round(jain, 6),
        })

out_csv = out_base / "comparison_s2.csv"
with out_csv.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=summary_rows[0].keys())
    writer.writeheader()
    writer.writerows(summary_rows)

print("\n=== COMPARISON S2 (35m & 55m - SUDDEN TRAFFIC SURGE) ===")
for r in summary_rows:
    print(f"{r['Scenario_Case']:<22} | {r['Method']:<10} | TP={r['Throughput_Mbps']:<8} | Delay={r['Mean_delay_ms']:<8} ms | Loss={r['Packet_loss_percent']:<6}% | Jain={r['Jain_Fairness_Index']:.4f}")
