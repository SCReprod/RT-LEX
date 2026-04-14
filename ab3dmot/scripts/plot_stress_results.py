#!/usr/bin/env python3
import os
import pandas as pd
import matplotlib.pyplot as plt
import numpy as np

CSV_PATH = "./output/ab3dmot/ab3dmot_stress_results.csv"
OUT_DIR = "./output/ab3dmot"
os.makedirs(OUT_DIR, exist_ok=True)

df = pd.read_csv(CSV_PATH)

# Keep only successful runs for metric plots
ok = df[df["Status"] == "Success"].copy()
ok["Threads"] = ok["Threads"].astype(int)

engines = ["rtlex", "rocksdb", "rosfs", "memory", "sqlite", "mcap", "rosbag"]
colors = {
    "rtlex": "#1f77b4",
    "rocksdb": "#ff7f0e",
    "rosfs": "#2ca02c",
    "memory": "#d62728",
    "sqlite": "#9467bd",
    "mcap": "#8c564b",
    "rosbag": "#e377c2",
}

# 1) Writes/s vs threads
plt.figure(figsize=(10, 6))
for e in engines:
    sub = ok[ok["Engine"] == e].sort_values("Threads")
    if len(sub) == 0:
        continue
    plt.plot(sub["Threads"], sub["Writes_per_sec"], marker="o", label=e, color=colors.get(e))
plt.xlabel("Threads")
plt.ylabel("Writes per second")
plt.title("AB3DMOT Stress: Throughput vs Threads")
plt.xticks([1, 4, 8, 16])
plt.grid(True, alpha=0.3)
plt.legend()
plt.tight_layout()
plt.savefig(os.path.join(OUT_DIR, "ab3dmot_stress_writes_vs_threads.png"), dpi=200)
plt.close()

# 2) Engine RAM at 16 threads (include timeout engines as 0)
ram16 = df[df["Threads"] == 16][["Engine", "Engine_RAM_MB", "Status"]].copy()
ram16 = ram16.set_index("Engine").reindex(engines).reset_index()
ram16["Engine_RAM_MB"] = ram16["Engine_RAM_MB"].fillna(0)

plt.figure(figsize=(10, 6))
bars = plt.bar(ram16["Engine"], ram16["Engine_RAM_MB"], color=[colors.get(e) for e in ram16["Engine"]])
for i, (v, s) in enumerate(zip(ram16["Engine_RAM_MB"], ram16["Status"])):
    label = f"{v:.1f}"
    if s != "Success":
        label += f" ({s})"
    plt.text(i, v + max(1, 0.01 * (ram16["Engine_RAM_MB"].max() + 1)), label, ha="center", va="bottom", fontsize=8, rotation=0)
plt.ylabel("Engine RAM (MB)")
plt.title("AB3DMOT Stress: Engine RAM at 16 Threads")
plt.grid(True, axis="y", alpha=0.3)
plt.tight_layout()
plt.savefig(os.path.join(OUT_DIR, "ab3dmot_stress_engine_ram_t16.png"), dpi=200)
plt.close()

# 3) Status heatmap-like table (engine x threads)
pivot = df.pivot_table(index="Engine", columns="Threads", values="Status", aggfunc="first")
pivot = pivot.reindex(index=engines, columns=[1,4,8,16])

status_to_num = {"Success": 2, "Timeout": 1}
num = pivot.replace(status_to_num).fillna(0).astype(float).values

plt.figure(figsize=(8, 4))
plt.imshow(num, aspect="auto", cmap=plt.cm.YlGn, vmin=0, vmax=2)
plt.yticks(np.arange(len(engines)), engines)
plt.xticks(np.arange(4), [1,4,8,16])
plt.xlabel("Threads")
plt.title("AB3DMOT Stress: Run Status (Success/Timeout)")
for i in range(len(engines)):
    for j, t in enumerate([1,4,8,16]):
        txt = str(pivot.loc[engines[i], t])
        plt.text(j, i, txt, ha="center", va="center", fontsize=8, color="black")
plt.tight_layout()
plt.savefig(os.path.join(OUT_DIR, "ab3dmot_stress_status_matrix.png"), dpi=200)
plt.close()

print("Saved plots to:", OUT_DIR)
for fn in [
    "ab3dmot_stress_writes_vs_threads.png",
    "ab3dmot_stress_engine_ram_t16.png",
    "ab3dmot_stress_status_matrix.png",
]:
    print(" -", os.path.join(OUT_DIR, fn))
