# RT-LEX Quantitative Motivation Experiments

This directory contains five independent pre-experiments (motivation experiments) that quantitatively demonstrate the structural mismatch between existing general-purpose storage engines/index structures and the "monotonic, high-frequency, long-sequence" data patterns inherent to edge robotics.

## Directory Structure

```
quant/
├── CMakeLists.txt              # Build configuration (all C++ experiments)
├── README.md                   # This file
├── baselines/                  # (Baseline repos & libs referenced from ../baselines/)
├── experiments/
│   ├── exp1_btree_fragmentation/   # B+ tree space waste under monotonic insertion
│   ├── exp2_lsm_memtable/         # LSM MemTable memory vs flush latency tradeoff
│   ├── exp3_tsdb_resource/         # TSDB (InfluxDB) edge resource overload
│   ├── exp4_learned_index_memory/  # Learned index memory footprint scaling
│   └── exp5_periodicity_jitter/    # Robot timestamp periodicity & jitter analysis
├── scripts/
│   ├── bench_bin_reader.hpp    # Shared C++ header for M2DGR bench_bin format
│   ├── run_all.sh              # Master script: build + run all experiments
│   ├── run_exp1.sh             # Run experiment 1
│   ├── run_exp2.sh             # Run experiment 2
│   ├── run_exp3.sh             # Run experiment 3 (requires Docker)
│   ├── run_exp4.sh             # Run experiment 4
│   ├── run_exp5.sh             # Run experiment 5
│   └── plot_results.py         # Generate publication figures from result CSVs
├── results/                    # Output CSV files (auto-generated)
└── logs/                       # Build and experiment logs
```

## Prerequisites

- **C++ compiler**: GCC 12+ with C++20 support
- **CMake**: >= 3.14
- **Pre-built baselines** (already in `../baselines/`):
  - SQLite 3.51 (`libsqlite3.a`)
  - RocksDB (`librocksdb.a`)
  - PGM-Index (header-only)
- **ALEX** (header-only, in `../../workspace/ALEX/`)
- **LIPP** (header-only, in `../../workspace/lipp/`)
- **Berkeley DB** dev: `sudo apt install libdb5.3-dev`
- **Docker** (for Experiment 3 - InfluxDB)
- **Python 3** with `influxdb-client`, `matplotlib`, `numpy`
- **M2DGR dataset** (bench_bin format) at `./data/M2DGR_dataset/`

## Quick Start

```bash
# Build and run all experiments
cd quant/scripts
bash run_all.sh

# Or run individually:
bash run_exp5.sh   # Fastest - pure analysis, no external deps

# Generate figures from results
python3 plot_results.py ../results ../results/figures
```

## Experiment Details

### Experiment 1: B+ Tree Monotonic Insertion Space Waste

**Thesis**: Under strictly monotonically increasing timestamp insertion, traditional B+ trees suffer ~50% space waste due to the 50/50 split mechanism.

| Baseline | Source |
|---|---|
| SQLite (B-Tree) | `../baselines/sqlite-autoconf-3510200/` |
| Berkeley DB (B+ Tree) | System `libdb-5.3` |

**Metrics**: Space amplification ratio, page fill ratio, DB file size vs raw data size.

**Output**: `results/exp1_btree_fragmentation.csv`

### Experiment 2: LSM MemTable Memory vs Latency Tradeoff

**Thesis**: LSM-trees face a fundamental tradeoff—small MemTables cause frequent flushes with high P99 latency; large MemTables consume excessive edge-device memory.

| Config | write_buffer_size | max_write_buffer_number |
|---|---|---|
| tiny | 4 MB | 2 |
| small | 16 MB | 2 |
| medium | 64 MB | 2 |
| large | 128 MB | 2 |
| xlarge | 256 MB | 2 |
| medium_4buf | 64 MB | 4 |
| xlarge_4buf | 256 MB | 4 |

**Metrics**: P99/P999 tail latency, peak RSS delta, write amplification, throughput.

**Output**: `results/exp2_lsm_memtable.csv`

### Experiment 3: TSDB Edge Resource Overload

**Thesis**: Full-featured TSDBs (InfluxDB) consume excessive memory and CPU, making them unsuitable for resource-constrained edge platforms.

