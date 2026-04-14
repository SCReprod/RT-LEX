#!/bin/bash
set -e  # 遇到错误立即停止

# === 配置路径 ===
# 假设你在 bench02 根目录下运行此脚本
BENCH_ROOT=$(pwd)
SCRIPT_PATH="${BENCH_ROOT}/scripts/convert_bag.py"
META_DIR="${BENCH_ROOT}/data/topic_meta"
DATASET_DIR="${DATASET_DIR:-./data}/M2DGR_dataset"

# 检查转换脚本是否存在
if [ ! -f "$SCRIPT_PATH" ]; then
    echo "Error: Convert script not found at $SCRIPT_PATH"
    echo "Please run this script from the bench02 root directory."
    exit 1
fi

echo "========================================================"
echo "Start batch conversion pipeline"
echo "Meta Dir: ${META_DIR}"
echo "Dataset Dir: ${DATASET_DIR}"
echo "========================================================"

# 遍历 data/topic_meta 下所有的 csv 文件
for meta_path in ${META_DIR}/*.csv; do
    # 获取文件名 (e.g., gate_01_stats.csv)
    meta_filename=$(basename "$meta_path")
    
    # 解析 Bag 的基础名称
    # 1. 去掉 .csv 后缀 -> gate_01_stats
    bag_name_base="${meta_filename%.csv}"
    # 2. 去掉可能的 _stats 后缀 -> gate_01 (如果不含 _stats 则保持原样)
    bag_name_base="${bag_name_base%_stats}"
    
    # 构造 Bag 文件路径和输出目录路径
    bag_file="${DATASET_DIR}/${bag_name_base}.bag"
    output_dir="${DATASET_DIR}/${bag_name_base}_bench_bin"
    
    echo ""
    echo "[Target]: ${bag_name_base}"
    
    # 1. 检查 Bag 文件是否存在
    if [ ! -f "$bag_file" ]; then
        echo "  [SKIP] Bag file not found: ${bag_file}"
        continue
    fi
    
    # 2. 检查输出目录是否已经生成过 (可选：如果想强制重新生成，可以注释掉这块)
    if [ -d "$output_dir" ] && [ "$(ls -A $output_dir)" ]; then
        echo "  [INFO] Output directory exists: ${output_dir}. Overwriting..."
        # rm -rf "$output_dir" # 如果需要先清空，取消注释这行
    fi

    # 3. 执行转换
    echo "  [RUN] Converting..."
    echo "        Input:  $bag_file"
    echo "        Meta:   $meta_path"
    echo "        Output: $output_dir"
    
    python3 "$SCRIPT_PATH" \
        --bag "$bag_file" \
        --meta "$meta_path" \
        --output "$output_dir"
        
    echo "  [DONE] Success!"
done

echo ""
echo "========================================================"
echo "Batch conversion complete!"