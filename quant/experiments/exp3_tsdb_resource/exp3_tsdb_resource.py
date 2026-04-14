#!/usr/bin/env python3
"""
Experiment 3 — TSDB Edge Memory & CPU Overhead (Full Dataset)

Demonstrate that mainstream TSDBs consume excessive memory and CPU when
ingesting high-frequency heterogeneous sensor data, making them unsuitable for edge.

TSDBs tested (all via Docker, no native libraries required):
  - InfluxDB 2.7        (influxdb-client SDK)
  - TDengine 3.3        (REST API on port 6041)
  - Apache IoTDB 1.3    (REST API on port 18080)
  - VictoriaMetrics 1.x (Prometheus remote-write / import API)
  - Raw file append     (baseline, minimal overhead)
"""

import argparse
import csv
import json
import os
import struct
import subprocess
import sys
import tempfile
import threading
import time

import psutil
import requests

try:
    from influxdb_client import InfluxDBClient, Point, WritePrecision
    from influxdb_client.client.write_api import SYNCHRONOUS
    HAS_INFLUX = True
except ImportError:
    HAS_INFLUX = False
    print("WARNING: influxdb-client not installed, InfluxDB test skipped.")

# ─── Docker container names / ports ─────────────────────────────
INFLUX_CONTAINER = "exp3_influxdb"
INFLUX_PORT      = 18086
INFLUX_ORG       = "quant"
INFLUX_BUCKET    = "sensor"
INFLUX_TOKEN     = "exp3-influx-token"
INFLUX_USER      = "admin"
INFLUX_PASS      = "adminadmin"

TD_CONTAINER     = "exp3_tdengine"
TD_REST_PORT     = 16041
TD_REST_URL      = f"http://127.0.0.1:{TD_REST_PORT}"
TD_USER          = "root"
TD_PASS          = "taosdata"

IOTDB_CONTAINER  = "exp3_iotdb"
IOTDB_REST_PORT  = 18080
IOTDB_REST_URL   = f"http://127.0.0.1:{IOTDB_REST_PORT}"

VM_CONTAINER     = "exp3_victoriametrics"
VM_PORT          = 18428


# ─── Shared helpers ─────────────────────────────────────────────

def read_bin_messages(bin_path: str) -> list:
    """Read ONLY (timestamp_ns, payload_size) to prevent HTTP OOM."""
    msgs = []
    with open(bin_path, "rb") as f:
        name_len = struct.unpack("<I", f.read(4))[0]
        f.read(name_len)
        f.read(1)
        f.read(4)
        count_raw = f.read(8)
        if not count_raw: return msgs
        count = struct.unpack("<Q", count_raw)[0]
        
        for _ in range(count):
            raw = f.read(8)
            if len(raw) < 8: break
            ts = struct.unpack("<Q", raw)[0]
            dlen = struct.unpack("<I", f.read(4))[0]
            f.seek(dlen, 1) # Skip actual payload bytes
            msgs.append((ts, dlen))
    return msgs

def collect_topics(data_dirs):
    """Recursively find ALL .bin files to ensure high cardinality."""
    result = []
    for d in data_dirs:
        for root, _, filenames in os.walk(d):
            for f in filenames:
                if f.endswith(".bin"):
                    # e.g., "Circle_01_camera_imu"
                    dir_name = os.path.basename(root).replace("_bench_bin", "")
                    file_name = f.replace(".bin", "")
                    topic = f"{dir_name}_{file_name}"
                    result.append((topic, os.path.join(root, f)))
    return sorted(result)

def _docker_rm(name):
    subprocess.run(["docker", "rm", "-f", name], capture_output=True)

def _make_result(system, total, elapsed, peak_rss, avg_rss, peak_cpu, avg_cpu):
    return {
        "system": system,
        "total_points": total,
        "elapsed_sec": round(elapsed, 2),
        "throughput_kops": round(total / elapsed / 1000, 2) if elapsed > 0 else 0,
        "peak_rss_mb": round(peak_rss, 1),
        "avg_rss_mb": round(avg_rss, 1),
        "peak_cpu_pct": round(peak_cpu, 1),
        "avg_cpu_pct": round(avg_cpu, 1),
    }