Deploys InfluxDB 2.7 in Docker with resource limits (512MB–4GB memory, 1–4 CPUs). Compared against a minimal append-only log baseline.

**Metrics**: Peak RSS, avg CPU%, write throughput, batch write latency.

**Output**: `results/exp3_tsdb_resource.csv`

### Experiment 4: Learned Index Memory Footprint Scaling

**Thesis**: In-memory learned indexes scale linearly (or worse) in memory with data size, making them infeasible for large-scale edge time-series.

| Index | Type | Memory Model |
|---|---|---|
| PGM-Index | Read-optimized, piecewise linear | Index + sorted key array |
| ALEX | Dynamic, adaptive | Internal tree + data nodes |
| LIPP | Dynamic, fine-grained nodes | All-in-tree nodes |

Tested at: 1M, 5M, 10M, 50M, 100M keys.

**Metrics**: Total memory (bytes), bytes per key, build time, lookup latency.

**Output**: `results/exp4_learned_index_memory.csv`

### Experiment 5: Periodicity & Jitter Analysis

**Thesis**: Robot sensor timestamps are highly periodic with minimal jitter. Second-order differences (Δ²t) are extremely concentrated (often >99% within ±10μs), proving that second-order difference compression and piecewise linear models are well-motivated.

**Metrics per topic**: Δt mean/median/stddev, Δ²t concentration ratios (% zero, ≤1μs, ≤10μs, ≤100μs, ≤1ms), unique Δ²t values, nominal vs actual frequency.

**Output**: `results/exp5_jitter_stats.csv`, `results/exp5_delta2_histogram.csv`

## CSV Field Reference

### exp1_btree_fragmentation.csv
| Field | Description |
|---|---|
| system | sqlite / berkeleydb |
| topic | Source topic binary file |
| num_keys | Total inserted keys |
| payload_size | Fixed payload bytes per record |
| raw_data_bytes | num_keys × (8 + payload_size) |
| db_file_bytes | Final on-disk database size |
| space_amplification | db_file_bytes / raw_data_bytes |
| elapsed_sec | Total insertion wall time |
| page_count | SQLite page count (empty for BDB) |
| page_size | SQLite page size (empty for BDB) |
| freelist_count | SQLite freelist pages (empty for BDB) |

### exp2_lsm_memtable.csv
| Field | Description |
|---|---|
| config_name | Configuration identifier |
| write_buffer_size_mb | MemTable size in MB |
| max_write_buffer_number | Max concurrent MemTables |
| num_keys | Total keys written |
| payload_size | Payload bytes per record |
| raw_data_bytes | Total raw data |
| total_elapsed_sec | Wall time |
| throughput_kops | Thousand ops per second |
| avg/p50/p95/p99/p999/max_latency_us | Latency percentiles (μs) |
| baseline_rss_bytes | RSS before experiment |
| peak_rss_bytes | Peak RSS during writes |
| delta_rss_bytes | Peak – baseline RSS |
| final_db_size_bytes | On-disk DB size |
| write_amplification | Total bytes written / raw data |

### exp5_jitter_stats.csv
| Field | Description |
|---|---|
| dataset | Source dataset name |
| topic | Topic name |
| num_timestamps | Message count |
| delta1_mean/median/stddev/min/max_ns | First-order diff stats (ns) |
| nominal_freq_hz | 1e9 / median(Δt) |
| actual_freq_hz | Measured frequency |
| delta2_mean/median/stddev/min/max_ns | Second-order diff stats (ns) |
| pct_delta2_zero | % of Δ²t == 0 |
| pct_delta2_1us/10us/100us/1ms | % of |Δ²t| within threshold |
| unique_delta1/delta2_values | Cardinality of unique diffs |

## Data Flow

```
M2DGR .bag files
    ↓ (convert_bag.py, already done)
bench_bin/ directories (per-topic .bin files)
    ↓ (bench_bin_reader.hpp)
Experiment binaries read timestamps + payloads
    ↓
results/*.csv (structured experiment data)
    ↓ (plot_results.py)
results/figures/*.pdf (publication figures)
```
