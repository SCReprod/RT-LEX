#!/usr/bin/env python3
"""Quick analysis helper for benchmark_results.csv.

Summaries throughput and latency grouped by (engine, operation, workload_type).
"""

import argparse
import csv
from collections import defaultdict
from statistics import mean
from pathlib import Path


def load_rows(csv_path: Path):
    with csv_path.open(newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        return list(reader)


def to_float(row, key, default=0.0):
    try:
        return float(row.get(key, default))
    except (TypeError, ValueError):
        return default


def summarize(rows):
    bucket = defaultdict(list)
    for row in rows:
        key = (row.get("Engine", ""), row.get("Operation", ""), row.get("WorkloadType", ""))
        bucket[key].append(row)

    lines = []
    for (engine, op, workload), items in sorted(bucket.items()):
        tput = mean(to_float(r, "Throughput(MB/s)") for r in items)
        p99 = mean(to_float(r, "Lat_P99(us)") for r in items)
        iops = mean(to_float(r, "IOPS") for r in items)
        lines.append((engine, op, workload, tput, p99, iops, len(items)))
    return lines


def main():
    parser = argparse.ArgumentParser(description="Summarize benchmark_results.csv")
    parser.add_argument("--csv", dest="csv_path", default="output/benchmark_results.csv", help="Path to benchmark_results.csv")
    args = parser.parse_args()

    csv_path = Path(args.csv_path)
    if not csv_path.exists():
        print(f"[Error] CSV not found: {csv_path}")
        return 1

    rows = load_rows(csv_path)
    if not rows:
        print("[Info] CSV is empty.")
        return 0

    print(f"[Info] Loaded {len(rows)} rows from {csv_path}")
    summaries = summarize(rows)
    print("\nEngine | Operation | Workload | Avg Throughput (MB/s) | Avg P99 (us) | Avg IOPS | Runs")
    for engine, op, workload, tput, p99, iops, count in summaries:
        print(f"{engine:8} | {op:10} | {workload:10} | {tput:18.2f} | {p99:10.2f} | {iops:8.2f} | {count}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