class DockerStatsMonitor:
    """High-frequency docker stats sampler."""
    def __init__(self, container, interval=0.2): # 提升采样率至 0.2s
        self.container = container
        self.interval = interval
        self._mem_samples = []
        self._cpu_samples = []
        self._stop = threading.Event()
        self._thread = None

    def start(self):
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        if self._thread: self._thread.join(timeout=3)

    def _run(self):
        while not self._stop.is_set():
            try:
                r = subprocess.run(
                    ["docker", "stats", "--no-stream", "--format", "{{.MemUsage}}|{{.CPUPerc}}", self.container],
                    capture_output=True, text=True, timeout=2
                )
                if r.returncode == 0 and r.stdout.strip():
                    parts = r.stdout.strip().split("|")
                    mem = self._parse_mem(parts[0].split("/")[0].strip())
                    cpu = float(parts[1].strip().replace('%', '')) if len(parts) > 1 else 0.0
                    if mem > 0: self._mem_samples.append(mem)
                    self._cpu_samples.append(cpu)
            except Exception: pass
            self._stop.wait(self.interval)

    @staticmethod
    def _parse_mem(s):
        units = {"GiB": 1024**3, "MiB": 1024**2, "KiB": 1024, "GB": 1e9, "MB": 1e6, "KB": 1e3, "B": 1}
        for u, m in sorted(units.items(), key=lambda x: -len(x[0])):
            if s.endswith(u): return int(float(s[:-len(u)].strip()) * m)
        return 0

    def get_stats(self):
        peak_rss = max(self._mem_samples) / (1024**2) if self._mem_samples else 0.0
        avg_rss = sum(self._mem_samples) / len(self._mem_samples) / (1024**2) if self._mem_samples else 0.0
        peak_cpu = max(self._cpu_samples) if self._cpu_samples else 0.0
        avg_cpu = sum(self._cpu_samples) / len(self._cpu_samples) if self._cpu_samples else 0.0
        return peak_rss, avg_rss, peak_cpu, avg_cpu

class ProcessStatsMonitor:
    """Non-blocking background sampler for native Python processes."""
    def __init__(self, pid, interval=0.1):
        self.proc = psutil.Process(pid)
        self.interval = interval
        self.cpu_samples = []
        self._stop = threading.Event()
        self.proc.cpu_percent(interval=None) # Init

    def start(self):
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        if self._thread: self._thread.join(timeout=2)

    def _run(self):
        while not self._stop.is_set():
            try:
                self.cpu_samples.append(self.proc.cpu_percent(interval=None))
            except psutil.NoSuchProcess: break
            self._stop.wait(self.interval)

    def get_cpu_stats(self):
        peak_cpu = max(self.cpu_samples) if self.cpu_samples else 0.0
        avg_cpu = sum(self.cpu_samples) / len(self.cpu_samples) if self.cpu_samples else 0.0
        return peak_cpu, avg_cpu


# ─── InfluxDB ───────────────────────────────────────────────────

