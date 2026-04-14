#!/bin/bash
# run_exp5.sh - Run Experiment 5: Periodicity & Jitter Analysis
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

OUTPUT_CSV="${RESULTS_DIR}/exp5_jitter_stats.csv"
HIST_CSV="${RESULTS_DIR}/exp5_delta2_histogram.csv"
SEG_CSV="${RESULTS_DIR}/exp5_segment_count.csv"

echo "================================================"
echo " Experiment 5: Periodicity & Jitter Analysis"
echo "               + Segment Count Analysis"
echo "================================================"
echo ""
echo "Datasets: ${#DATASETS[@]} bench_bin directories"
echo "Output:   ${OUTPUT_CSV}"
echo "Hist:     ${HIST_CSV}"
echo "SegCount: ${SEG_CSV}"
echo ""

mkdir -p "${RESULTS_DIR}"

if [ ! -f "${BUILD_DIR}/exp5_jitter" ]; then
    echo "ERROR: exp5_jitter not built. Run: cd ${BUILD_DIR} && cmake .. && make exp5_jitter"
    exit 1
fi

"${BUILD_DIR}/exp5_jitter" "${OUTPUT_CSV}" "${HIST_CSV}" "${DATASETS[@]}"

echo ""
echo "=== Running Segment Count Analysis ==="

if [ -f "${BUILD_DIR}/exp5_segment_count" ]; then
    "${BUILD_DIR}/exp5_segment_count" "${SEG_CSV}" "${DATASETS[@]}"
    echo "Segment count results: ${SEG_CSV}"
else
    echo "WARNING: exp5_segment_count not built. Skipping segment count."
    echo "  Build with: cd ${BUILD_DIR} && cmake .. && make exp5_segment_count"
fi

echo ""
echo "Done. Results in: ${RESULTS_DIR}/"
