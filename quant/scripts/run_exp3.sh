#!/bin/bash
# run_exp3.sh - Run Experiment 3: TSDB Edge Memory Overhead
# Tests InfluxDB 2.7, TDengine 3.x, and raw file (pwrite) baseline
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QUANT_DIR="$(dirname "$SCRIPT_DIR")"
RESULTS_DIR="${QUANT_DIR}/results"
DATA_ROOT="${DATASET_DIR:-./data/M2DGR_dataset}"

DATASETS=(
    "${DATA_ROOT}/gate_01_bench_bin"
    "${DATA_ROOT}/hall_01_bench_bin"
    "${DATA_ROOT}/Circle_01_bench_bin"
    "${DATA_ROOT}/door_01_bench_bin"
)

OUTPUT_CSV="${RESULTS_DIR}/exp3_tsdb_resource.csv"

echo "================================================"
echo " Experiment 3: TSDB Edge Memory Overhead"
echo "   InfluxDB 2.7 + TDengine 3.x + Raw File"
echo "================================================"
echo ""
echo "Datasets: ${#DATASETS[@]} bench_bin directories"
echo "Output:   ${OUTPUT_CSV}"
echo ""

mkdir -p "${RESULTS_DIR}"

python3 "${QUANT_DIR}/experiments/exp3_tsdb_resource/exp3_tsdb_resource.py" \
    --data-dirs "${DATASETS[@]}" \
    --output-csv "${OUTPUT_CSV}"

echo ""
echo "Done. Results in: ${OUTPUT_CSV}"
