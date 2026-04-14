#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_eval.sh — VIO benchmark evaluation with I/O contention simulation.
#
# Runs all engines (including sqlite) across EuRoC MH datasets.
# Serial mode: 8 cores.  Concurrent mode: 4 cores (I/O contention).
#
# Columns: Dataset, Mode, Exec_Mode, End2End_Time, FPS, ATE_m,
#          Engine_RAM_MB, Avg_Read_Lat_us, P99_Read_Lat_us,
#          P99_Write_Lat_us, Status
#
# Usage:  bash run_eval.sh [MH_01_easy]   (optional: single dataset filter)
# ---------------------------------------------------------------------------
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"
BINARY="${BUILD_DIR}/algo_benchmark"

# === Paths ===
DATASET_ROOT="${DATASET_DIR:-./data}/euroc_dataset/machine_hall"
OVCONFIG_FILE="$(cd "${SCRIPT_DIR}/.." && pwd)/applications/open_vins/config/euroc_mav/estimator_config.yaml"
TEMP_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/vio"
OUTPUT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)/output/vio"
TIMESTAMP=$(date +%Y%m%d_%H%M%S)
RESULT_CSV="${OUTPUT_ROOT}/vio_${TIMESTAMP}.csv"

# Optional: filter to a single dataset (e.g. MH_01_easy)
FILTER="${1:-}"

# === Engines (sqlite included for vio) ===
ENGINES=("baseline" "rtlex" "rocksdb" "mcap" "rosbag" "rosfs" "sqlite")

# === CPU Core Configuration ===
SERIAL_CORES="0-7"        # 8 cores for serial mode
CONCURRENT_CORES="0-3"    # 4 cores for concurrent mode (I/O contention)

# === Edge Device Simulation ===
# Detects the best available resource limiter.
# Returns the prefix command string via EDGE_PREFIX_SERIAL / EDGE_PREFIX_CONCURRENT.
EDGE_PREFIX_SERIAL=""
EDGE_PREFIX_CONCURRENT=""
detect_resource_limiter() {
    # Prefer systemd-run for both CPU and memory limits
    if systemd-run --user --scope -p MemoryMax=16G taskset -c ${SERIAL_CORES} true 2>/dev/null; then
        EDGE_PREFIX_SERIAL="systemd-run --user --scope -p MemoryMax=16G taskset -c ${SERIAL_CORES}"
        EDGE_PREFIX_CONCURRENT="systemd-run --user --scope -p MemoryMax=16G taskset -c ${CONCURRENT_CORES}"
        echo "[Resource] Using systemd-run --user + taskset"
        echo "           Serial:     ${SERIAL_CORES} (8 cores)"
        echo "           Concurrent: ${CONCURRENT_CORES} (4 cores)"
        return
    fi
    if sudo systemd-run --scope -p MemoryMax=16G true 2>/dev/null; then
        EDGE_PREFIX_SERIAL="sudo systemd-run --scope -p AllowedCPUs=${SERIAL_CORES} -p MemoryMax=16G"
        EDGE_PREFIX_CONCURRENT="sudo systemd-run --scope -p AllowedCPUs=${CONCURRENT_CORES} -p MemoryMax=16G"
        echo "[Resource] Using sudo systemd-run --scope"
        return
    fi
    # Fallback: taskset only
    EDGE_PREFIX_SERIAL="taskset -c ${SERIAL_CORES}"
    EDGE_PREFIX_CONCURRENT="taskset -c ${CONCURRENT_CORES}"
    echo "[Resource] Using taskset only (no memory limit)"
    echo "           Serial:     ${SERIAL_CORES} | Concurrent: ${CONCURRENT_CORES}"
}

detect_resource_limiter

# === Build ===
echo "[Build] Compiling VIO benchmark..."
mkdir -p "${BUILD_DIR}"
cd "${BUILD_DIR}"
cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null 2>&1
make -j$(nproc) 2>&1 | tail -3
cd "${SCRIPT_DIR}"

if [[ ! -x "${BINARY}" ]]; then
    echo "[!] Build failed: ${BINARY} not found."
    exit 1
