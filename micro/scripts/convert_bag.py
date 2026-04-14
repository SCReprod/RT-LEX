#!/usr/bin/env python3
import argparse
import csv
import os
import struct
import pathlib
import numpy as np
from tqdm import tqdm

# 使用正确的库导入
from rosbags.rosbag1 import Reader
from rosbags.typesys import get_typestore, Stores

def load_metadata(csv_path):
    """加载 CSV 元数据，返回 {topic: (is_fixed, fixed_size)}"""
    meta = {}
    if not csv_path or not os.path.exists(csv_path):
        return meta
        
    try:
        with open(csv_path, newline="", encoding="utf-8") as f:
            reader = csv.reader(f)
            header = next(reader, None)
            for row in reader:
                if len(row) < 7: continue
                topic = row[0].strip()
                # Pattern 在第 2 列 (0-based)
                pattern = row[2].strip().upper()
                is_fixed = (pattern == "FIXED")
                # AvgSize 在第 5 列
                try:
                    fixed_size = int(float(row[5])) if is_fixed else 0
                except:
                    fixed_size = 0
                meta[topic] = (is_fixed, fixed_size)
    except Exception as e:
        print(f"[Warning] Failed to load metadata: {e}")
    return meta

def open_topic_file(base_dir, topic, meta):
    """创建二进制文件并写入头部"""
    safe_name = topic.replace("/", "_")
    if safe_name.startswith("_"):
        safe_name = safe_name[1:] # 去掉开头的 _
        
    path = base_dir / f"{safe_name}.bin"
    
    # 获取元数据，默认为变长
    is_fixed, fixed_size = meta.get(topic, (False, 0))

    f = open(path, "wb+")
    
    # === 写入文件头 ===
    # 格式: NameLen(4) | Name(N) | IsFixed(1) | FixedSize(4) | Count(8)
    name_bytes = topic.encode("utf-8")
    name_len = len(name_bytes)
    
    # Count 初始填 0，最后回填
    # <I = uint32, B = uint8, Q = uint64
    header = struct.pack("<I", name_len) + name_bytes + struct.pack("<BIQ", int(is_fixed), fixed_size, 0)
    f.write(header)
    
    return f, name_len

def rewrite_count(f, name_len, count):
    """回填消息总数"""
    # Count 的偏移量 = 4 (NameLen) + NameLen + 1 (IsFixed) + 4 (FixedSize)
    offset = 4 + name_len + 1 + 4
    f.seek(offset)
    f.write(struct.pack("<Q", count))
    f.flush()

def get_timestamp_ns_safe(msg):
    """
    暴力尝试提取 header.stamp。
    适配 ROS1/ROS2 混杂的对象结构。
    """
    try:
        # 尝试标准路径
        if hasattr(msg, 'header'):
            h = msg.header
            return h.stamp.sec * 1_000_000_000 + h.stamp.nanosec
    except:
        pass
    return None

def convert(bag_path, meta_csv, output_dir):
    out_dir = pathlib.Path(output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    
    # 1. 加载元数据
    meta = load_metadata(meta_csv)
    print(f"[*] Loaded metadata for {len(meta)} topics from {meta_csv}")
    
    writers = {}
    name_lens = {}
    counts = {}
    
    # 2. 初始化 Typestore (用于尝试提取时间戳，虽然 Benchmark 主要用 Bag Time)
    typestore = get_typestore(Stores.LATEST)
    
    with Reader(bag_path) as reader:
        print(f"[*] Reading bag: {bag_path}")
        
        # 过滤: 只处理在 CSV 中存在的 Topic
        connections = [x for x in reader.connections if x.topic in meta]
        
        if not connections:
            print("[!] Warning: No matching topics found in bag based on metadata CSV.")
            return

        for conn, timestamp, rawdata in tqdm(reader.messages(connections=connections), total=reader.message_count):
            topic = conn.topic
            
            # 初始化文件写入器
            if topic not in writers:
                writers[topic], name_len = open_topic_file(out_dir, topic, meta)
                name_lens[topic] = name_len
                counts[topic] = 0
            
            # --- 核心数据写入 ---
            # 格式: [Timestamp(8)] [Len(4)] [Payload(N)]
            
            # 优先使用 Bag 的录制时间 (timestamp)，因为它是最稳健的
            # 如果需要 Header 时间，可以在这里反序列化，但为了 Benchmark 稳定性，
            # 且 ae.py 分析显示很多 Topic 只能用 Bag Time，所以这里统一用 Bag Time。
            ts_to_write = timestamp
            
            writers[topic].write(struct.pack("<Q", ts_to_write))
            writers[topic].write(struct.pack("<I", len(rawdata)))
            writers[topic].write(rawdata)
            
            counts[topic] += 1
            
    # 3. 收尾工作
    total_msgs = 0
    for topic, f in writers.items():
        rewrite_count(f, name_lens[topic], counts[topic])
        f.close()
        total_msgs += counts[topic]
        
    print(f"[*] Done! Converted {total_msgs} messages to {output_dir}")

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--bag", required=True)
    parser.add_argument("--meta", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    
    convert(args.bag, args.meta, args.output)