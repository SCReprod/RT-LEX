#!/usr/bin/env bash
# 移除 set -e，改用手动错误处理，确保所有组合都能执行

# === 配置矩阵 ===
PATTERNS="loop random recent"      # 访问模式
THREADS_LIST="1 2 4 8 16"          # 线程数遍历

# === 参数解析 ===
ENGINE=""
DATASET=""
OUTPUT_BASE_DIR=""
PADDING=""
DATASET_NAME=""
TOPIC_META=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        -e|--engine) ENGINE="$2"; shift 2;;
        -d|--dataset) DATASET="$2"; shift 2;;
        -o|--output) OUTPUT_BASE_DIR="$2"; shift 2;;
        -p|--padding) PADDING="$2"; shift 2;;
        --name) DATASET_NAME="$2"; shift 2;;
        --meta) TOPIC_META="$2"; shift 2;;
        *) echo "[Warning] Unknown arg: $1"; shift 1;;
    esac
done

if [[ -z "$ENGINE" || -z "$DATASET" || -z "$OUTPUT_BASE_DIR" ]]; then
    echo "[Error] Usage: $0 --engine <name> --dataset <path> --output <path>"
    exit 1
fi

# === 环境准备 ===
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DATASET_BASENAME=$(basename "$DATASET")
[[ -z "$DATASET_NAME" ]] && DATASET_NAME=${DATASET_BASENAME%%_bench_bin}

if [[ -z "$TOPIC_META" ]]; then
    CANDIDATE_META="${SCRIPT_DIR}/data/topic_meta/${DATASET_NAME}_stats.csv"
    [[ -f "$CANDIDATE_META" ]] && TOPIC_META="$CANDIDATE_META" || { echo "[Error] Meta not found"; exit 1; }
fi

BUILD_DIR="$SCRIPT_DIR/build"
RESULT_DIR="$SCRIPT_DIR/output/results"

# 生成唯一的时间戳
TIMESTAMP=$(date +%s)

# [Modification] 按照你的要求修改命名格式: engine + dataset + timestamp.csv
RESULT_FILE="$RESULT_DIR/${ENGINE}_${DATASET_NAME}_${TIMESTAMP}.csv"

# 确保结果文件不存在（防止追加到旧文件）
if [[ -f "$RESULT_FILE" ]]; then
    echo "[Warning] Result file already exists, removing: $RESULT_FILE"
    rm -f "$RESULT_FILE"
fi

WORK_DIR="${OUTPUT_BASE_DIR}/${ENGINE}_${DATASET_NAME}_${TIMESTAMP}"
DB_PATH="${WORK_DIR}/db_${ENGINE}_${DATASET_NAME}"
MIXED_PATH="${WORK_DIR}/db_mixed_${ENGINE}_${DATASET_NAME}"

mkdir -p "$WORK_DIR" "$RESULT_DIR" "$BUILD_DIR"

# === 编译 ===
echo "[Build] Compiling..."
cd "$BUILD_DIR"
cmake .. -DCMAKE_BUILD_TYPE=Release > /dev/null
make -j$(nproc) > /dev/null
cd ..

# === 核心运行函数 ===
run_bench() {
    local mode=$1
    local pattern=$2
    local threads=${3:-4}

    echo "--------------------------------------------------------"
    echo "[Run] Mode: $mode | Pattern: $pattern | Threads: $threads"
    
    ./build/rtlex_bench \
        --engine "$ENGINE" \
        --dataset "$DATASET" \
        --name "$DATASET_NAME" \
        --meta "$TOPIC_META" \
        --output "$WORK_DIR" \
        --mode "$mode" \
        --pattern "$pattern" \
        --threads "$threads" \
        ${PADDING:+--padding "$PADDING"}
        
    local ret=$?
    if [ $ret -ne 0 ]; then
        echo "[Warning] Benchmark failed with code: $ret. Continuing with next combination..."
        # 不返回错误，继续执行
    fi
    
    # 将本次 C++ 生成的临时结果追加到最终的独立 CSV 文件中
    local tmp_csv="$WORK_DIR/benchmark_results.csv"
    if [[ -f "$tmp_csv" ]]; then
        if [[ ! -f "$RESULT_FILE" ]]; then
            # 如果是第一次生成，保留表头 (Header)
            cp "$tmp_csv" "$RESULT_FILE"
        else
            # 之后的追加，去掉表头
            tail -n +2 "$tmp_csv" >> "$RESULT_FILE"
        fi
        # 删掉临时文件，为下一轮做准备
        rm "$tmp_csv"
    fi
}

clean_data() {
    local target="$1"
    if [ -d "$target" ]; then rm -rf "$target"; fi
    if [ -f "${target}.bag" ]; then rm -f "${target}.bag"; fi
    if [ -e "$target" ]; then rm -rf "$target"; fi
}

# === 3. 全自动执行逻辑 ===

echo "========================================================"
echo "Full Permutation Benchmark"
echo "  Patterns: $PATTERNS"
echo "  Threads:  $THREADS_LIST"
echo "  Results:  $RESULT_FILE"
echo "  Expected: 1 Write + 15 ReadOnly + 15 Mixed = 31 total"
echo "========================================================"

# --- Phase 1: Write ---
run_bench "write" "seq" "1"

# --- Phase 2: Read Only ---
for pat in $PATTERNS; do
    for t in $THREADS_LIST; do
        run_bench "read" "$pat" "$t"
    done
done

echo "[Space Saver] Read phase done. Cleaning up..."
clean_data "$DB_PATH"

# --- Phase 3: Mixed Read-Write ---
for pat in $PATTERNS; do
    for t in $THREADS_LIST; do
        run_bench "mixed" "$pat" "$t"
        echo "[Space Saver] Mixed round done. Cleaning up..."
        clean_data "$MIXED_PATH"
    done
done

# === 4. 最终清理 ===
echo "[Clean] Removing workspace..."
rm -rf "$WORK_DIR"
echo "[Done] Results saved to: $RESULT_FILE"