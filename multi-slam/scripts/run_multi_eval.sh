#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# run_multi_eval.sh — End-to-end automation for multi-robot SLAM benchmark.
#
# Loops over S3E sequences × storage backends, runs the C++ benchmark,
# evaluates map quality with Python, and collects all results into a
# multi_master_summary.csv.
#
# Usage:
#   bash scripts/run_multi_eval.sh [--skip-convert] [--skip-quality]
# ---------------------------------------------------------------------------

set -uo pipefail

# ===== Configuration =====
BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BENCH_BIN="${BENCH_DIR}/build/multi_slam_bench"

S3E_ROOT="${DATASET_DIR:-./data}/s3e_dataset/S3Ev2"
OUTPUT_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/multi_slam_output"

SEQUENCES=("S3E_Campus_Road_3" "S3E_Library_2")
BACKENDS=("memory" "rtlex" "rocksdb" "mcap" "rosbag" "rosfs")

MERGE_INTERVAL=30      # seconds of dataset time between merge triggers
MERGE_HISTORY=50       # number of historical scans to read per merge

MASTER_CSV="${OUTPUT_ROOT}/multi_master_summary.csv"
QUALITY_CSV="${OUTPUT_ROOT}/map_quality_results.csv"

PYTHON_CMD="python3"
PYTHON_O3D="conda run -n open3d python3"
CONVERT_SCRIPT="${BENCH_DIR}/scripts/convert_s3e.py"
EVAL_SCRIPT="${BENCH_DIR}/scripts/eval_map_quality.py"

SKIP_CONVERT=false
SKIP_QUALITY=false

# Parse flags
for arg in "$@"; do
    case "$arg" in
        --skip-convert) SKIP_CONVERT=true ;;
        --skip-quality) SKIP_QUALITY=true ;;
    esac
done

# ===== Verify prerequisites =====
if [[ ! -x "${BENCH_BIN}" ]]; then
    echo "[!] Benchmark binary not found: ${BENCH_BIN}"
    echo "    Build first: cd ${BENCH_DIR} && mkdir -p build && cd build && cmake .. && make -j"
    exit 1
fi

mkdir -p "${OUTPUT_ROOT}"

