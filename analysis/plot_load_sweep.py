import csv
from pathlib import Path

import matplotlib
matplotlib.use("Agg")

import matplotlib.pyplot as plt

folder = Path(__file__).resolve().parent.parent / "results" / "load-sweep"
output = folder / "figures"
output.mkdir(exist_ok=True)

with open(folder / "summary.csv") as f:
    rows = list(csv.DictReader(f))

load = [float(r["Offered_load_Mbps"]) for r in rows]
throughput = [float(r["Throughput_Mbps"]) for r in rows]
delay = [float(r["Mean_delay_ms"]) for r in rows]
loss = [float(r["Packet_loss_percent"]) for r in rows]
jitter = [float(r["Mean_jitter_ms"]) for r in rows]

plt.rcParams.update({
    "font.size": 11,
    "figure.figsize": (8, 5),
    "axes.grid": True,
    "grid.alpha": 0.3,
    "lines.linewidth": 2,
    "lines.markersize": 6
})


def save_figure(name):
    plt.tight_layout()
    plt.savefig(output / f"{name}.png", dpi=300)
    plt.savefig(output / f"{name}.pdf")
    plt.close()


# Figure 1: Throughput

plt.figure()

plt.plot(
    load, throughput,
    marker="o",
    label="Measured UDP throughput"
)

plt.plot(
    [0, max(load)],
    [0, max(load)],
    linestyle="--",
    label="Ideal throughput (y = x)"
)

plt.axhline(
    128.615,
    linestyle=":",
    label="Observed saturation level"
)

plt.xlabel("Offered load (Mbps)")
plt.ylabel("Throughput (Mbps)")
plt.title("Throughput versus Offered Load")
plt.legend()

save_figure("throughput_vs_load")


# Figure 2: Mean delay

plt.figure()

plt.plot(load, delay, marker="o")

plt.xlabel("Offered load (Mbps)")
plt.ylabel("Mean IP delay (ms)")
plt.title("Mean Delay versus Offered Load")

save_figure("delay_vs_load")


# Figure 3: Packet loss

plt.figure()

plt.plot(load, loss, marker="o")

plt.xlabel("Offered load (Mbps)")
plt.ylabel("Packet non-delivery (%)")
plt.title("Packet Non-delivery versus Offered Load")

save_figure("loss_vs_load")


# Figure 4: Mean jitter

plt.figure()

plt.plot(load, jitter, marker="o")

plt.xlabel("Offered load (Mbps)")
plt.ylabel("Mean jitter (ms)")
plt.title("Mean Jitter versus Offered Load")

save_figure("jitter_vs_load")


print("All figures saved to:", output)
