#!/bin/bash
set -e

# ===========================================================================
# AB3DMOT Stress Test — Long-duration benchmark via stitched KITTI data
#
# Loops KITTI sequence 0001 x100 → ~44,700 frames.
# Tests only: rtlex, rocksdb, rosfs (skip slow baselines).
# ===========================================================================

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" >/dev/null 2>&1 && pwd )"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../" && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"
LABEL_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)/applications/AB3DMOT/KITTI/label"
STRESS_LABEL_DIR="${PROJECT_ROOT}/data/stress_labels"
OUTPUT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)/output/ab3dmot"
DBPATH_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/ab3dmot_stress"
MASTER_CSV="${OUTPUT_ROOT}/ab3dmot_stress_results.csv"

# Stress configuration
SOURCE_SEQ="0001"
STRESS_SEQ="0001_stress"
NUM_LOOPS=100

# Engines: all 7 backends
ENGINES=(rtlex rocksdb rosfs memory mcap rosbag sqlite)

# Concurrency levels
THREAD_COUNTS=(1 4 8 16)

HISTORY_FRAMES=30
HZ=10.0
NCORES=8

# Timeout: 60 minutes per run (long sequences need more time)
TIMEOUT_SEC=3600

mkdir -p "${OUTPUT_ROOT}" "${BUILD_DIR}" "${STRESS_LABEL_DIR}"

# ---- CPU pinning ----
EDGE_PREFIX=""
if command -v taskset &>/dev/null; then
    CORE_LIST="0-$((NCORES - 1))"
    EDGE_PREFIX="taskset -c ${CORE_LIST}"
fi

# ---- Step 1: Generate stitched dataset ----
echo "=========================================================="
echo " Step 1: Generating stress dataset (${SOURCE_SEQ} x ${NUM_LOOPS})"
echo "=========================================================="
STRESS_LABEL="${STRESS_LABEL_DIR}/${STRESS_SEQ}.txt"
if [ -f "${STRESS_LABEL}" ]; then
    echo "[*] Stress label already exists, skipping generation"
    echo "    $(wc -l < "${STRESS_LABEL}") lines"
else
    python3 "${SCRIPT_DIR}/stitch_kitti.py" \
        "${LABEL_DIR}/${SOURCE_SEQ}.txt" \
        "${STRESS_LABEL}" \
        "${NUM_LOOPS}"
fi

# ---- Step 2: Build ----
echo ""
echo "=========================================================="
echo " Step 2: Building AB3DMOT Benchmark"
echo "=========================================================="
cd "${BUILD_DIR}"
cmake .. -DCMAKE_BUILD_TYPE=Release 2>&1 | tail -3
make -j$(nproc) 2>&1 | tail -3

if [ ! -f "${BUILD_DIR}/ab3dmot_bench" ]; then
    echo "[!] Build failed"
    exit 1
fi
echo "[OK] Build successful"

# ---- Step 3: Run stress benchmark ----
echo ""
echo "=========================================================="
echo " Step 3: Running Stress Benchmark"
echo " Engines: ${ENGINES[*]}"
echo " Threads: ${THREAD_COUNTS[*]}"
echo " Sequence: ${STRESS_SEQ} (${NUM_LOOPS}x looped)"
echo " Timeout: ${TIMEOUT_SEC}s per run"
echo "=========================================================="

# Initialize CSV
echo "Engine,Sequence,Threads,Exec_Mode,End2End_Time_s,Writes_per_sec,Reads_per_sec,Avg_Read_Lat_us,P99_Read_Lat_us,Avg_Write_Lat_us,P99_Write_Lat_us,Peak_RAM_MB,Engine_RAM_MB,Avg_CPU_pct,Total_Frames,Total_Tracks,Status" > "${MASTER_CSV}"

