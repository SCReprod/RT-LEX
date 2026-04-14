# RT-LEX Artifact Evaluation (SC'26)

This repository provides a fully self-contained artifact for evaluating RT-LEX, a real-time learned index for extreme-scale robotic time series data. It includes all source code, benchmarks, baseline engines, and scripts to reproduce the results in the SC'26 paper.

---

## Directory Structure

```
RT-LEX_AE_Artifact/
├── run_all.sh                # Master script: runs all 4 benchmarks
├── run_all_sequential.sh     # Sequential run with tee logging
├── src/                      # RT-LEX core library (C++17, AVX2)
├── baselines/                # Baseline storage engines (RocksDB, MCAP, rosbag, rosfs, SQLite)
├── applications/             # Application-specific code (OpenVINS, KITTI labels)
├── micro/                    # Micro benchmark (M2DGR dataset)
├── vio/                      # VIO benchmark (EuRoC/OpenVINS)
├── multi-slam/               # Multi-SLAM benchmark (S3E dataset)
├── ab3dmot/                  # AB3DMOT benchmark (KITTI 3D MOT)
└── output/                   # Output CSVs and analysis scripts
```

---

## Quick Start

### 1. Prerequisites
- Linux (x86_64, AVX2)
- CMake ≥ 3.14, GCC ≥ 10
- Python 3.8+, pandas, numpy, matplotlib
- Datasets (see below)

### 2. Dataset Setup
Set the following environment variables to point to your dataset locations:

```
export DATASET_DIR=./data      # Root containing M2DGR_dataset/, euroc_dataset/, s3e_dataset/
export TEMP_DIR=./tmp/rtlex_ae_temp  # Fast scratch space for temp DBs
```
If unset, defaults are `./data` and `/tmp/rtlex_ae_temp`.

### 3. Build All

```
cd RT-LEX_AE_Artifact
bash run_all.sh --skip-micro --skip-vio --skip-multislam --skip-ab3dmot  # Remove --skip-* to run all
```

Or build individual benchmarks:

```
cd micro && bash run_eval.sh
cd vio && bash run_eval.sh
cd multi-slam && bash run_eval.sh
cd ab3dmot && bash scripts/run_eval.sh
```

### 4. Run All Benchmarks

```
bash run_all.sh
```

Results will appear in `output/` as CSV files.

---

## Benchmarks

### Micro Benchmark (micro/)
- Engines: rtlex, rocksdb, mcap, rosbag, rosfs
- Dataset: M2DGR (DATASET_DIR/M2DGR_dataset)
- Output: output/micro/micro_*.csv
- Resource: 8 cores, 16GB RAM (systemd-run/taskset)

### VIO Benchmark (vio/)
- Engines: baseline, rtlex, rocksdb, mcap, rosbag, rosfs, sqlite
- Dataset: EuRoC (DATASET_DIR/euroc_dataset/machine_hall)
- Output: output/vio/vio_*.csv
- Resource: Serial (8 cores), Concurrent (4 cores)

### Multi-SLAM Benchmark (multi-slam/)
- Engines: memory, rtlex, rocksdb, mcap, rosbag, rosfs, sqlite
- Dataset: S3E (DATASET_DIR/s3e_dataset/S3Ev2)
- Output: output/multi-slam/multi-slam_*.csv
- Resource: 8 cores, 16GB RAM

### AB3DMOT Benchmark (ab3dmot/)
- Engines: memory, rtlex, rocksdb, mcap, rosbag, rosfs, sqlite
- Dataset: KITTI (applications/AB3DMOT/KITTI/label)
- Output: output/ab3dmot/ab3dmot_benchmark_results.csv, ab3dmot_stress_results.csv
- Resource: 8 cores, 16GB RAM

---

## Output Analysis

All output CSVs are in `output/`. Python scripts for analysis and plotting:

- `output/micro_stats.py`, `output/micro_plot.py`
- `output/VIO_stats.py`, `output/VIO_plot.py`
- `output/SLAM_stats.py`, `output/SLAM_plot.py`
- `output/AB3DMOT_stats.py`, `output/AB3DMOT_plot.py`
- `output/memory_plot.py`

Run with:

```
python3 output/micro_stats.py output/micro/micro_*.csv
python3 output/VIO_stats.py output/vio/vio_*.csv
...
```

---

## Build Dependencies
- Eigen3, OpenCV 4, Boost, Ceres, yaml-cpp, snappy, lz4, zstd, bz2, zlib
- All baselines are included (pre-built or source)
- OpenVINS (applications/open_vins/) is GPLv3
- MCAP is MIT, RocksDB is Apache 2.0/GPLv2 dual, others see respective LICENSE

---

## License
- RT-LEX core: see src/README.md
- OpenVINS: GPLv3
- MCAP: MIT
- RocksDB: Apache 2.0/GPLv2
- See each subdirectory for details

---

## Contact
For questions, please contact the artifact authors.
