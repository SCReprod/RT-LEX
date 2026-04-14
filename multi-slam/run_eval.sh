#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_eval.sh — Multi-SLAM benchmark evaluation with edge resource simulation.
#
# Runs all engines (including sqlite) across S3E datasets, enforcing
# 8-core / 16GB RAM constraints via systemd-run cgroup v2.
#
# Usage:  bash run_eval.sh [--skip-convert] [--skip-quality]
# ---------------------------------------------------------------------------
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"
BINARY="${BUILD_DIR}/multi_slam_bench"

# === Paths ===
S3E_ROOT="${DATASET_DIR:-./data}/s3e_dataset/S3Ev2"
TEMP_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/multi-slam"
OUTPUT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)/output/multi-slam"
TIMESTAMP=$(date +%Y%m%d_%H%M%S)
RESULT_CSV="${OUTPUT_ROOT}/multi-slam_${TIMESTAMP}.csv"

SEQUENCES=("S3E_Campus_Road_3" "S3E_Library_2")
BACKENDS=("memory" "rtlex" "rocksdb" "mcap" "rosbag" "rosfs" "sqlite")

MERGE_INTERVAL=30
MERGE_HISTORY=50

PYTHON_CMD="python3"
PYTHON_O3D="conda run -n open3d python3"
CONVERT_SCRIPT="${SCRIPT_DIR}/scripts/convert_s3e.py"
EVAL_SCRIPT="${SCRIPT_DIR}/scripts/eval_map_quality.py"

SKIP_CONVERT=false
SKIP_QUALITY=false

for arg in "$@"; do
    case "$arg" in
        --skip-convert) SKIP_CONVERT=true ;;
        --skip-quality) SKIP_QUALITY=true ;;
    esac
done

# === Edge Device Simulation (8 cores, 16GB RAM) ===
EDGE_PREFIX=""
detect_resource_limiter() {
    if systemd-run --user --scope -p MemoryMax=16G taskset -c 0-7 true 2>/dev/null; then
        EDGE_PREFIX="systemd-run --user --scope -p MemoryMax=16G taskset -c 0-7"
        echo "[Resource] Using systemd-run --user (MemoryMax=16G) + taskset -c 0-7"
        return
    fi
    if sudo systemd-run --scope -p AllowedCPUs=0-7 -p MemoryMax=16G true 2>/dev/null; then
        EDGE_PREFIX="sudo systemd-run --scope -p AllowedCPUs=0-7 -p MemoryMax=16G"
        echo "[Resource] Using sudo systemd-run --scope"
        return
    fi
    if command -v cgexec >/dev/null 2>&1; then
        sudo cgcreate -g cpuset,memory:edge_sim 2>/dev/null || true
        echo "0-7" | sudo tee /sys/fs/cgroup/edge_sim/cpuset.cpus >/dev/null 2>/dev/null || true
        echo "17179869184" | sudo tee /sys/fs/cgroup/edge_sim/memory.max >/dev/null 2>/dev/null || true
        if sudo cgexec -g cpuset,memory:edge_sim true 2>/dev/null; then
            EDGE_PREFIX="sudo cgexec -g cpuset,memory:edge_sim"
            echo "[Resource] Using cgexec"
            return
        fi
    fi
    EDGE_PREFIX="taskset -c 0-7"
    echo "[Resource] Using taskset -c 0-7 only (no memory limit)"
}

detect_resource_limiter

# === Build ===
echo "[Build] Compiling multi-slam benchmark..."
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

QUALITY_CSV="${TEMP_ROOT}/map_quality_results.csv"

