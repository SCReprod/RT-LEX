#!/usr/bin/env bash
# Run memory backend for S3E_Campus_Road_3 under 48GB cgroup (3 robots × 16GB)
set -uo pipefail

SCRIPT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"
BINARY="${SCRIPT_DIR}/build/multi_slam_bench"
CONVERTED="${TEMP_DIR:-/tmp/rtlex_ae_temp}/multi-slam/S3E_Campus_Road_3_converted"
TEMP_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/multi-slam"
SEQ="S3E_Campus_Road_3"
BK="memory"
EDGE_PREFIX="systemd-run --user --scope -p MemoryMax=48G taskset -c 0-7"
RESULT_CSV="${SCRIPT_DIR}/../output/multi-slam/multi-slam_results.csv"

EVAL_SCRIPT="${SCRIPT_DIR}/scripts/eval_map_quality.py"
PYTHON_O3D="conda run -n open3d python3"
S3E_ROOT="${DATASET_DIR:-./data}/s3e_dataset/S3Ev2"
GT_CACHE="${TEMP_ROOT}/gt_cache/${SEQ}_gt.ply"

for EXEC_MODE in serial concurrent_stress_1x; do
    RUN_OUTPUT="${TEMP_ROOT}/runs/${SEQ}/${BK}_${EXEC_MODE}"
    DB_PATH="${TEMP_ROOT}/dbs/${SEQ}_${BK}_${EXEC_MODE}"
    mkdir -p "${RUN_OUTPUT}" "${DB_PATH}"

    if [[ "${EXEC_MODE}" == "serial" ]]; then
        MODE_FLAG="serial"
        EXTRA_FLAGS="--playback_speed 1.0 --merge_threads 1"
    else
        MODE_FLAG="concurrent"
        EXTRA_FLAGS="--playback_speed 1.0 --merge_threads 1"
    fi

    echo ""
    echo "=== ${SEQ} / ${BK} / ${EXEC_MODE} ==="

    set +e
    ${EDGE_PREFIX} "${BINARY}" \
        --dataset "${CONVERTED}" \
        --dbpath "${DB_PATH}" \
        --output "${RUN_OUTPUT}" \
        --backend "${BK}" \
        --sequence "${SEQ}" \
        --merge-interval 30 \
        --merge-history 50 \
        --mode "${MODE_FLAG}" \
        ${EXTRA_FLAGS} \
        2>&1 | tee "${RUN_OUTPUT}/bench.log"
    EXIT_CODE=${PIPESTATUS[0]}
    set -e

    echo "  [exit code: ${EXIT_CODE}]"

    SUMMARY_FILE="${RUN_OUTPUT}/multi_summary.csv"

    # ---------- Parse results ----------
    if [[ -f "${SUMMARY_FILE}" ]]; then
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

        # Override status if OOM killed
        if [[ ${EXIT_CODE} -eq 137 ]] || [[ ${EXIT_CODE} -eq 9 ]]; then
            RUN_STATUS="OOM(48GB)"
        fi
    else
        # No summary at all — pure OOM before any output
        E2E_TIME="N/A"; SYNC_LAT="N/A"; NORMAL_FPS="N/A"; MERGE_FPS="N/A"
        T_DROP="N/A"; PEAK_RAM=">48000"; ALPHA_RAM=">16000"; BOB_RAM=">16000"; CAROL_RAM=">16000"
        P99_WRITE_LAT="N/A"; MAX_WRITE_LAT="N/A"; FAILED_MERGES="N/A"
        AVG_READ_LAT="N/A"; P99_READ_LAT="N/A"
        if [[ ${EXIT_CODE} -eq 137 ]] || [[ ${EXIT_CODE} -eq 9 ]]; then
            RUN_STATUS="OOM(48GB)"
        else
            RUN_STATUS="Crash(${EXIT_CODE})"
        fi
    fi

    # ---------- Map quality ----------
    CHAMFER="N/A"
    FSCORE="N/A"
    MERGED_MAP="${RUN_OUTPUT}/merged_map.ply"
    QUALITY_CSV="${TEMP_ROOT}/map_quality_results.csv"
    if [[ -f "${MERGED_MAP}" ]]; then
        echo "  Evaluating map quality..."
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
                --s3e_db3 "${S3E_ROOT}/${SEQ}/${SEQ}.db3"
                --gt_traj_dir "${S3E_ROOT}/${SEQ}"
            )
        fi
        ${PYTHON_O3D} "${EVAL_SCRIPT}" "${QUALITY_ARGS[@]}" 2>&1 | tee "${RUN_OUTPUT}/eval.log" || true
        if [[ -f "${QUALITY_CSV}" ]]; then
            Q_LINE=$(grep "^${SEQ},${BK}," "${QUALITY_CSV}" | tail -1)
            if [[ -n "${Q_LINE}" ]]; then
                CHAMFER=$(echo "${Q_LINE}" | cut -d',' -f3)
                FSCORE=$(echo "${Q_LINE}" | cut -d',' -f5)
            fi
        fi
    fi

    # ---------- Append to master CSV ----------
    echo "${SEQ},${BK},${EXEC_MODE},${E2E_TIME},${SYNC_LAT},${NORMAL_FPS},${MERGE_FPS},${T_DROP},${CHAMFER},${FSCORE},${PEAK_RAM},${ALPHA_RAM},${BOB_RAM},${CAROL_RAM},${P99_WRITE_LAT},${MAX_WRITE_LAT},${FAILED_MERGES},${AVG_READ_LAT},${P99_READ_LAT},${RUN_STATUS}" \
        >> "${RESULT_CSV}"

    echo "  => Done. RAM=${PEAK_RAM}MB, E2E=${E2E_TIME}s, Status=${RUN_STATUS}"
    echo ""
done

echo "=== Memory backend runs complete ==="
echo "Results appended to: ${RESULT_CSV}"
tail -3 "${RESULT_CSV}"
