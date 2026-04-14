#!/bin/bash
# run_all.sh - Build and run all quantitative motivation experiments
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
QUANT_DIR="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="${QUANT_DIR}/build"
LOG_DIR="${QUANT_DIR}/logs"

mkdir -p "${BUILD_DIR}" "${LOG_DIR}"

echo "========================================"
echo " Quantitative Motivation Experiments"
echo " RT-LEX Evaluation Suite"
echo "========================================"
echo ""

# ---- Build Phase ----
echo "[1/6] Building C++ experiments..."
cd "${BUILD_DIR}"
cmake .. -DCMAKE_BUILD_TYPE=Release 2>&1 | tee "${LOG_DIR}/cmake.log"
make -j$(nproc) 2>&1 | tee "${LOG_DIR}/build.log"
echo "Build complete."
echo ""

# ---- Experiment 1 ----
echo "[2/6] Running Experiment 1: B+ Tree Fragmentation..."
bash "${SCRIPT_DIR}/run_exp1.sh" 2>&1 | tee "${LOG_DIR}/exp1.log"
echo ""

# ---- Experiment 2 ----
echo "[3/6] Running Experiment 2: LSM MemTable Tradeoff..."
bash "${SCRIPT_DIR}/run_exp2.sh" 2>&1 | tee "${LOG_DIR}/exp2.log"
echo ""

# ---- Experiment 3 ----
echo "[4/6] Running Experiment 3: TSDB Resource Profiling..."
bash "${SCRIPT_DIR}/run_exp3.sh" 2>&1 | tee "${LOG_DIR}/exp3.log"
echo ""

# ---- Experiment 4 ----
echo "[5/6] Running Experiment 4: Learned Index Memory Scaling..."
bash "${SCRIPT_DIR}/run_exp4.sh" 2>&1 | tee "${LOG_DIR}/exp4.log"
echo ""

# ---- Experiment 5 ----
echo "[6/6] Running Experiment 5: Periodicity & Jitter Analysis..."
bash "${SCRIPT_DIR}/run_exp5.sh" 2>&1 | tee "${LOG_DIR}/exp5.log"
echo ""

echo "========================================"
echo " All experiments complete!"
echo " Results: ${QUANT_DIR}/results/"
echo " Logs:    ${LOG_DIR}/"
echo "========================================"
