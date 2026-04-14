#!/bin/bash
# 移除 set -e，让脚本继续处理其他数据集即使某个失败

# === 配置 ===
DATASET_ROOT="${DATASET_DIR:-./data}/M2DGR_dataset"
TEMP_OUT="${TEMP_DIR:-/tmp/rtlex_ae_temp}/micro_tmp"

# 确保 benchmark 脚本可执行
chmod +x ./run_benchmark.sh

echo "==========================================="
echo "Batch Running RT-LEX"
echo "==========================================="

# 遍历所有 _bench_bin 目录
for dataset_path in "${DATASET_ROOT}"/*_bench_bin; do
    if [ ! -d "$dataset_path" ]; then continue; fi

    dataset_name=$(basename "$dataset_path")

    echo ""
    echo ">>> [START] Processing: $dataset_name"
    
    ./run_benchmark.sh \
        --engine rtlex \
        --dataset "$dataset_path" \
        --output "$TEMP_OUT"

    echo ">>> [DONE] Finished $dataset_name"
    sleep 1 # 稍微休息一下，让系统 IO 缓一缓
done

echo ""
echo "All RT-LEX benchmarks completed!"