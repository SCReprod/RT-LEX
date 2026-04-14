#!/bin/bash
set -e

# Run remaining baselines (memory, mcap, rosbag, sqlite) on stress dataset
# Appends to existing ab3dmot_stress_results.csv

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" >/dev/null 2>&1 && pwd )"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../" && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"
STRESS_LABEL_DIR="${PROJECT_ROOT}/data/stress_labels"
OUTPUT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)/output/ab3dmot"
DBPATH_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/ab3dmot_stress"
MASTER_CSV="${OUTPUT_ROOT}/ab3dmot_stress_results.csv"

STRESS_SEQ="0001_stress"

# Fast first, slow last
ENGINES=(memory mcap rosbag sqlite)
THREAD_COUNTS=(1 4 8 16)

HISTORY_FRAMES=30
HZ=10.0
NCORES=8
TIMEOUT_SEC=1800

EDGE_PREFIX=""
if command -v taskset &>/dev/null; then
    CORE_LIST="0-$((NCORES - 1))"
    EDGE_PREFIX="taskset -c ${CORE_LIST}"
fi

# Ensure build is up to date
cd "${BUILD_DIR}"
make -j$(nproc) 2>&1 | tail -3

TOTAL_RUNS=$(( ${#ENGINES[@]} * ${#THREAD_COUNTS[@]} ))
RUN_IDX=0

echo "=========================================================="
echo " Extra Stress: ${ENGINES[*]}"
echo " Threads: ${THREAD_COUNTS[*]}"
echo " Timeout: ${TIMEOUT_SEC}s per run"
echo "=========================================================="

for ENGINE in "${ENGINES[@]}"; do
  for NTHREADS in "${THREAD_COUNTS[@]}"; do
    RUN_IDX=$((RUN_IDX + 1))

    if [ "${NTHREADS}" -eq 1 ]; then
        EXEC_MODE="serial"
    else
        EXEC_MODE="concurrent"
    fi

    echo -ne "[${RUN_IDX}/${TOTAL_RUNS}] ${ENGINE} t=${NTHREADS} ... "

    RUN_OUTPUT="${OUTPUT_ROOT}/stress_${ENGINE}_t${NTHREADS}"
    DBPATH="${DBPATH_ROOT}/${ENGINE}_t${NTHREADS}"
    LOG_FILE="${OUTPUT_ROOT}/stress_${ENGINE}_t${NTHREADS}.log"
    TIME_LOG="${OUTPUT_ROOT}/stress_${ENGINE}_t${NTHREADS}_time.log"

    rm -rf "${DBPATH}" "${RUN_OUTPUT}"
    mkdir -p "${RUN_OUTPUT}" "${DBPATH}"

    CMD="${BUILD_DIR}/ab3dmot_bench \
        --labels ${STRESS_LABEL_DIR} \
        --sequence ${STRESS_SEQ} \
        --dbpath ${DBPATH} \
        --output ${RUN_OUTPUT} \
        --backend ${ENGINE} \
        --mode ${EXEC_MODE} \
        --read_threads ${NTHREADS} \
        --history_frames ${HISTORY_FRAMES} \
        --hz ${HZ}"

    timeout ${TIMEOUT_SEC} /usr/bin/time -v ${EDGE_PREFIX} ${CMD} > "${LOG_FILE}" 2> "${TIME_LOG}" || true

    rm -rf "${DBPATH}"

    PER_RUN_CSV="${RUN_OUTPUT}/ab3dmot_summary.csv"
    if [ -f "${PER_RUN_CSV}" ]; then
        tail -n +2 "${PER_RUN_CSV}" >> "${MASTER_CSV}"
        STATUS_VAL=$(awk -F',' 'NR==2{print $NF}' "${PER_RUN_CSV}")
        echo "${STATUS_VAL}"
    else
        E2E=$(grep -oP 'End-to-End \(s\)\s*:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "0")
        STATUS=$(grep -oP 'Status\s*:\s*\K\S+' "${LOG_FILE}" 2>/dev/null || echo "Timeout")
        PEAK_KB=$(grep "Maximum resident set size" "${TIME_LOG}" 2>/dev/null | awk '{print $6}')
        PEAK_MB="0"
        if [ -n "${PEAK_KB}" ]; then
            PEAK_MB=$(echo "scale=2; ${PEAK_KB} / 1024" | bc)
        fi
        echo "${ENGINE},${STRESS_SEQ},${NTHREADS},${EXEC_MODE},${E2E},0,0,0,0,0,0,${PEAK_MB},0,0,0,0,${STATUS}" >> "${MASTER_CSV}"
        echo "${STATUS} (from log)"
    fi

    rm -rf "${RUN_OUTPUT}"
  done
done

echo ""
echo "=========================================================="
echo " Extra Stress Complete!"
echo "=========================================================="
echo ""
echo "--- All results ---"
column -t -s ',' "${MASTER_CSV}"
