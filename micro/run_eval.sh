#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_eval.sh — Micro benchmark evaluation with edge resource simulation.
#
# Runs all engines (except sqlite) across M2DGR datasets, enforcing
# 8-core / 16GB RAM constraints via systemd-run cgroup v2.
#
# Usage:  bash run_eval.sh
# ---------------------------------------------------------------------------
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"
BINARY="${BUILD_DIR}/rtlex_bench"

# === Paths ===
DATASET_ROOT="${DATASET_DIR:-./data}/M2DGR_dataset"
TEMP_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/micro"
OUTPUT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)/output/micro"
TIMESTAMP=$(date +%Y%m%d_%H%M%S)
RESULT_CSV="${OUTPUT_ROOT}/micro_${TIMESTAMP}.csv"

# === Engines (no sqlite — too slow for micro) ===
ENGINES=("rtlex" "rocksdb" "mcap" "rosbag" "rosfs")

# === Edge Device Simulation (8 cores, 16GB RAM) ===
EDGE_PREFIX=""
detect_resource_limiter() {
    # Hybrid: taskset for CPU pinning + systemd-run for memory limit
    # (cpuset controller not delegated to user sessions on this system)
    if systemd-run --user --scope -p MemoryMax=16G taskset -c 0-7 true 2>/dev/null; then
        EDGE_PREFIX="systemd-run --user --scope -p MemoryMax=16G taskset -c 0-7"
        echo "[Resource] Using systemd-run --user (MemoryMax=16G) + taskset -c 0-7"
        return
    fi
    # Fallback 1: sudo systemd-run
    if sudo systemd-run --scope -p AllowedCPUs=0-7 -p MemoryMax=16G true 2>/dev/null; then
        EDGE_PREFIX="sudo systemd-run --scope -p AllowedCPUs=0-7 -p MemoryMax=16G"
        echo "[Resource] Using sudo systemd-run --scope"
        return
    fi
    # Fallback 2: cgcreate + cgexec
    if command -v cgexec >/dev/null 2>&1; then
        sudo cgcreate -g cpuset,memory:edge_sim 2>/dev/null || true
        echo "0-7" | sudo tee /sys/fs/cgroup/edge_sim/cpuset.cpus >/dev/null 2>/dev/null || true
        echo "17179869184" | sudo tee /sys/fs/cgroup/edge_sim/memory.max >/dev/null 2>/dev/null || true
        if sudo cgexec -g cpuset,memory:edge_sim true 2>/dev/null; then
            EDGE_PREFIX="sudo cgexec -g cpuset,memory:edge_sim"
            echo "[Resource] Using cgexec"
            return
        fi
    fi
    # Fallback 3: taskset only
    EDGE_PREFIX="taskset -c 0-7"
    echo "[Resource] Using taskset -c 0-7 only (no memory limit)"
}

detect_resource_limiter

# === Build ===
echo "[Build] Compiling micro benchmark..."
mkdir -p "${BUILD_DIR}"
cd "${BUILD_DIR}"
cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null 2>&1
make -j$(nproc) > /dev/null 2>&1
cd "${SCRIPT_DIR}"

if [[ ! -x "${BINARY}" ]]; then
    echo "[!] Build failed: ${BINARY} not found."
    exit 1
fi

mkdir -p "${OUTPUT_ROOT}" "${TEMP_ROOT}"

# === Initialize result CSV ===
HEADER_WRITTEN=false

echo "==========================================================="
echo " Micro Benchmark — Edge Simulation (8 CPU, 16GB RAM)"
echo " Engines: ${ENGINES[*]}"
echo " Output:  ${RESULT_CSV}"
echo "==========================================================="

for ENGINE in "${ENGINES[@]}"; do
    echo ""
    echo "### Engine: ${ENGINE} ###"
    for DATASET_PATH in "${DATASET_ROOT}"/*_bench_bin; do
        [[ ! -d "${DATASET_PATH}" ]] && continue
        DATASET_NAME=$(basename "${DATASET_PATH}")
        DATASET_SHORT="${DATASET_NAME%%_bench_bin}"

        # Find topic metadata
        TOPIC_META="${SCRIPT_DIR}/data/topic_meta/${DATASET_SHORT}_stats.csv"
        if [[ ! -f "${TOPIC_META}" ]]; then
            echo "  [skip] No metadata for ${DATASET_SHORT}"
            continue
        fi

        echo "  -> ${DATASET_SHORT} ..."
        RUN_TEMP="${TEMP_ROOT}/${ENGINE}_${DATASET_SHORT}_${TIMESTAMP}"
        mkdir -p "${RUN_TEMP}"

        # Run the full permutation benchmark under resource limits
        # The run_benchmark.sh orchestrates write/read/mixed phases
        ${EDGE_PREFIX} bash "${SCRIPT_DIR}/run_benchmark.sh" \
            --engine "${ENGINE}" \
            --dataset "${DATASET_PATH}" \
            --output "${RUN_TEMP}" \
            --name "${DATASET_SHORT}" \
            --meta "${TOPIC_META}" \
            2>&1 | tee "${TEMP_ROOT}/${ENGINE}_${DATASET_SHORT}.log" || true

        # Collect result CSVs from the run_benchmark output
        for CSV in "${SCRIPT_DIR}/output/results/${ENGINE}_${DATASET_SHORT}_"*.csv; do
            [[ ! -f "${CSV}" ]] && continue
            if [[ "${HEADER_WRITTEN}" == false ]]; then
                cp "${CSV}" "${RESULT_CSV}"
                HEADER_WRITTEN=true
            else
                tail -n +2 "${CSV}" >> "${RESULT_CSV}"
            fi
        done

        # Clean temp DB files (stay off pmem)
        rm -rf "${RUN_TEMP}"
    done
done

echo ""
echo "==========================================================="
echo " Micro Benchmark Complete"
echo " Results: ${RESULT_CSV}"
echo "==========================================================="
if [[ -f "${RESULT_CSV}" ]]; then
    echo ""
    head -5 "${RESULT_CSV}" | column -t -s','
    echo "  ... ($(wc -l < "${RESULT_CSV}") total lines)"
fi