TOTAL_RUNS=$(( ${#ENGINES[@]} * ${#THREAD_COUNTS[@]} ))
RUN_IDX=0

for ENGINE in "${ENGINES[@]}"; do
  for NTHREADS in "${THREAD_COUNTS[@]}"; do
    RUN_IDX=$((RUN_IDX + 1))

    if [ "${NTHREADS}" -eq 1 ]; then
        EXEC_MODE="serial"
    else
        EXEC_MODE="concurrent"
    fi

    echo -ne "\r[${RUN_IDX}/${TOTAL_RUNS}] ${ENGINE} t=${NTHREADS} ... "

    STRESS_LOG_DIR="/tmp/ab3dmot_stress_logs"
    mkdir -p "${STRESS_LOG_DIR}"
    RUN_OUTPUT="${STRESS_LOG_DIR}/stress_${ENGINE}_t${NTHREADS}"
    DBPATH="${DBPATH_ROOT}/${ENGINE}_t${NTHREADS}"
    LOG_FILE="${STRESS_LOG_DIR}/stress_${ENGINE}_t${NTHREADS}.log"
    TIME_LOG="${STRESS_LOG_DIR}/stress_${ENGINE}_t${NTHREADS}_time.log"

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

    EXIT_CODE=0
    timeout ${TIMEOUT_SEC} /usr/bin/time -v ${EDGE_PREFIX} ${CMD} > "${LOG_FILE}" 2> "${TIME_LOG}" || EXIT_CODE=$?

    # Clean temp data
    rm -rf "${DBPATH}"

    # Determine status from exit code first.
    if [ "${EXIT_CODE}" -eq 0 ]; then
        STATUS="Success"
    elif [ "${EXIT_CODE}" -eq 124 ]; then
        STATUS="Timeout"
    elif [ "${EXIT_CODE}" -eq 137 ]; then
        STATUS="OOM"
    elif [ "${EXIT_CODE}" -eq 143 ]; then
        STATUS="Crash(sig15)"
    else
        STATUS=$(grep -oP 'Status\s*:\s*\K\S+' "${LOG_FILE}" 2>/dev/null || echo "Crash(${EXIT_CODE})")
    fi

    # Parse results: failed runs must always append a zero-metric row.
    PER_RUN_CSV="${RUN_OUTPUT}/ab3dmot_summary.csv"
    if [ "${STATUS}" = "Success" ] && [ -f "${PER_RUN_CSV}" ]; then
        tail -n +2 "${PER_RUN_CSV}" >> "${MASTER_CSV}"
        echo "Success"
    else
        E2E="0"
        PEAK_KB=$(grep "Maximum resident set size" "${TIME_LOG}" 2>/dev/null | awk '{print $6}')
        PEAK_MB="0"
        if [ -n "${PEAK_KB}" ]; then
            PEAK_MB=$(echo "scale=2; ${PEAK_KB} / 1024" | bc)
        fi
        echo "${ENGINE},${STRESS_SEQ},${NTHREADS},${EXEC_MODE},${E2E},0,0,0,0,0,0,${PEAK_MB},0,0,0,0,${STATUS}" >> "${MASTER_CSV}"
        echo "${STATUS} (from log)"
    fi

    # Clean up per-run output dir to save space
    rm -rf "${RUN_OUTPUT}"

  done
done

echo ""
echo "=========================================================="
echo " Stress Test Complete!"
echo "=========================================================="
echo ""

# Print results summary
echo "--- Full CSV ---"
column -t -s ',' "${MASTER_CSV}"

echo ""
echo "--- Per-Engine Averages (16 threads) ---"
awk -F',' 'NR>1 && $3==16 {
    e=$1; wr=$6; rd=$7; wlat=$10; rlat=$8; ram=$13;
    printf "  %-10s  Writes/s=%8.0f  AvgWriteLat=%8.1fus  AvgReadLat=%8.1fus  EngineRAM=%6.2fMB\n", e, wr, wlat, rlat, ram
}' "${MASTER_CSV}"
