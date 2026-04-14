#!/usr/bin/env python3
"""Plot benchmark_results.csv into quick PNGs (throughput and p99)."""

import argparse
import csv
from collections import defaultdict
from pathlib import Path

import matplotlib.pyplot as plt


def load_rows(csv_path: Path):
    with csv_path.open(newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        return list(reader)


def to_float(row, key, default=0.0):
    try:
        return float(row.get(key, default))
    except (TypeError, ValueError):
        return default


def plot_metric(rows, metric: str, output_dir: Path) -> None:
    bucket = defaultdict(list)
    for row in rows:
        op = row.get("Operation", "")
        engine = row.get("Engine", "")
        workload = row.get("WorkloadType", "")
        bucket[op].append((engine, workload, to_float(row, metric)))

    for op, entries in bucket.items():
        labels = [f"{eng}\n{work}" for eng, work, _ in entries]
        vals = [v for _, _, v in entries]

        fig, ax = plt.subplots(figsize=(0.4 * len(entries) + 4, 4))
        ax.bar(labels, vals, color="#4f81bd")
        ax.set_ylabel(metric)
        ax.set_title(f"{metric} - {op}")
        plt.xticks(rotation=30, ha="right")
        plt.tight_layout()

        out_path = output_dir / f"{metric.replace('/', '').replace(' ', '_')}_{op}.png"
        fig.savefig(out_path, dpi=200)
        plt.close(fig)
        print(f"[Write] {out_path}")


def main():
    parser = argparse.ArgumentParser(description="Plot benchmark results")
    parser.add_argument("--csv", dest="csv_path", default="output/benchmark_results.csv", help="Path to benchmark_results.csv")
    parser.add_argument("--out", dest="output_dir", default="output/plots", help="Directory to save plots")
    args = parser.parse_args()

    csv_path = Path(args.csv_path)
    output_dir = Path(args.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    if not csv_path.exists():
        print(f"[Error] CSV not found: {csv_path}")
        return 1

    rows = load_rows(csv_path)
    if not rows:
        print("[Info] CSV is empty, nothing to plot.")
        return 0

    plot_metric(rows, "Throughput(MB/s)", output_dir)
    plot_metric(rows, "Lat_P99(us)", output_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
