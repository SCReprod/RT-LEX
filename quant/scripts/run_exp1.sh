#!/bin/bash
# run_exp1.sh - Run Experiment 1: B+ Tree Fragmentation Test
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QUANT_DIR="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="${QUANT_DIR}/build"
RESULTS_DIR="${QUANT_DIR}/results"
DATA_ROOT="${DATASET_DIR:-./data/M2DGR_dataset}"

# All available bench_bin datasets for concatenation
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

OUTPUT_CSV="${RESULTS_DIR}/exp1_btree_fragmentation.csv"

echo "================================================"
echo " Experiment 1: B+ Tree Monotonic Insertion Space"
echo "               Amplification Test"
echo "================================================"
echo ""
echo "Datasets: ${#DATASETS[@]} bench_bin directories"
echo "Output:   ${OUTPUT_CSV}"
echo ""

mkdir -p "${RESULTS_DIR}"

if [ ! -f "${BUILD_DIR}/exp1_btree_frag" ]; then
    echo "ERROR: exp1_btree_frag not built. Run: cd ${BUILD_DIR} && cmake .. && make exp1_btree_frag"
    exit 1
fi

"${BUILD_DIR}/exp1_btree_frag" "${OUTPUT_CSV}" "${DATASETS[@]}"

echo ""
echo "Done. Results in: ${OUTPUT_CSV}"
