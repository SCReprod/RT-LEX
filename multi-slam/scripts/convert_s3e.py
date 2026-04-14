#!/usr/bin/env python3
"""
convert_s3e.py — Convert S3E .db3 (ROS2 bag SQLite3) to binary files
matching the EurocReader format used by multi_slam_bench.

Usage:
    python3 convert_s3e.py <db3_path> <output_dir>

Example:
    python3 convert_s3e.py \
        ${DATASET_DIR:-./data}/s3e_dataset/S3Ev2/S3E_Campus_Road_3/S3E_Campus_Road_3.db3 \
        /tmp/rtlex_ae_temp/multi_slam_output/S3E_Campus_Road_3_converted

Binary file format (per topic):
  Header:  NameLen(u32) | Name(N bytes) | IsFixed(u8) | FixedSize(u32) | Count(u64)
  Records: [ Timestamp(u64) | PayloadLen(u32) | Payload(...) ] × Count
"""

import os
import sys
import struct
import sqlite3
from collections import defaultdict

# Topics we care about for multi-robot SLAM benchmark
WANTED_PREFIXES = [
    "/Alpha/", "/Bob/", "/Carol/"
]

WANTED_TOPIC_SUFFIXES = [
    "correct_imu",       # IMU data
    "velodyne_points",   # LiDAR point cloud
    "fix",               # GPS
    "heading",           # Heading quaternion
    "imu/data",          # Raw IMU
]

# Fixed-size heuristic: IMU and GPS are approximately fixed, LiDAR varies
FIXED_TOPICS = {"correct_imu", "fix", "heading", "imu/data"}


def is_wanted_topic(topic_name: str) -> bool:
    """Check if a topic matches our filter criteria."""
    if not any(topic_name.startswith(p) for p in WANTED_PREFIXES):
        return False
    return any(topic_name.endswith(s) for s in WANTED_TOPIC_SUFFIXES)


def main():
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <db3_path> <output_dir>")
        sys.exit(1)

    db3_path = sys.argv[1]
    output_dir = sys.argv[2]

    if not os.path.exists(db3_path):
        print(f"[!] DB3 file not found: {db3_path}")
        sys.exit(1)

    os.makedirs(output_dir, exist_ok=True)

    print(f"[convert_s3e] Opening: {db3_path}")
    conn = sqlite3.connect(f"file:{db3_path}?mode=ro", uri=True)
    cursor = conn.cursor()

    # Read topic metadata
    cursor.execute("SELECT id, name, type, serialization_format FROM topics")
    topics = {}
    for row in cursor.fetchall():
        tid, name, msg_type, fmt = row
        if is_wanted_topic(name):
            topics[tid] = {
                "name": name,
                "type": msg_type,
                "format": fmt,
            }
            print(f"  Topic {tid}: {name} ({msg_type}, {fmt})")

    if not topics:
        print("[!] No matching topics found in the database.")
        conn.close()
        sys.exit(1)

    # Count messages per topic
    topic_counts = {}
    for tid in topics:
        cursor.execute("SELECT COUNT(*) FROM messages WHERE topic_id = ?", (tid,))
        count = cursor.fetchone()[0]
        topic_counts[tid] = count
        print(f"    {topics[tid]['name']}: {count} messages")

    # Extract and write binary files per topic
    for tid, info in topics.items():
        topic_name = info["name"]
        count = topic_counts[tid]
        if count == 0:
            continue

        # Sanitize topic name for filename: /Alpha/correct_imu -> Alpha_correct_imu
        safe_name = topic_name.strip("/").replace("/", "_")
        out_path = os.path.join(output_dir, f"{safe_name}.bin")

        print(f"[convert_s3e] Writing {out_path} ({count} messages)...")

        # Determine if fixed-size
        suffix = topic_name.rsplit("/", 1)[-1] if "/" in topic_name else topic_name
        is_fixed = suffix in FIXED_TOPICS

        # First pass: determine fixed_size if applicable
        fixed_size = 0
        if is_fixed:
            cursor.execute(
                "SELECT data FROM messages WHERE topic_id = ? LIMIT 1", (tid,)
            )
            sample = cursor.fetchone()[0]
            fixed_size = len(sample)

        # Write binary file
        with open(out_path, "wb") as f:
            # Header
            name_bytes = topic_name.encode("utf-8")
            f.write(struct.pack("<I", len(name_bytes)))
            f.write(name_bytes)
            f.write(struct.pack("<B", 1 if is_fixed else 0))
            f.write(struct.pack("<I", fixed_size))
            f.write(struct.pack("<Q", count))

            # Records (sorted by timestamp)
            cursor.execute(
                "SELECT timestamp, data FROM messages "
                "WHERE topic_id = ? ORDER BY timestamp ASC",
                (tid,),
            )

            written = 0
            for row in cursor:
                timestamp_ns, data = row
                payload = bytes(data)
                f.write(struct.pack("<Q", timestamp_ns))
                f.write(struct.pack("<I", len(payload)))
                f.write(payload)
                written += 1
                if written % 10000 == 0:
                    print(f"    {written}/{count}...", end="\r")

            print(f"    {written}/{count} done.     ")

    conn.close()
    print(f"[convert_s3e] All topics written to {output_dir}")


if __name__ == "__main__":
    main()
