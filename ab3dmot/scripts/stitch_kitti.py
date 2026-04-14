#!/usr/bin/env python3
"""Stitch (loop) a KITTI tracking label file N times to create a stress-test dataset.

Usage:
    python3 stitch_kitti.py <input.txt> <output.txt> [num_loops]

Each loop iteration offsets frame_id and track_id so there are no collisions.
All other columns (type, truncation, occlusion, bbox, 3D info) stay unchanged.
"""

import sys
import os


def stitch(input_path: str, output_path: str, num_loops: int = 100) -> None:
    with open(input_path, "r") as f:
        lines = f.readlines()

    if not lines:
        print(f"[!] Empty input file: {input_path}", file=sys.stderr)
        sys.exit(1)

    # Parse frame_id (col 0) and track_id (col 1) to find max values
    max_frame = -1
    max_track = -1
    parsed = []
    for line in lines:
        parts = line.rstrip("\n").split(" ")
        frame_id = int(parts[0])
        track_id = int(parts[1])
        if frame_id > max_frame:
            max_frame = frame_id
        if track_id > max_track:
            max_track = track_id
        parsed.append((frame_id, track_id, parts))

    frame_stride = max_frame + 1
    track_stride = max_track + 1

    os.makedirs(os.path.dirname(output_path) or ".", exist_ok=True)

    total_lines = len(parsed) * num_loops
    print(f"[stitch] {input_path} -> {output_path}")
    print(f"  Original: {len(parsed)} lines, max_frame={max_frame}, max_track={max_track}")
    print(f"  Loops: {num_loops}, output lines: {total_lines}")
    print(f"  Output frames: 0..{frame_stride * num_loops - 1}")

    with open(output_path, "w") as out:
        for i in range(num_loops):
            frame_offset = i * frame_stride
            track_offset = i * track_stride
            for orig_frame, orig_track, parts in parsed:
                new_frame = orig_frame + frame_offset
                new_track = orig_track + track_offset
                parts_copy = list(parts)
                parts_copy[0] = str(new_frame)
                parts_copy[1] = str(new_track)
                out.write(" ".join(parts_copy) + "\n")

    print(f"  Done. Output size: {os.path.getsize(output_path) / 1024 / 1024:.1f} MB")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <input.txt> <output.txt> [num_loops]",
              file=sys.stderr)
        sys.exit(1)

    inp = sys.argv[1]
    outp = sys.argv[2]
    loops = int(sys.argv[3]) if len(sys.argv) > 3 else 100
    stitch(inp, outp, loops)
