#!/usr/bin/env bash
set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DATASET_ROOT="${DATASET_DIR:-./data}/M2DGR_dataset"
TEMP_ROOT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/micro"
RESULT_DIR="${SCRIPT_DIR}/output/results"
FINAL_CSV="${RESULT_DIR}/sqlite_fixed_m2dgr_results.csv"

# Datasets to run (Circle_01 already done)
DATASETS=("door_01" "gate_01" "hall_01" "lift_01" "room_01" "room_dark_01" "walk_01")

# Start with Circle_01 results
cp "${RESULT_DIR}/sqlite_Circle_01_1775051555.csv" "${FINAL_CSV}"
echo "[Init] Seeded final CSV with Circle_01 results ($(wc -l < "${FINAL_CSV}") lines)"

for DS in "${DATASETS[@]}"; do
    DATASET_PATH="${DATASET_ROOT}/${DS}_bench_bin"
    META="${SCRIPT_DIR}/data/topic_meta/${DS}_stats.csv"

    if [[ ! -d "$DATASET_PATH" ]]; then
        echo "[SKIP] Dataset not found: $DATASET_PATH"
        continue
    fi
    if [[ ! -f "$META" ]]; then
        echo "[SKIP] No metadata for $DS"
        continue
    fi

    echo ""
    echo "==========================================================="
    echo " Dataset: $DS  ($(date))"
    echo "==========================================================="

    mkdir -p "$TEMP_ROOT"

    bash "${SCRIPT_DIR}/run_benchmark.sh" \
        --engine sqlite \
        --dataset "$DATASET_PATH" \
        --output "$TEMP_ROOT" \
        --name "$DS" \
        --meta "$META"

    # Find the latest result CSV for this dataset
    LATEST=$(ls -t "${RESULT_DIR}/sqlite_${DS}_"*.csv 2>/dev/null | head -1)
    if [[ -n "$LATEST" && -f "$LATEST" ]]; then
        tail -n +2 "$LATEST" >> "$FINAL_CSV"
        echo "[Done] $DS — appended $(( $(wc -l < "$LATEST") - 1 )) rows. Total: $(wc -l < "$FINAL_CSV") lines"
    else
        echo "[WARN] No result CSV found for $DS"
    fi
done

echo ""
echo "==========================================================="
echo " All datasets complete. Final: ${FINAL_CSV}"
echo " Total lines: $(wc -l < "${FINAL_CSV}")"
echo "==========================================================="