def run_influxdb(topics):
    if not HAS_INFLUX: return None
    _docker_rm(INFLUX_CONTAINER)
    print("\n=== InfluxDB 2.7 ===")

    subprocess.run([
        "docker", "run", "-d", "--name", INFLUX_CONTAINER, "-p", f"{INFLUX_PORT}:8086",
        "-e", "DOCKER_INFLUXDB_INIT_MODE=setup",
        "-e", f"DOCKER_INFLUXDB_INIT_USERNAME={INFLUX_USER}",
        "-e", f"DOCKER_INFLUXDB_INIT_PASSWORD={INFLUX_PASS}",
        "-e", f"DOCKER_INFLUXDB_INIT_ORG={INFLUX_ORG}",
        "-e", f"DOCKER_INFLUXDB_INIT_BUCKET={INFLUX_BUCKET}",
        "-e", f"DOCKER_INFLUXDB_INIT_ADMIN_TOKEN={INFLUX_TOKEN}",
        "influxdb:2.7"
    ], capture_output=True)

    print("  Waiting for InfluxDB ...", end="", flush=True)
    for _ in range(30):
        time.sleep(2)
        try:
            requests.get(f"http://localhost:{INFLUX_PORT}/ping").raise_for_status()
            break
        except: print(".", end="", flush=True)
    print()

    monitor = DockerStatsMonitor(INFLUX_CONTAINER)
    monitor.start()

    client = InfluxDBClient(url=f"http://localhost:{INFLUX_PORT}", token=INFLUX_TOKEN, org=INFLUX_ORG)
    write_api = client.write_api(write_options=SYNCHRONOUS)
    total = 0
    t0 = time.time()

    for topic, path in topics:
        msgs = read_bin_messages(path)
        batch = []
        for ts_ns, psize in msgs:
            batch.append(Point("sensor").tag("topic", topic).field("payload_size", psize).time(ts_ns, WritePrecision.NS))
            if len(batch) >= 5000:
                try: write_api.write(bucket=INFLUX_BUCKET, record=batch)
                except Exception as e: print(f"  write err: {e}"); break
                total += len(batch)
                batch = []
        if batch:
            try: write_api.write(bucket=INFLUX_BUCKET, record=batch)
            except Exception: pass
            total += len(batch)
        print(f"  {topic}: {len(msgs)} pts")

    elapsed = time.time() - t0
    time.sleep(2)
    monitor.stop()
    client.close()
    
    peak_rss, avg_rss, peak_cpu, avg_cpu = monitor.get_stats()
    _docker_rm(INFLUX_CONTAINER)

    print(f"  total={total}  elapsed={elapsed:.1f}s  peak_rss={peak_rss:.1f} MB  peak_cpu={peak_cpu:.1f}%")
    return _make_result("InfluxDB", total, elapsed, peak_rss, avg_rss, peak_cpu, avg_cpu)


# ─── TDengine ───────────────────────────────────────────────────

def _td_sql(sql, db=None):
    url = f"{TD_REST_URL}/rest/sql" + (f"/{db}" if db else "")
    r = requests.post(url, data=sql.encode('utf-8'), auth=(TD_USER, TD_PASS), timeout=30)
    return r.json()

def run_tdengine(topics):
    _docker_rm(TD_CONTAINER)
    print("\n=== TDengine 3.x ===")

    subprocess.run([
        "docker", "run", "-d", "--name", TD_CONTAINER, "-p", f"{TD_REST_PORT}:6041",
        "tdengine/tdengine:3.3.2.0"
    ], capture_output=True)

    print("  Waiting for TDengine ...", end="", flush=True)
    for _ in range(30):
        time.sleep(2)
        try:
            if _td_sql("SELECT server_version()").get("code") == 0: break
        except: print(".", end="", flush=True)
    print()

    _td_sql("CREATE DATABASE IF NOT EXISTS quant PRECISION 'ns'")
    monitor = DockerStatsMonitor(TD_CONTAINER)
    monitor.start()
    
    total = 0
    t0 = time.time()

    for topic, path in topics:
        msgs = read_bin_messages(path)
        safe_topic = "".join(c if c.isalnum() else "_" for c in topic)
        tbl = f"t_{safe_topic}"
        
        _td_sql(f"CREATE STABLE IF NOT EXISTS robot_data (ts TIMESTAMP, payload_size INT) TAGS (src NCHAR(64))", db="quant")
        _td_sql(f"CREATE TABLE IF NOT EXISTS {tbl} USING robot_data TAGS ('{topic}')", db="quant")

        batch = []
        for ts_ns, psize in msgs:
            batch.append(f"({ts_ns},{psize})")
            # Batch size reduced to 1000 to prevent 'Payload Too Large'
            if len(batch) >= 1000:
                try: _td_sql(f"INSERT INTO {tbl} VALUES " + " ".join(batch), db="quant")
                except Exception as e: print(f"  write err: {e}"); break
                total += len(batch)
                batch = []
        if batch:
            try: _td_sql(f"INSERT INTO {tbl} VALUES " + " ".join(batch), db="quant")
            except Exception: pass
            total += len(batch)
        print(f"  {topic}: {len(msgs)} pts")

    elapsed = time.time() - t0
    time.sleep(2)
    monitor.stop()
    
    peak_rss, avg_rss, peak_cpu, avg_cpu = monitor.get_stats()
    _docker_rm(TD_CONTAINER)

    print(f"  total={total}  elapsed={elapsed:.1f}s  peak_rss={peak_rss:.1f} MB  peak_cpu={peak_cpu:.1f}%")
    return _make_result("TDengine", total, elapsed, peak_rss, avg_rss, peak_cpu, avg_cpu)


