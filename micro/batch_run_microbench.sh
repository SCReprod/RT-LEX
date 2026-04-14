#!/bin/bash
# 批量运行 microbench 实验
# 用法: ./batch_run_microbench.sh [dataset_root]

# === 配置 ===
DATASET_ROOT="${1:-${DATASET_DIR:-./data}/M2DGR_dataset}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build"
OUTPUT_DIR="${SCRIPT_DIR}/output/results"

mkdir -p "$OUTPUT_DIR"

echo "==========================================="
echo " Batch Microbench Runner"
echo " Dataset Root: ${DATASET_ROOT}"
echo " Output Dir:   ${OUTPUT_DIR}"
echo "==========================================="

# 检查可执行文件是否存在，若不存在则编译
check_and_build() {
    local need_build=0
    for bin in bench_recovery bench_sensitivity bench_space; do
        if [ ! -x "${BUILD_DIR}/${bin}" ]; then
            echo "[WARN] ${bin} not found, triggering build..."
            need_build=1
            break
        fi
    done

    if [ $need_build -eq 1 ]; then
        echo "[BUILD] Compiling microbench targets..."
        cd "$BUILD_DIR" && cmake .. -DCMAKE_BUILD_TYPE=Release && make -j$(nproc)
        if [ $? -ne 0 ]; then
            echo "[ERROR] Build failed! Aborting."
            exit 1
        fi
        cd "$SCRIPT_DIR"
    fi
}

check_and_build

# 收集所有 _bench_bin 数据集
DATASETS=()
for d in "${DATASET_ROOT}"/*_bench_bin; do
    [ -d "$d" ] && DATASETS+=("$d")
done

if [ ${#DATASETS[@]} -eq 0 ]; then
    echo "[ERROR] No *_bench_bin datasets found in ${DATASET_ROOT}"
    exit 1
fi

echo ""
echo "Found ${#DATASETS[@]} dataset(s):"
for d in "${DATASETS[@]}"; do
    echo "  - $(basename "$d")"
done
echo ""

TOTAL_PASS=0
TOTAL_FAIL=0

# 运行单个 bench，记录结果
run_bench() {
    local bench_name="$1"
    local dataset_path="$2"
    local dataset_name
    dataset_name=$(basename "$dataset_path")
    
    echo "  [RUN] ${bench_name} on ${dataset_name} ..."
    
    # 从 build 目录运行，但 cwd 设为项目根目录（CSV 用相对路径 output/results/）
    cd "$SCRIPT_DIR"
    local log_file="${OUTPUT_DIR}/${bench_name}_${dataset_name}.log"
    "${BUILD_DIR}/${bench_name}" "$dataset_path" > "$log_file" 2>&1
    local rc=$?
    
    if [ $rc -eq 0 ]; then
        echo "  [OK]  ${bench_name} on ${dataset_name} (exit 0)"
        TOTAL_PASS=$((TOTAL_PASS + 1))
    else
        echo "  [FAIL] ${bench_name} on ${dataset_name} (exit ${rc})"
        echo "         See log: ${log_file}"
        TOTAL_FAIL=$((TOTAL_FAIL + 1))
    fi
}

# === 主循环 ===
for dataset_path in "${DATASETS[@]}"; do
    dataset_name=$(basename "$dataset_path")
    echo "==========================================="
    echo ">>> Dataset: ${dataset_name}"
    echo "==========================================="
    
    # 1. Recovery benchmark
    run_bench "bench_recovery" "$dataset_path"
    sleep 1

    # # 2. Sensitivity benchmark (error bound)
    # run_bench "bench_sensitivity" "$dataset_path"
    # sleep 1

    # # 3. Space amplification benchmark
    # run_bench "bench_space" "$dataset_path"
    # sleep 1
    
    echo ""
done

echo "==========================================="
echo " Microbench Complete!"
echo " Passed: ${TOTAL_PASS}  Failed: ${TOTAL_FAIL}"
echo " CSV results in: ${OUTPUT_DIR}/"
echo "   - bench_recovery.csv"
echo "   - bench_sensitivity.csv"
echo "   - bench_space.csv"
echo " Per-run logs in: ${OUTPUT_DIR}/*.log"
echo "==========================================="
