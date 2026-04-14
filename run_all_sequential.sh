#!/usr/bin/env bash
# Master script: run all benchmarks sequentially to avoid resource contention.
set -uo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export DATASET_DIR="${DATASET_DIR:-./data}"
export TEMP_DIR="${TEMP_DIR:-/tmp/rtlex_ae_temp}"
LOG_DIR="${TEMP_DIR}"

echo "=========================================="
echo " Sequential Benchmark Execution"
echo " Start: $(date)"
echo "=========================================="

mkdir -p "${LOG_DIR}"

# --- 1. Micro ---
echo ""
echo "[1/4] Running Micro benchmark..."
cd "${ROOT_DIR}/micro"
bash run_eval.sh 2>&1 | tee "${LOG_DIR}/micro_eval_full.log"
echo "[1/4] Micro benchmark completed at $(date)"

# --- 2. VIO ---
echo ""
echo "[2/4] Running VIO benchmark..."
cd "${ROOT_DIR}/vio"
bash run_eval.sh 2>&1 | tee "${LOG_DIR}/vio_eval_full.log"
echo "[2/4] VIO benchmark completed at $(date)"

# --- 3. Multi-SLAM ---
echo ""
echo "[3/4] Running Multi-SLAM benchmark..."
cd "${ROOT_DIR}/multi-slam"
bash run_eval.sh --skip-convert --skip-quality 2>&1 | tee "${LOG_DIR}/multi-slam_eval_full.log"
echo "[3/4] Multi-SLAM benchmark completed at $(date)"

# --- 4. AB3DMOT ---
echo ""
echo "[4/4] Running AB3DMOT benchmark..."
cd "${ROOT_DIR}/ab3dmot"
bash scripts/run_stress.sh 2>&1 | tee "${LOG_DIR}/ab3dmot_eval_full.log"
echo "[4/4] AB3DMOT benchmark completed at $(date)"

echo ""
echo "=========================================="
echo " All benchmarks completed at $(date)"
echo "=========================================="

# Summary of output files
echo ""
echo "Output files:"
find "${ROOT_DIR}/output" -name '*.csv' -type f | sort