# ─── Apache IoTDB ───────────────────────────────────────────────

def run_iotdb(topics):
    _docker_rm(IOTDB_CONTAINER)
    print("\n=== Apache IoTDB 1.3 ===")

    subprocess.run([
        "docker", "run", "-d", "--name", IOTDB_CONTAINER, "-p", f"{IOTDB_REST_PORT}:18080",
        "-e", "enable_rest_service=true", "apache/iotdb:1.3.2-standalone"
    ], capture_output=True)

    print("  Waiting for IoTDB ...", end="", flush=True)
    sess = requests.Session()
    sess.auth = ("root", "root")
    sess.headers.update({"Content-Type": "application/json"})
    
    for _ in range(45):
        time.sleep(2)
        try:
            if sess.post(f"{IOTDB_REST_URL}/rest/v1/query", json={"sql": "show version"}, timeout=5).status_code == 200: break
        except: print(".", end="", flush=True)
    print()

    monitor = DockerStatsMonitor(IOTDB_CONTAINER)
    monitor.start()
    
    total = 0
    t0 = time.time()
    nq_url = f"{IOTDB_REST_URL}/rest/v1/nonQuery"

    for topic, path in topics:
        msgs = read_bin_messages(path)
        safe_topic = "".join(c if c.isalnum() else "_" for c in topic)
        device = f"root.sensor.{safe_topic}"

        batch_ts, batch_val = [], []
        for ts_ns, psize in msgs:
            batch_ts.append(ts_ns // 1_000_000)
            batch_val.append(psize)
            if len(batch_ts) >= 5000:
                rows = ",".join(f"({t},{v})" for t, v in zip(batch_ts, batch_val))
                try: sess.post(nq_url, json={"sql": f"INSERT INTO {device}(timestamp, payload_size) VALUES {rows}"}, timeout=30)
                except Exception as e: print(f"  write err: {e}"); break
                total += len(batch_ts)
                batch_ts, batch_val = [], []
        if batch_ts:
            rows = ",".join(f"({t},{v})" for t, v in zip(batch_ts, batch_val))
            try: sess.post(nq_url, json={"sql": f"INSERT INTO {device}(timestamp, payload_size) VALUES {rows}"}, timeout=30)
            except Exception: pass
            total += len(batch_ts)
        print(f"  {topic}: {len(msgs)} pts")

    elapsed = time.time() - t0
    time.sleep(2)
    monitor.stop()
    
    peak_rss, avg_rss, peak_cpu, avg_cpu = monitor.get_stats()
    _docker_rm(IOTDB_CONTAINER)

    print(f"  total={total}  elapsed={elapsed:.1f}s  peak_rss={peak_rss:.1f} MB  peak_cpu={peak_cpu:.1f}%")
    return _make_result("Apache IoTDB", total, elapsed, peak_rss, avg_rss, peak_cpu, avg_cpu)


# ─── VictoriaMetrics ────────────────────────────────────────────

def run_victoriametrics(topics):
    _docker_rm(VM_CONTAINER)
    print("\n=== VictoriaMetrics (standalone) ===")

    subprocess.run([
        "docker", "run", "-d", "--name", VM_CONTAINER, "-p", f"{VM_PORT}:8428",
        "victoriametrics/victoria-metrics:v1.106.1"
    ], capture_output=True)

    print("  Waiting for VictoriaMetrics ...", end="", flush=True)
    for _ in range(30):
        time.sleep(2)
        try:
            if requests.get(f"http://127.0.0.1:{VM_PORT}/health", timeout=3).status_code == 200: break
        except: print(".", end="", flush=True)
    print()

    monitor = DockerStatsMonitor(VM_CONTAINER)
    monitor.start()
    total = 0
    t0 = time.time()

    # CRITICAL FIX: Add 'label:topic' to force Inverted Index creation and prevent Cardinality Cheating
    import_url = f"http://127.0.0.1:{VM_PORT}/api/v1/import/csv?format=1:metric:payload_size,2:label:topic,3:time:unix_ms"

    for topic, path in topics:
        msgs = read_bin_messages(path)
        lines = []
        for ts_ns, psize in msgs:
            ts_ms = ts_ns // 1_000_000
            # format -> metric_value, topic_label, timestamp_ms
            lines.append(f"{psize},{topic},{ts_ms}")
            if len(lines) >= 10000:
                body = "\n".join(lines) + "\n"
                try: requests.post(import_url, data=body, headers={"Content-Type": "text/plain"}, timeout=30)
                except Exception as e: print(f"  write err: {e}"); break
                total += len(lines)
                lines = []
        if lines:
            body = "\n".join(lines) + "\n"
            try: requests.post(import_url, data=body, headers={"Content-Type": "text/plain"}, timeout=30)
            except Exception: pass
            total += len(lines)
        print(f"  {topic}: {len(msgs)} pts")

    elapsed = time.time() - t0
    time.sleep(2)
    monitor.stop()
    
    peak_rss, avg_rss, peak_cpu, avg_cpu = monitor.get_stats()
    _docker_rm(VM_CONTAINER)

    print(f"  total={total}  elapsed={elapsed:.1f}s  peak_rss={peak_rss:.1f} MB  peak_cpu={peak_cpu:.1f}%")
    return _make_result("VictoriaMetrics", total, elapsed, peak_rss, avg_rss, peak_cpu, avg_cpu)


# ─── Raw file (pwrite) baseline ────────────────────────────────

def run_raw_file(topics):
    print("\n=== Raw File (pwrite) ===")

    proc = psutil.Process()
    base_rss = proc.memory_info().rss
    peak_rss = base_rss
    total = 0

    log_path = tempfile.mktemp(suffix=".log", dir="/tmp")
    
    # Non-blocking CPU monitor for the raw file python process
    monitor = ProcessStatsMonitor(os.getpid(), interval=0.1)
    monitor.start()
    
    t0 = time.time()

    with open(log_path, "wb") as f:
        for topic, path in topics:
            msgs = read_bin_messages(path)
            # Fast, tight loop to push disk IO limits without python blocking
            for ts_ns, psize in msgs:
                f.write(struct.pack("<QI", ts_ns, psize))
                total += 1
            cur = proc.memory_info().rss
            if cur > peak_rss: peak_rss = cur
            print(f"  {topic}: {len(msgs)} pts")

    elapsed = time.time() - t0
    monitor.stop()
    
    peak_mb = peak_rss / (1024**2)
    base_mb = base_rss / (1024**2)
    os.remove(log_path)

    peak_cpu, avg_cpu = monitor.get_cpu_stats()

    print(f"  total={total}  elapsed={elapsed:.1f}s  peak_rss={peak_mb:.1f} MB  peak_cpu={peak_cpu:.1f}%")
    return _make_result("Raw File (pwrite)", total, elapsed, peak_mb, (peak_mb + base_mb) / 2, peak_cpu, avg_cpu)


# ─── Main ──────────────────────────────────────────────────────

CSV_FIELDS = ["system", "total_points", "elapsed_sec", "throughput_kops",
              "peak_rss_mb", "avg_rss_mb", "peak_cpu_pct", "avg_cpu_pct"]

def main():
    parser = argparse.ArgumentParser(description="Exp3: TSDB Edge Memory & CPU Overhead")
    parser.add_argument("--data-dirs", nargs="+", required=True, help="bench_bin directories")
    parser.add_argument("--output-csv", required=True, help="Output CSV")
    args = parser.parse_args()

    topics = collect_topics(args.data_dirs)
    if not topics:
        print("No .bin files found in specified directories!")
        sys.exit(1)
    print(f"Found {len(topics)} topic files across {len(args.data_dirs)} directories\n")

    results = []

    for fn in [run_influxdb, run_tdengine, run_iotdb, run_victoriametrics, run_raw_file]:
        try:
            r = fn(topics)
            if r: results.append(r)
        except Exception as e:
            print(f"  ERROR in {fn.__name__}: {e}")

    if results:
        os.makedirs(os.path.dirname(os.path.abspath(args.output_csv)), exist_ok=True)
        with open(args.output_csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=CSV_FIELDS)
            w.writeheader()
            w.writerows(results)
        print(f"\n✓ Results written to: {args.output_csv}")

if __name__ == "__main__":
    main()