fi

mkdir -p "${OUTPUT_ROOT}" "${TEMP_ROOT}"

# === Initialize master CSV ===
echo "Dataset,Mode,Exec_Mode,End2End_Time,FPS,ATE_m,Engine_RAM_MB,Avg_Read_Lat_us,P99_Read_Lat_us,P99_Write_Lat_us,Dropped_Frames,Status" > "${RESULT_CSV}"

echo "==========================================================="
echo " VIO Benchmark — I/O Contention Edition"
echo " Serial: ${SERIAL_CORES}  |  Concurrent: ${CONCURRENT_CORES}"
echo " Engines: ${ENGINES[*]}"
echo " Output:  ${RESULT_CSV}"
echo "==========================================================="

for DATASET_DIR in "${DATASET_ROOT}"/MH_*; do
    [[ ! -d "${DATASET_DIR}" ]] && continue

    DATASET_NAME=$(basename "${DATASET_DIR}")

    # Optional dataset filter
    if [[ -n "${FILTER}" ]] && [[ "${DATASET_NAME}" != "${FILTER}" ]]; then
        continue
    fi

    echo ""
    echo ">>> Dataset: ${DATASET_NAME} <<<"

    BAG_FILE="${DATASET_DIR}/${DATASET_NAME}.bag"
    GT_FILE="${DATASET_DIR}/mav0/state_groundtruth_estimate0/data.csv"
    CONVERTED_DIR="${DATASET_DIR}/${DATASET_NAME}_converted"

    if [[ ! -f "${BAG_FILE}" ]]; then
        echo "  [skip] Bag file not found: ${BAG_FILE}"
        continue
    fi
    if [[ ! -f "${GT_FILE}" ]]; then
        echo "  [skip] Ground truth not found: ${GT_FILE}"
        continue
    fi

    # Convert dataset (cached on pmem, read-only access after this)
    if [[ ! -d "${CONVERTED_DIR}" ]] || [[ -z "$(ls -A "${CONVERTED_DIR}" 2>/dev/null)" ]]; then
        echo "  [*] Converting bag file..."
        python3 "${SCRIPT_DIR}/scripts/convert_bag_hdr.py" --bag "${BAG_FILE}" --output "${CONVERTED_DIR}"
    else
        echo "  [*] Converted data exists, skipping."
    fi

    for MODE in "${ENGINES[@]}"; do
      for EXEC_MODE in "serial" "concurrent"; do
        echo "  -> ${MODE^^} / ${EXEC_MODE} ..."

        DBPATH="${TEMP_ROOT}/db_${DATASET_NAME}_${MODE}_${EXEC_MODE}"
        RUN_OUTPUT="${TEMP_ROOT}/run_${DATASET_NAME}_${MODE}_${EXEC_MODE}"
        LOG_FILE="${TEMP_ROOT}/${DATASET_NAME}_${MODE}_${EXEC_MODE}.log"
        TIME_LOG="${TEMP_ROOT}/${DATASET_NAME}_${MODE}_${EXEC_MODE}_time.log"

        rm -rf "${DBPATH}" "${RUN_OUTPUT}"
        mkdir -p "${RUN_OUTPUT}" "${DBPATH}"

        # Map mode name to backend name
        if [[ "${MODE}" == "baseline" ]]; then
            BACKEND="memory"
        else
            BACKEND="${MODE}"
        fi

        CMD="${BINARY} --dataset ${CONVERTED_DIR} --ovconfig ${OVCONFIG_FILE} --dbpath ${DBPATH} --output ${RUN_OUTPUT} --backend ${BACKEND} --mode ${EXEC_MODE}"
        if [[ "${MODE}" == "baseline" ]]; then
            CMD="${CMD} --no-intercept"
        fi

        # Select resource prefix based on execution mode
        if [[ "${EXEC_MODE}" == "concurrent" ]]; then
            RUN_PREFIX="${EDGE_PREFIX_CONCURRENT}"
        else
            RUN_PREFIX="${EDGE_PREFIX_SERIAL}"
        fi

        # Run under resource limits; capture exit code
        /usr/bin/time -v ${RUN_PREFIX} ${CMD} > "${LOG_FILE}" 2> "${TIME_LOG}"
        EXIT_CODE=$?

        # Clean DB immediately (NVMe temp, not output)
        rm -rf "${DBPATH}"

        # --- Determine Status ---
        STATUS="Success"
        if [[ ${EXIT_CODE} -ne 0 ]]; then
            # Check if the program itself reported a crash
            if grep -q "Status: Crash" "${LOG_FILE}" 2>/dev/null; then
                STATUS="Crash"
            elif [[ ${EXIT_CODE} -gt 128 ]]; then
                SIG=$((EXIT_CODE - 128))
                STATUS="Crash(sig${SIG})"
            else
                STATUS="Crash(${EXIT_CODE})"
            fi
        fi

        # --- Extract metrics from program output ---
        TOTAL_TIME=$(grep -oP 'Total Time \(s\)\s*:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "")
        FRAMES=$(grep -oP 'Frames processed:\s*\K\d+' "${LOG_FILE}" 2>/dev/null || echo "0")
        P99_WRITE_LAT=$(grep -oP 'P99 write latency:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "0")
        AVG_READ_LAT=$(grep -oP 'Avg read latency:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "0")
        P99_READ_LAT=$(grep -oP 'P99 read latency:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "0")
        ENGINE_RAM=$(grep -oP 'Engine RAM \(MB\)\s*:\s*\K[0-9.]+' "${LOG_FILE}" 2>/dev/null || echo "0")
        DROPPED=$(grep -oP 'Dropped frames\s*:\s*\K\d+' "${LOG_FILE}" 2>/dev/null || echo "0")

        # Compute FPS
        if [[ -n "${TOTAL_TIME}" ]] && [[ "${FRAMES}" != "0" ]]; then
            FPS=$(echo "scale=2; ${FRAMES} / ${TOTAL_TIME}" | bc)
        else
            TOTAL_TIME="${TOTAL_TIME:-N/A}"
            FPS="N/A"
        fi

        # ATE via evo_ape (skip for crashes with no trajectory)
        ATE="N/A"
        TRAJ_FILE="${RUN_OUTPUT}/traj_estimate.csv"
        if [[ "${STATUS}" == "Success" ]] && [[ -f "${TRAJ_FILE}" ]] && [[ "${FRAMES}" -gt 0 ]] 2>/dev/null; then
            EVO_RES="${TEMP_ROOT}/${DATASET_NAME}_${MODE}_${EXEC_MODE}_evo.zip"
            ATE_RAW=$(evo_ape euroc "${GT_FILE}" "${TRAJ_FILE}" --align --save_results "${EVO_RES}" 2>/dev/null | grep "rmse" || true)
            if [[ -n "${ATE_RAW}" ]]; then
                ATE=$(echo "${ATE_RAW}" | awk '{print $2}')
            fi
            rm -f "${EVO_RES}"
        fi

        # Write to master CSV
        echo "${DATASET_NAME},${MODE},${EXEC_MODE},${TOTAL_TIME},${FPS},${ATE},${ENGINE_RAM},${AVG_READ_LAT},${P99_READ_LAT},${P99_WRITE_LAT},${DROPPED},${STATUS}" >> "${RESULT_CSV}"
        echo "     Time=${TOTAL_TIME}s | EngRAM=${ENGINE_RAM}MB | FPS=${FPS} | ATE=${ATE}m | RdLat=${AVG_READ_LAT}/${P99_READ_LAT}us | Drop=${DROPPED} | ${STATUS}"

        # Clean run output (temp, not CSV output)
        rm -rf "${RUN_OUTPUT}"
      done
    done
done

echo ""
echo "==========================================================="
echo " VIO Benchmark Complete"
echo " Results: ${RESULT_CSV}"
echo "==========================================================="
column -t -s',' "${RESULT_CSV}" 2>/dev/null || cat "${RESULT_CSV}"
