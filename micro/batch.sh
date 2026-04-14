#!/bin/bash
# 注意：不使用 set -e，防止某个引擎在某个数据集上挂了导致整个脚本中断
# set -e 

# === 配置 ===
DATASET_ROOT="${DATASET_DIR:-./data}/M2DGR_dataset"
TEMP_OUT_BASE="${TEMP_DIR:-/tmp/rtlex_ae_temp}/micro_tmp"

# 定义要跑的 Baseline 引擎列表
# 选项: rocksdb, mcap, rosbag, rosfs, sqlite
# ENGINES=("rocksdb" "mcap" "rosbag" "rosfs" "sqlite")
ENGINES=("rocksdb")

# 确保 benchmark 脚本可执行
chmod +x ./run_benchmark.sh

echo "==========================================="
echo "Batch Running Baselines: ${ENGINES[*]}"
echo "==========================================="

for engine in "${ENGINES[@]}"; do
    echo ""
    echo "#######################################################"
    echo "### SWITCHING ENGINE: $engine"
    echo "#######################################################"
    
    # 针对每个引擎，遍历所有数据集
    for dataset_path in "${DATASET_ROOT}"/*_bench_bin; do
        if [ ! -d "$dataset_path" ]; then continue; fi

        dataset_name=$(basename "$dataset_path")
        
        # 为不同引擎使用不同的临时目录，防止文件锁冲突（虽然是串行跑，安全第一）
        CURRENT_TEMP_OUT="${TEMP_OUT_BASE}_${engine}"

        echo ">>> [START] Engine: $engine | Dataset: $dataset_name"
        
        ./run_benchmark.sh \
            --engine "$engine" \
            --dataset "$dataset_path" \
            --output "$CURRENT_TEMP_OUT"
        
        # 检查上一条命令是否成功
        if [ $? -eq 0 ]; then
            echo ">>> [DONE] Success: $engine on $dataset_name"
        else
            echo ">>> [FAIL] Error: $engine failed on $dataset_name"
        fi
        
        sleep 1
    done
done

echo ""
echo "All Baseline benchmarks completed!"