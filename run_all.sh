#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_all.sh — Master evaluation script for RT-LEX AE Artifact.
#
# Runs micro, VIO, multi-SLAM, and AB3DMOT benchmarks sequentially with edge
# resource simulation (8 CPU cores, 16GB RAM).
#
# Usage:  bash run_all.sh [--skip-micro] [--skip-vio] [--skip-multislam] [--skip-ab3dmot]
# ---------------------------------------------------------------------------
set -uo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUTPUT_DIR="${ROOT_DIR}/output"

# Configurable paths via environment variables
export DATASET_DIR="${DATASET_DIR:-./data}"
export TEMP_DIR="${TEMP_DIR:-/tmp/rtlex_ae_temp}"

SKIP_MICRO=false
SKIP_VIO=false
SKIP_MULTISLAM=false
SKIP_AB3DMOT=false

for arg in "$@"; do
    case "$arg" in
        --skip-micro)     SKIP_MICRO=true ;;
        --skip-vio)       SKIP_VIO=true ;;
        --skip-multislam) SKIP_MULTISLAM=true ;;
        --skip-ab3dmot)   SKIP_AB3DMOT=true ;;
    esac
done

echo "============================================================"
echo " RT-LEX AE Artifact — Full Benchmark Suite"
echo " Output:      ${OUTPUT_DIR}"
echo " Dataset:     ${DATASET_DIR}"
echo " Temp:        ${TEMP_DIR}"
echo "============================================================"

mkdir -p "${OUTPUT_DIR}"

# === 1. Micro Benchmark ===
if [[ "${SKIP_MICRO}" == false ]]; then
    echo ""
    echo "########################################################"
    echo "# [1/4] MICRO BENCHMARK"
    echo "########################################################"
    cd "${ROOT_DIR}/micro"
    bash run_eval.sh
    echo "[1/4] Micro benchmark done."
else
    echo "[1/4] Micro benchmark SKIPPED."
fi

# === 2. VIO Benchmark ===
if [[ "${SKIP_VIO}" == false ]]; then
    echo ""
    echo "########################################################"
    echo "# [2/4] VIO BENCHMARK"
    echo "########################################################"
    cd "${ROOT_DIR}/vio"
    bash run_eval.sh
    echo "[2/4] VIO benchmark done."
else
    echo "[2/4] VIO benchmark SKIPPED."
fi

# === 3. Multi-SLAM Benchmark ===
if [[ "${SKIP_MULTISLAM}" == false ]]; then
    echo ""
    echo "########################################################"
    echo "# [3/4] MULTI-SLAM BENCHMARK"
    echo "########################################################"
    cd "${ROOT_DIR}/multi-slam"
    bash run_eval.sh --skip-quality
    echo "[3/4] Multi-SLAM benchmark done."
else
    echo "[3/4] Multi-SLAM benchmark SKIPPED."
fi

# === 4. AB3DMOT Benchmark ===
if [[ "${SKIP_AB3DMOT}" == false ]]; then
    echo ""
    echo "########################################################"
    echo "# [4/4] AB3DMOT STRESS BENCHMARK"
    echo "########################################################"
    cd "${ROOT_DIR}/ab3dmot"
    bash scripts/run_stress.sh
    echo "[4/4] AB3DMOT benchmark done."
else
    echo "[4/4] AB3DMOT benchmark SKIPPED."
fi

echo ""
echo "============================================================"
echo " ALL BENCHMARKS COMPLETE"
echo "============================================================"
echo " Output CSVs:"
find "${OUTPUT_DIR}" -name '*.csv' -type f 2>/dev/null | sort
echo ""
echo " Temp files: ${TEMP_DIR}"
echo "   $(du -sh "${TEMP_DIR}" 2>/dev/null | cut -f1) used"
