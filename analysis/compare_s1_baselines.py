import csv
from pathlib import Path

fixed_file = Path("results/s1-fixed-thresholds/summary.csv")
adaptive_file = Path("results/s1-baseline3/summary.csv")
output_file = Path("results/s1-baseline3/comparison_s1.csv")

methods = [
    ("Baseline 1", -82),
    ("Baseline 2", -62),
]

rows = []

with fixed_file.open(newline="", encoding="utf-8") as f:
    fixed_rows = list(csv.DictReader(f))

for method, threshold in methods:
    for r in fixed_rows:
        if int(float(r["OBSS_PD_dBm"])) != threshold:
            continue

        bss1 = float(r["BSS1_Throughput_Mbps"])
        bss2 = float(r["BSS2_Throughput_Mbps"])
        total = bss1 + bss2

        rows.append({
            "Method": method,
            "Interval_ms": float(r["Interval_ms"]),
            "Offered_load_Mbps": float(r["Offered_load_Mbps"]),
            "Throughput_Mbps": float(r["Throughput_Mbps"]),
            "Mean_delay_ms": float(r["Mean_delay_ms"]),
            "Packet_loss_percent": float(r["Packet_loss_percent"]),
            "BSS1_Throughput_Mbps": bss1,
            "BSS2_Throughput_Mbps": bss2,
            "Jain_Fairness_Index": (
                total ** 2 / (2 * (bss1 ** 2 + bss2 ** 2))
                if total else 0
            ),
            "OBSS_PD_dBm": threshold,
        })

with adaptive_file.open(newline="", encoding="utf-8") as f:
    adaptive_rows = list(csv.DictReader(f))

for r in adaptive_rows:
    rows.append({
        "Method": "Baseline 3",
        "Interval_ms": float(r["Interval_ms"]),
        "Offered_load_Mbps": float(r["Offered_load_Mbps"]),
        "Throughput_Mbps": float(r["Throughput_Mbps"]),
        "Mean_delay_ms": float(r["Mean_delay_ms"]),
        "Packet_loss_percent": float(r["Packet_loss_percent"]),
        "BSS1_Throughput_Mbps": float(r["BSS1_Throughput_Mbps"]),
        "BSS2_Throughput_Mbps": float(r["BSS2_Throughput_Mbps"]),
        "Jain_Fairness_Index": float(r["Jain_Fairness_Index"]),
        "OBSS_PD_dBm": "Adaptive",
    })

rows.sort(key=lambda r: (r["Interval_ms"], r["Method"]))

if len(rows) != 24:
    raise SystemExit(f"Expected 24 rows, got {len(rows)}")

with output_file.open("w", newline="", encoding="utf-8") as f:
    writer = csv.DictWriter(f, fieldnames=rows[0].keys())
    writer.writeheader()
    writer.writerows(rows)

print(f"Successfully created {len(rows)} comparison rows.")
print(f"Output: {output_file}")