# ===== Phase 0: Convert datasets =====
if [[ "${SKIP_CONVERT}" == false ]]; then
    echo "===== Phase 0: Converting S3E datasets ====="
    for SEQ in "${SEQUENCES[@]}"; do
        DB3="${S3E_ROOT}/${SEQ}/${SEQ}.db3"
        CONVERTED="${OUTPUT_ROOT}/${SEQ}_converted"

        if [[ -d "${CONVERTED}" ]] && ls "${CONVERTED}"/*.bin >/dev/null 2>&1; then
            echo "  [skip] ${SEQ} already converted at ${CONVERTED}"
        else
            echo "  Converting ${SEQ}..."
            ${PYTHON_CMD} "${CONVERT_SCRIPT}" "${DB3}" "${CONVERTED}"
        fi
    done
fi

# ===== Initialize master CSV =====
echo "Dataset,Mode,Exec_Mode,End2End_Time_s,Sync_Latency_ms,Normal_FPS,Merge_FPS,T_Drop_%,Chamfer_Dist_m,F_Score_%,Total_Peak_RAM_MB,Alpha_RAM_MB,Bob_RAM_MB,Carol_RAM_MB,P99_Write_Lat_us,Max_Write_Lat_us,Failed_Merges" \
    > "${MASTER_CSV}"

# ===== Phase 1-3: Run benchmarks =====
echo ""
echo "===== Running Benchmarks ====="
for SEQ in "${SEQUENCES[@]}"; do
    CONVERTED="${OUTPUT_ROOT}/${SEQ}_converted"
    GT_TRAJ_DIR="${S3E_ROOT}/${SEQ}"
    DB3_PATH="${S3E_ROOT}/${SEQ}/${SEQ}.db3"

    for BK in "${BACKENDS[@]}"; do
    #   for EXEC_MODE in "serial" "concurrent" "concurrent_stress"; do
      for EXEC_MODE in "concurrent_stress"; do
        RUN_OUTPUT="${OUTPUT_ROOT}/runs/${SEQ}/${BK}_${EXEC_MODE}"
        DB_PATH="${OUTPUT_ROOT}/dbs/${SEQ}_${BK}_${EXEC_MODE}"

        echo ""
        echo "--- ${SEQ} / ${BK} / ${EXEC_MODE} ---"
        mkdir -p "${RUN_OUTPUT}" "${DB_PATH}"

        # Clean previous DB to ensure fresh run
        rm -rf "${DB_PATH:?}"/*

        # Build mode-specific flags
        BENCH_MODE="${EXEC_MODE}"
        EXTRA_FLAGS=()
        if [[ "${EXEC_MODE}" == "concurrent_stress" ]]; then
            BENCH_MODE="concurrent"
            EXTRA_FLAGS+=(--playback_speed 1.0 --merge_threads 16)
        fi

        # Run the C++ benchmark (do not abort the whole script on failure)
        echo "  Running multi_slam_bench..."
        if ! "${BENCH_BIN}" \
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
            echo "  [!] Benchmark FAILED for ${SEQ}/${BK}/${EXEC_MODE}, see ${RUN_OUTPUT}/bench.log"
        fi

        # Parse system metrics from the summary CSV written by the C++ binary
        SUMMARY_FILE="${RUN_OUTPUT}/multi_summary.csv"
        if [[ ! -f "${SUMMARY_FILE}" ]]; then
            echo "  [!] Summary file missing, skipping."
            continue
        fi

        # Read the last line of the CSV (skip header).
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

        # Phase 4: Map quality evaluation
        CHAMFER="N/A"
        FSCORE="N/A"

        if [[ "${SKIP_QUALITY}" == false ]]; then
            MERGED_MAP="${RUN_OUTPUT}/merged_map.ply"
            if [[ -f "${MERGED_MAP}" ]]; then
                echo "  Evaluating map quality..."
                GT_CACHE="${OUTPUT_ROOT}/gt_cache/${SEQ}_gt.ply"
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

                # Parse quality metrics from the eval CSV
                if [[ -f "${QUALITY_CSV}" ]]; then
                    Q_LINE=$(grep "^${SEQ},${BK}," "${QUALITY_CSV}" | tail -1)
                    if [[ -n "${Q_LINE}" ]]; then
                        CHAMFER=$(echo "${Q_LINE}" | cut -d',' -f3)
                        FSCORE=$(echo "${Q_LINE}" | cut -d',' -f5)
                    fi
                fi

                # Move the GT cloud to cache if generated
                GENERATED_GT="${RUN_OUTPUT}/gt_cloud_cache.ply"
                if [[ -f "${GENERATED_GT}" ]] && [[ ! -f "${GT_CACHE}" ]]; then
                    mv "${GENERATED_GT}" "${GT_CACHE}"
                    echo "  GT cloud cached at ${GT_CACHE}"
                fi
            else
                echo "  [!] Merged map not found, skipping quality eval."
            fi
        fi

        # Append to master CSV
        echo "${SEQ},${BK},${EXEC_MODE},${E2E_TIME},${SYNC_LAT},${NORMAL_FPS},${MERGE_FPS},${T_DROP},${CHAMFER},${FSCORE},${PEAK_RAM},${ALPHA_RAM},${BOB_RAM},${CAROL_RAM},${P99_WRITE_LAT},${MAX_WRITE_LAT},${FAILED_MERGES}" \
            >> "${MASTER_CSV}"

        echo "  => Done. RAM=${PEAK_RAM}MB, E2E=${E2E_TIME}s, Sync=${SYNC_LAT}ms, P99_Write=${P99_WRITE_LAT}us, Max_Write=${MAX_WRITE_LAT}us"

        # Clean up DB to save disk space
        rm -rf "${DB_PATH:?}"/*
      done
    done
done

echo ""
echo "===== All benchmarks complete ====="
echo "Master summary: ${MASTER_CSV}"
if [[ -f "${QUALITY_CSV}" ]]; then
    echo "Quality results: ${QUALITY_CSV}"
fi

echo ""
echo "--- Master Summary ---"
column -t -s',' "${MASTER_CSV}" 2>/dev/null || cat "${MASTER_CSV}"
