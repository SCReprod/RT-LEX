# RT-LEX Algorithmic Benchmark

End-to-end benchmark framework that evaluates RT-LEX's Delta-2 compressed
sliding-window index through real SLAM/VIO algorithm integrations.

## Architecture

```
benchmark/
├── src/
│   ├── core/                        # Framework layer (algorithm-agnostic)
│   │   ├── algorithm_runner.hpp     # Abstract base class for all runners
│   │   ├── types.hpp                # SensorMessage, Config, AlgorithmMetrics
│   │   ├── metric_logger.hpp/.cpp   # Thread-safe, unified metric collector
│   │   ├── data_bridge.hpp          # RT-LEX write / range-query wrapper
│   │   ├── euroc_reader.hpp         # Reads converted EuRoC binary dataset
│   │   └── ros_deserialize.hpp      # Parse raw ROS1 IMU/Image messages
│   ├── runners/                     # Concrete algorithm plugins
│   │   ├── openvins_runner.hpp      # OpenVINS VIO integration
│   │   └── rtlex_propagator.hpp     # Custom Propagator that queries RT-LEX
│   ├── patches/
│   │   └── propagator_virtual.patch # Makes Propagator::propagate_and_clone virtual
│   └── main.cpp                     # CLI entry point
├── scripts/
│   ├── convert_bag_hdr.py           # Convert ROS1 bag using header timestamps
│   ├── setup_deps.sh               # Install Eigen3, OpenCV, Ceres; apply patch
│   └── run_eval.sh                 # Full pipeline: extract → convert → build → run → ATE
├── data/                            # Converted binary datasets
├── output/                          # Benchmark results (trajectory, CSVs)
└── CMakeLists.txt
```

## Adding a New Algorithm

1. Create `src/runners/my_algorithm_runner.hpp` inheriting from `AlgorithmRunner`.
2. Implement `initialize()`, `process_sensor_data()`, `trigger_history_query()`,
   `export_metrics()`, and `shutdown()`.
3. Use `DataBridge` for all RT-LEX interactions and `MetricLogger` for recording
   latency samples.
4. Register the runner in `main.cpp`.

## Quick Start

```bash
# 1) Install dependencies and apply OpenVINS patch
bash scripts/setup_deps.sh

# 2) Build (requires conda environment with gcc/g++ 14+)
mkdir -p build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$CONDA_PREFIX" \
    -DCMAKE_C_COMPILER="$CONDA_PREFIX/bin/gcc" \
    -DCMAKE_CXX_COMPILER="$CONDA_PREFIX/bin/g++"
make -j$(nproc)

# 3) Convert EuRoC bag to binary (using header timestamps)
python3 scripts/convert_bag_hdr.py \
    --bag /path/to/MH_01_easy.bag \
    --output data/MH_01_easy_hdr \
    --topics /imu0 /cam0/image_raw /cam1/image_raw

# 4) Run benchmark (RT-LEX intercept mode)
export LD_LIBRARY_PATH=$CONDA_PREFIX/lib:$LD_LIBRARY_PATH
./build/algo_benchmark \
    --dataset data/MH_01_easy_hdr \
    --ovconfig ../open_vins-master/config/euroc_mav/estimator_config.yaml \
    --dbpath /tmp/rtlex_bench_db \
    --output output

# 5) Run baseline (no RT-LEX intercept)
./build/algo_benchmark \
    --dataset data/MH_01_easy_hdr \
    --ovconfig ../open_vins-master/config/euroc_mav/estimator_config.yaml \
    --dbpath /tmp/rtlex_bench_db \
    --output output \
    --no-intercept

# Or run full evaluation pipeline:
bash scripts/run_eval.sh
```

## Metrics Collected

| Category | Metric           | Source                   |
|----------|------------------|--------------------------|
| System   | Peak RAM (MB)    | `/proc/self/statm`      |
| System   | Query Latency    | `ScopedTimer` per query  |
| App      | ATE RMSE (m)     | `evo_ape` post-analysis  |
| App      | Frame Drops      | `MetricLogger::log_frame`|

## Key Design Decision: RT-LEX State Rollback Interception

OpenVINS stores IMU history in an in-memory `std::vector` inside
`Propagator`. When a camera frame arrives, `propagate_and_clone()` calls
`select_imu_readings()` to extract the relevant IMU window.

We **override** this by:
1. Making `propagate_and_clone()` virtual (minimal patch to OpenVINS).
2. `RtlexPropagator` inherits from `Propagator` and overrides
   `propagate_and_clone()` to fetch IMU history from RT-LEX via
   `DataBridge::range_query()`.
3. Each query is timed with `MetricLogger::ScopedTimer` to measure the
   **rollback query latency**.