# === Phase 0: Convert datasets (cached on NVMe, NOT pmem) ===
if [[ "${SKIP_CONVERT}" == false ]]; then
    echo "===== Phase 0: Converting S3E datasets ====="
    for SEQ in "${SEQUENCES[@]}"; do
        DB3="${S3E_ROOT}/${SEQ}/${SEQ}.db3"
        CONVERTED="${TEMP_ROOT}/${SEQ}_converted"

        if [[ -d "${CONVERTED}" ]] && ls "${CONVERTED}"/*.bin >/dev/null 2>&1; then
            echo "  [skip] ${SEQ} already converted at ${CONVERTED}"
        else
            echo "  Converting ${SEQ}..."
            mkdir -p "${CONVERTED}"
            ${PYTHON_CMD} "${CONVERT_SCRIPT}" "${DB3}" "${CONVERTED}"
        fi
    done
fi

# === Initialize master CSV ===
echo "Dataset,Mode,Exec_Mode,End2End_Time_s,Sync_Latency_ms,Normal_FPS,Merge_FPS,T_Drop_%,Chamfer_Dist_m,F_Score_%,Total_Peak_RAM_MB,Alpha_RAM_MB,Bob_RAM_MB,Carol_RAM_MB,P99_Write_Lat_us,Max_Write_Lat_us,Failed_Merges,Avg_Read_Lat_us,P99_Read_Lat_us,Status" \
    > "${RESULT_CSV}"

echo ""
echo "==========================================================="
echo " Multi-SLAM Benchmark — Edge Simulation (8 CPU, 16GB RAM)"
echo " Backends: ${BACKENDS[*]}"
echo " Output:   ${RESULT_CSV}"
echo "==========================================================="

for SEQ in "${SEQUENCES[@]}"; do
    CONVERTED="${TEMP_ROOT}/${SEQ}_converted"
    GT_TRAJ_DIR="${S3E_ROOT}/${SEQ}"
    DB3_PATH="${S3E_ROOT}/${SEQ}/${SEQ}.db3"

    for BK in "${BACKENDS[@]}"; do
      for EXEC_MODE in "serial" "concurrent_stress_1x"; do
        RUN_OUTPUT="${TEMP_ROOT}/runs/${SEQ}/${BK}_${EXEC_MODE}"
        DB_PATH="${TEMP_ROOT}/dbs/${SEQ}_${BK}_${EXEC_MODE}"

        echo ""
        echo "--- ${SEQ} / ${BK} / ${EXEC_MODE} ---"

        # Skip memory backend for datasets too large to fit in 16GB RAM
        if [[ "${BK}" == "memory" ]]; then
            DATASET_SIZE_KB=$(du -sk "${CONVERTED}" 2>/dev/null | cut -f1)
            if (( DATASET_SIZE_KB > 12000000 )); then  # >12GB
                echo "  [skip] memory backend: dataset too large (${DATASET_SIZE_KB}KB) for 16GB limit"
                continue
            fi
        fi

        mkdir -p "${RUN_OUTPUT}" "${DB_PATH}"
        rm -rf "${DB_PATH:?}"/*

        BENCH_MODE="${EXEC_MODE}"
        EXTRA_FLAGS=()
        if [[ "${EXEC_MODE}" == "serial" ]]; then
            BENCH_MODE="serial"
        elif [[ "${EXEC_MODE}" == "concurrent_stress_1x" ]]; then
            BENCH_MODE="concurrent"
            EXTRA_FLAGS+=(--playback_speed 1.0 --merge_threads 1)
        elif [[ "${EXEC_MODE}" == "concurrent_stress_2x" ]]; then
            BENCH_MODE="concurrent"
            EXTRA_FLAGS+=(--playback_speed 1.0 --merge_threads 2)
        elif [[ "${EXEC_MODE}" == "concurrent_stress_4x" ]]; then
            BENCH_MODE="concurrent"
            EXTRA_FLAGS+=(--playback_speed 1.0 --merge_threads 4)
        fi

        echo "  Running multi_slam_bench..."
        if ! ${EDGE_PREFIX} "${BINARY}" \
            --dataset "${CONVERTED}" \
            --dbpath "${DB_PATH}" \
            --output "${RUN_OUTPUT}" \
            --backend "${BK}" \
            --sequence "${SEQ}" \
            --merge-interval "${MERGE_INTERVAL}" \
            --merge-history "${MERGE_HISTORY}" \
            --mode "${BENCH_MODE}" \
            "${EXTRA_FLAGS[@]}" \
            2>&1 | tee "${RUN_OUTPUT}/bench.log"; then
            echo "  [!] Benchmark FAILED for ${SEQ}/${BK}/${EXEC_MODE}"
        fi

        SUMMARY_FILE="${RUN_OUTPUT}/multi_summary.csv"
        if [[ ! -f "${SUMMARY_FILE}" ]]; then
            echo "  [!] Summary file missing, skipping."
            rm -rf "${DB_PATH:?}"/*
            continue
        fi

        SYSTEM_LINE=$(tail -1 "${SUMMARY_FILE}")
        E2E_TIME=$(echo "${SYSTEM_LINE}" | cut -d',' -f4)
        SYNC_LAT=$(echo "${SYSTEM_LINE}" | cut -d',' -f5)
        NORMAL_FPS=$(echo "${SYSTEM_LINE}" | cut -d',' -f6)
        MERGE_FPS=$(echo "${SYSTEM_LINE}" | cut -d',' -f7)
        T_DROP=$(echo "${SYSTEM_LINE}" | cut -d',' -f8)
        PEAK_RAM=$(echo "${SYSTEM_LINE}" | cut -d',' -f9)
        ALPHA_RAM=$(echo "${SYSTEM_LINE}" | cut -d',' -f10)
        BOB_RAM=$(echo "${SYSTEM_LINE}" | cut -d',' -f11)
        CAROL_RAM=$(echo "${SYSTEM_LINE}" | cut -d',' -f12)
        P99_WRITE_LAT=$(echo "${SYSTEM_LINE}" | cut -d',' -f13)
        MAX_WRITE_LAT=$(echo "${SYSTEM_LINE}" | cut -d',' -f14)
        FAILED_MERGES=$(echo "${SYSTEM_LINE}" | cut -d',' -f16)
        AVG_READ_LAT=$(echo "${SYSTEM_LINE}" | cut -d',' -f18)
        P99_READ_LAT=$(echo "${SYSTEM_LINE}" | cut -d',' -f19)
        RUN_STATUS=$(echo "${SYSTEM_LINE}" | cut -d',' -f20)

        # Map quality evaluation
        CHAMFER="N/A"
        FSCORE="N/A"

        if [[ "${SKIP_QUALITY}" == false ]]; then
            MERGED_MAP="${RUN_OUTPUT}/merged_map.ply"
            if [[ -f "${MERGED_MAP}" ]]; then
                echo "  Evaluating map quality..."
                GT_CACHE="${TEMP_ROOT}/gt_cache/${SEQ}_gt.ply"
                mkdir -p "$(dirname "${GT_CACHE}")"

                QUALITY_ARGS=(
                    --estimated "${MERGED_MAP}"
                    --threshold 0.50
                    --output "${QUALITY_CSV}"
                    --dataset "${SEQ}"
                    --backend "${BK}"
                    --gt_voxel 0.10
                    --gt_scan_stride 5
                )

                if [[ -f "${GT_CACHE}" ]]; then
                    QUALITY_ARGS+=(--gt_cloud "${GT_CACHE}")
                else
                    QUALITY_ARGS+=(
                        --s3e_db3 "${DB3_PATH}"
                        --gt_traj_dir "${GT_TRAJ_DIR}"
                    )
                fi

                ${PYTHON_O3D} "${EVAL_SCRIPT}" "${QUALITY_ARGS[@]}" \
                    2>&1 | tee "${RUN_OUTPUT}/eval.log" || true

                if [[ -f "${QUALITY_CSV}" ]]; then
                    Q_LINE=$(grep "^${SEQ},${BK}," "${QUALITY_CSV}" | tail -1)
                    if [[ -n "${Q_LINE}" ]]; then
                        CHAMFER=$(echo "${Q_LINE}" | cut -d',' -f3)
                        FSCORE=$(echo "${Q_LINE}" | cut -d',' -f5)
                    fi
                fi

                GENERATED_GT="${RUN_OUTPUT}/gt_cloud_cache.ply"
                if [[ -f "${GENERATED_GT}" ]] && [[ ! -f "${GT_CACHE}" ]]; then
                    mv "${GENERATED_GT}" "${GT_CACHE}"
                fi
            else
                echo "  [!] Merged map not found, skipping quality eval."
            fi
        fi

        echo "${SEQ},${BK},${EXEC_MODE},${E2E_TIME},${SYNC_LAT},${NORMAL_FPS},${MERGE_FPS},${T_DROP},${CHAMFER},${FSCORE},${PEAK_RAM},${ALPHA_RAM},${BOB_RAM},${CAROL_RAM},${P99_WRITE_LAT},${MAX_WRITE_LAT},${FAILED_MERGES},${AVG_READ_LAT},${P99_READ_LAT},${RUN_STATUS}" \
            >> "${RESULT_CSV}"

        echo "  => Done. RAM=${PEAK_RAM}MB, E2E=${E2E_TIME}s"

        rm -rf "${DB_PATH:?}"/*
      done
    done
done

echo ""
echo "==========================================================="
echo " Multi-SLAM Benchmark Complete"
echo " Results: ${RESULT_CSV}"
echo "==========================================================="
column -t -s',' "${RESULT_CSV}" 2>/dev/null || cat "${RESULT_CSV}"
