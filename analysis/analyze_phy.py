import csv
from collections import Counter
from pathlib import Path

folder = Path(__file__).resolve().parent.parent / "results" / "phy-verification"

with open(folder / "wifi7-phy-trace.csv") as f:
    rows = list(csv.DictReader(f))

modulations = Counter(
    row["Modulation"] for row in rows
)

print("===== MODULATION SUMMARY =====")

with open(folder / "modulation-summary.csv", "w") as f:
    writer = csv.writer(f)
    writer.writerow(["Modulation", "PPDU_Count", "Percentage"])

    for modulation, count in sorted(modulations.items()):
        percentage = count / len(rows) * 100
        writer.writerow([modulation, count, round(percentage, 6)])
        print(modulation, count, f"{percentage:.6f}%")

print("\n===== AP POWER SUMMARY =====")

with open(folder / "power-summary.csv", "w") as f:
    writer = csv.writer(f)

    writer.writerow([
        "AP", "Start_s", "End_s",
        "TxPower_dBm", "PPDU_Count", "Percentage"
    ])

    for ap in [1, 2]:
        for start, end in [(1, 4), (4, 7), (7, 10)]:

            selected = [
                row for row in rows
                if int(row["AP"]) == ap
                and start <= float(row["Time_s"]) < end
            ]

            powers = Counter(
                float(row["TxPower_dBm"])
                for row in selected
            )

            for power, count in sorted(powers.items()):
                percentage = count / len(selected) * 100

                writer.writerow([
                    ap, start, end, power,
                    count, round(percentage, 6)
                ])

                print(
                    f"AP{ap} | {start}-{end}s | "
                    f"{power} dBm | {count} PPDU | "
                    f"{percentage:.2f}%"
                )
