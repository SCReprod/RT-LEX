#!/bin/bash
# run_exp2.sh - Run Experiment 2: LSM MemTable Tradeoff Test
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QUANT_DIR="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="${QUANT_DIR}/build"
RESULTS_DIR="${QUANT_DIR}/results"
DATA_ROOT="${DATASET_DIR:-./data/M2DGR_dataset}"

DATASETS=(
    "${DATA_ROOT}/gate_01_bench_bin"
    "${DATA_ROOT}/hall_01_bench_bin"
    "${DATA_ROOT}/Circle_01_bench_bin"
    "${DATA_ROOT}/door_01_bench_bin"
    "${DATA_ROOT}/lift_01_bench_bin"
    "${DATA_ROOT}/room_01_bench_bin"
    "${DATA_ROOT}/room_dark_01_bench_bin"
    "${DATA_ROOT}/walk_01_bench_bin"
)

OUTPUT_CSV="${RESULTS_DIR}/exp2_lsm_memtable.csv"

echo "================================================"
echo " Experiment 2: LSM MemTable Memory vs Latency"
echo "               Tradeoff Test"
echo "================================================"
echo ""
echo "Datasets: ${#DATASETS[@]} bench_bin directories"
echo "Output:   ${OUTPUT_CSV}"
echo ""

mkdir -p "${RESULTS_DIR}"

if [ ! -f "${BUILD_DIR}/exp2_lsm_memtable" ]; then
    echo "ERROR: exp2_lsm_memtable not built. Run: cd ${BUILD_DIR} && cmake .. && make exp2_lsm_memtable"
    exit 1
fi

"${BUILD_DIR}/exp2_lsm_memtable" "${OUTPUT_CSV}" "${DATASETS[@]}"

echo ""
echo "Done. Results in: ${OUTPUT_CSV}"
