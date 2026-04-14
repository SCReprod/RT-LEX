#!/usr/bin/env python3
"""
eval_map_quality.py — Evaluate the geometric quality of a merged 3D point cloud
against a ground truth point cloud using Open3D.

Metrics computed:
  1. Chamfer Distance (m): mean bidirectional nearest-neighbor distance.
  2. F-score (%): precision-recall at a given distance threshold.

Ground Truth construction:
  If no pre-built GT point cloud is available, this script can build one
  from the S3E dataset by accumulating LiDAR scans using GT trajectories.

Usage:
    python3 eval_map_quality.py \
        --estimated <merged_map.ply> \
        --gt_cloud <gt_cloud.ply> \
        --threshold 0.10 \
        --output <results.csv>

  OR (build GT from S3E data):
    python3 eval_map_quality.py \
        --estimated <merged_map.ply> \
        --s3e_db3 <path.db3> \
        --gt_traj_dir <dir_with_alpha_gt.txt_etc> \
        --threshold 0.10 \
        --output <results.csv>
"""

import argparse
import csv
import os
import sys
from typing import Dict

import numpy as np

try:
    import open3d as o3d
except ImportError:
    print("[!] open3d not installed. Install via: pip install open3d")
    sys.exit(1)


def load_point_cloud(path: str) -> o3d.geometry.PointCloud:
    """Load a point cloud from PLY or PCD file."""
    pcd = o3d.io.read_point_cloud(path)
    if pcd.is_empty():
        raise RuntimeError(f"Empty or invalid point cloud: {path}")
    print(f"  Loaded {path}: {len(pcd.points)} points")
    return pcd


def sanitize_cloud(pcd: o3d.geometry.PointCloud, max_radius: float = 2000.0) -> o3d.geometry.PointCloud:
    """Remove non-finite and outlier points by distance from the median center."""
    pts = np.asarray(pcd.points)
    if pts.size == 0:
        return pcd
    # Remove non-finite
    mask = np.all(np.isfinite(pts), axis=1)
    pts_fin = pts[mask]
    if len(pts_fin) == 0:
        return pcd
    # Keep only points within max_radius of the median center
    median = np.median(pts_fin, axis=0)
    dist = np.linalg.norm(pts_fin - median, axis=1)
    inlier = dist < max_radius
    pts_clean = pts_fin[inlier]
    if len(pts_clean) == len(pts):
        return pcd
    out = o3d.geometry.PointCloud()
    out.points = o3d.utility.Vector3dVector(pts_clean)
    print(f"  Sanitized cloud: {len(pts)} -> {len(out.points)} points (median±{max_radius}m)")
    return out


def compute_chamfer_distance(
    est: o3d.geometry.PointCloud,
    gt: o3d.geometry.PointCloud,
) -> float:
    """Compute the symmetric Chamfer Distance (mean of both directions)."""
    # est → gt
    dist_est2gt = np.asarray(est.compute_point_cloud_distance(gt))
    # gt → est
    dist_gt2est = np.asarray(gt.compute_point_cloud_distance(est))

    chamfer = (np.mean(dist_est2gt) + np.mean(dist_gt2est)) / 2.0
    return chamfer


def compute_fscore(
    est: o3d.geometry.PointCloud,
    gt: o3d.geometry.PointCloud,
    threshold: float = 0.10,
) -> tuple:
    """
    Compute F-score at a given distance threshold.
    Returns: (precision, recall, f_score) all in [0, 1].
    """
    dist_est2gt = np.asarray(est.compute_point_cloud_distance(gt))
    dist_gt2est = np.asarray(gt.compute_point_cloud_distance(est))

    # Precision: fraction of estimated points within threshold of GT
    precision = np.mean(dist_est2gt < threshold)
    # Recall: fraction of GT points within threshold of estimated
    recall = np.mean(dist_gt2est < threshold)

    if precision + recall < 1e-12:
        f_score = 0.0
    else:
        f_score = 2.0 * precision * recall / (precision + recall)

    return precision, recall, f_score


def _compute_fpfh(pcd: o3d.geometry.PointCloud, voxel: float):
    """Downsample, estimate normals, compute FPFH features."""
    down = pcd.voxel_down_sample(voxel)
    down.estimate_normals(
        o3d.geometry.KDTreeSearchParamHybrid(radius=voxel * 2, max_nn=30)
    )
    fpfh = o3d.pipelines.registration.compute_fpfh_feature(
        down,
        o3d.geometry.KDTreeSearchParamHybrid(radius=voxel * 5, max_nn=50),
    )
    return down, fpfh


def _run_icp(source, target, voxel, max_dist, init_T):
    """Run point-to-plane ICP on downsampled clouds."""
    src_d = source.voxel_down_sample(voxel)
    tgt_d = target.voxel_down_sample(voxel)
    src_d.estimate_normals(o3d.geometry.KDTreeSearchParamHybrid(radius=voxel * 3, max_nn=30))
    tgt_d.estimate_normals(o3d.geometry.KDTreeSearchParamHybrid(radius=voxel * 3, max_nn=30))
    return o3d.pipelines.registration.registration_icp(
        src_d, tgt_d, max_dist, init_T,
        o3d.pipelines.registration.TransformationEstimationPointToPlane(),
        o3d.pipelines.registration.ICPConvergenceCriteria(max_iteration=100),
    )


def align_clouds(
    est: o3d.geometry.PointCloud,
    gt: o3d.geometry.PointCloud,
    voxel_global: float = 5.0,
) -> o3d.geometry.PointCloud:
    """
    Registration pipeline:
      1. Center both clouds at origin (improves ICP numerical stability).
      2. Multi-resolution ICP in the centered frame.
      3. If ICP fails, FPFH + RANSAC fallback.
      4. Compose final transform to map est → GT world frame.
    Returns the estimated cloud transformed into the GT frame.
    """
    # --- Step A: center both clouds at origin ---
    est_pts = np.asarray(est.points)
    gt_pts = np.asarray(gt.points)
    est_median = np.median(est_pts, axis=0)
    gt_median = np.median(gt_pts, axis=0)

    est_centered = o3d.geometry.PointCloud()
    est_centered.points = o3d.utility.Vector3dVector(est_pts - est_median)
    gt_centered = o3d.geometry.PointCloud()
    gt_centered.points = o3d.utility.Vector3dVector(gt_pts - gt_median)
    print(f"  Est median: {est_median}, GT median: {gt_median}")
    print(f"  Est→GT shift: {np.linalg.norm(gt_median - est_median):.1f}m")

    # --- Step B: multi-resolution ICP in centered frame ---
    icp_stages = [
        (5.0, 50.0),
        (3.0, 30.0),
        (2.0, 15.0),
        (1.0, 8.0),
        (0.5, 5.0),
        (0.3, 3.0),
    ]

    T_current = np.eye(4)
    best_fitness = 0.0
    for voxel, max_dist in icp_stages:
        icp = _run_icp(est_centered, gt_centered, voxel, max_dist, T_current)
        print(f"  ICP voxel={voxel}m dist={max_dist}m -> fitness={icp.fitness:.4f} RMSE={icp.inlier_rmse:.4f}")
        if icp.fitness > 0.01:
            T_current = icp.transformation
            best_fitness = icp.fitness
        else:
            break

    if best_fitness >= 0.15:
        print(f"  Multi-res ICP converged (fitness={best_fitness:.4f})")
    else:
        # Fall back to FPFH + RANSAC in centered frame
        print("  Low ICP fitness — running FPFH + RANSAC...")
        est_fpfh_down, est_feat = _compute_fpfh(est_centered, voxel_global)
        gt_fpfh_down, gt_feat = _compute_fpfh(gt_centered, voxel_global)
        print(f"  FPFH clouds: est={len(est_fpfh_down.points)}, gt={len(gt_fpfh_down.points)}")

        ransac_result = o3d.pipelines.registration.registration_ransac_based_on_feature_matching(
            est_fpfh_down,
            gt_fpfh_down,
            est_feat,
            gt_feat,
            mutual_filter=True,
            max_correspondence_distance=voxel_global * 2,
            estimation_method=o3d.pipelines.registration.TransformationEstimationPointToPoint(False),
            ransac_n=3,
            checkers=[
                o3d.pipelines.registration.CorrespondenceCheckerBasedOnEdgeLength(0.9),
                o3d.pipelines.registration.CorrespondenceCheckerBasedOnDistance(voxel_global * 2),
            ],
            criteria=o3d.pipelines.registration.RANSACConvergenceCriteria(4000000, 500),
        )
        print(f"  RANSAC fitness: {ransac_result.fitness:.4f}, RMSE: {ransac_result.inlier_rmse:.4f}")

        # Refine with ICP
        refine_stages = [(1.0, 5.0), (0.3, 2.0)]
        T_current = ransac_result.transformation
        for voxel, max_dist in refine_stages:
            icp = _run_icp(est_centered, gt_centered, voxel, max_dist, T_current)
            print(f"  Refine ICP voxel={voxel}m -> fitness={icp.fitness:.4f} RMSE={icp.inlier_rmse:.4f}")
            if icp.fitness > 0.01:
                T_current = icp.transformation

    # Compose: est_world = gt_median + T_current @ (est_pts - est_median)
    T_to_center = np.eye(4)
    T_to_center[:3, 3] = -est_median
    T_from_center = np.eye(4)
    T_from_center[:3, 3] = gt_median
    T_final = T_from_center @ T_current @ T_to_center

    est_aligned = o3d.geometry.PointCloud(est)
    est_aligned.transform(T_final)
    return est_aligned


def build_gt_cloud_from_s3e(
    db3_path: str,
    gt_traj_dir: str,
    robots: list = None,
    voxel_size: float = 0.10,
    scan_stride: int = 5,
    max_voxels: int = 5_000_000,
) -> o3d.geometry.PointCloud:
    """
    Build ground truth point cloud by accumulating LiDAR scans
    transformed with GT poses from S3E.
    """
    import sqlite3
    import struct

    if robots is None:
        robots = ["alpha", "bob", "carol"]

    # Memory-bounded voxel map: keep one point per voxel key.
    # This avoids storing every raw point from every scan in RAM.
    voxel_points: Dict[int, np.ndarray] = {}

    if scan_stride < 1:
        scan_stride = 1
    if max_voxels < 1000:
        max_voxels = 1000

    def voxel_key_pack(pts: np.ndarray, vs: float) -> np.ndarray:
        q = np.floor(pts / vs).astype(np.int64)
        # Bias + mask each axis into 21 bits, then pack into one int64 key.
        bias = 1 << 20
        mask = (1 << 21) - 1
        qx = (q[:, 0] + bias) & mask
        qy = (q[:, 1] + bias) & mask
        qz = (q[:, 2] + bias) & mask
        return (qx << 42) | (qy << 21) | qz

    for robot in robots:
        gt_file = os.path.join(gt_traj_dir, f"{robot}_gt.txt")
        if not os.path.exists(gt_file):
            print(f"  [!] GT trajectory not found: {gt_file}, skipping {robot}")
            continue

        # Load GT trajectory (TUM format: ts tx ty tz qx qy qz qw)
        poses = {}
        with open(gt_file, "r") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                parts = line.split()
                if len(parts) < 8:
                    continue
                ts = float(parts[0])
                tx, ty, tz = float(parts[1]), float(parts[2]), float(parts[3])
                qx, qy, qz, qw = (
                    float(parts[4]),
                    float(parts[5]),
                    float(parts[6]),
                    float(parts[7]),
                )
                poses[ts] = (tx, ty, tz, qx, qy, qz, qw)

        if not poses:
            continue

        gt_times = sorted(poses.keys())
        print(f"  {robot}: {len(gt_times)} GT poses loaded")

        # Read LiDAR scans from db3
        robot_cap = robot.capitalize()
        topic_name = f"/{robot_cap}/velodyne_points"

        conn = sqlite3.connect(f"file:{db3_path}?mode=ro", uri=True)
        cur = conn.cursor()

        # Find topic ID
        cur.execute("SELECT id FROM topics WHERE name = ?", (topic_name,))
        row = cur.fetchone()
        if not row:
            print(f"  [!] Topic {topic_name} not found in db3, skipping")
            conn.close()
            continue

        topic_id = row[0]
        cur.execute(
            "SELECT timestamp, data FROM messages WHERE topic_id = ? ORDER BY timestamp",
            (topic_id,),
        )

        scan_count = 0
        kept_scan_count = 0
        for msg_row in cur:
            ts_ns, data = msg_row
            ts_sec = ts_ns / 1e9

            scan_count += 1
            if (scan_count - 1) % scan_stride != 0:
                continue

            # Find nearest GT pose
            idx = np.searchsorted(gt_times, ts_sec)
            if idx >= len(gt_times):
                idx = len(gt_times) - 1
            if idx > 0 and abs(gt_times[idx - 1] - ts_sec) < abs(
                gt_times[idx] - ts_sec
            ):
                idx = idx - 1
            nearest_ts = gt_times[idx]

            # Skip if GT is too far in time (> 0.1s)
            if abs(nearest_ts - ts_sec) > 0.1:
                continue

            pose_data = poses[nearest_ts]
            tx, ty, tz, qx, qy, qz, qw = pose_data

            # Build 4x4 transform from quaternion + translation
            T = _quat_to_matrix(tx, ty, tz, qx, qy, qz, qw)

            # Parse point cloud from CDR data
            pts = _parse_velodyne_simple(bytes(data))
            if len(pts) == 0:
                continue

            # Transform to world frame
            pts_h = np.hstack([pts, np.ones((len(pts), 1))])
            pts_world = (T @ pts_h.T).T[:, :3]
            # Defensive filter to avoid NaN/Inf values propagating into voxel packing.
            finite_mask = np.all(np.isfinite(pts_world), axis=1)
            pts_world = pts_world[finite_mask]
            if len(pts_world) == 0:
                continue

            keys = voxel_key_pack(pts_world, voxel_size)

            # Keep one representative point per voxel.
            # De-duplicate within this scan first.
            uniq_keys, uniq_idx = np.unique(keys, return_index=True)
            for k, idx_pt in zip(uniq_keys.tolist(), uniq_idx.tolist()):
                if len(voxel_points) >= max_voxels:
                    break
                if k not in voxel_points:
                    voxel_points[k] = pts_world[idx_pt]

            if len(voxel_points) >= max_voxels:
                print(f"  [cap] Reached max_voxels={max_voxels}, stopping GT accumulation early")
                break

            kept_scan_count += 1

            if kept_scan_count % 100 == 0:
                print(
                    f"    {robot}: kept={kept_scan_count} scans, "
                    f"voxels={len(voxel_points)}"
                )

        conn.close()
        print(
            f"  {robot}: total_scans={scan_count}, "
            f"used_scans={kept_scan_count}, voxels={len(voxel_points)}"
        )

    if not voxel_points:
        raise RuntimeError("No point cloud data could be extracted for GT")

    all_points = np.vstack(list(voxel_points.values()))
    pcd = o3d.geometry.PointCloud()
    pcd.points = o3d.utility.Vector3dVector(all_points)

    print(
        f"  GT cloud: {len(pcd.points)} points "
        f"(voxel={voxel_size}m, stride={scan_stride}, cap={max_voxels})"
    )
    return pcd


def _quat_to_matrix(tx, ty, tz, qx, qy, qz, qw):
    """Convert quaternion + translation to 4x4 matrix."""
    T = np.eye(4)
    T[0, 3], T[1, 3], T[2, 3] = tx, ty, tz

    # Rotation from quaternion
    x2, y2, z2 = qx * 2, qy * 2, qz * 2
    xx, xy, xz = qx * x2, qx * y2, qx * z2
    yy, yz, zz = qy * y2, qy * z2, qz * z2
    wx, wy, wz = qw * x2, qw * y2, qw * z2

    T[0, 0] = 1 - (yy + zz)
    T[0, 1] = xy - wz
    T[0, 2] = xz + wy
    T[1, 0] = xy + wz
    T[1, 1] = 1 - (xx + zz)
    T[1, 2] = yz - wx
    T[2, 0] = xz - wy
    T[2, 1] = yz + wx
    T[2, 2] = 1 - (xx + yy)

    return T


def _parse_velodyne_simple(data: bytes) -> np.ndarray:
    """
    Simple parser for CDR-encoded PointCloud2.
    Tries to extract XYZ float32 data from the raw CDR payload.
    """
    if len(data) < 40:
        return np.array([]).reshape(0, 3)

    # Skip CDR header (4 bytes)
    buf = data[4:]

    # Heuristic: find the large data blob near the end
    # PointCloud2 data section is a CDR sequence: u32 length + raw bytes
    for point_step in [16, 32, 48, 12, 24]:
        for off in range(32, min(len(buf) - 4, 300)):
            if off + 4 > len(buf):
                break
            seq_len = int.from_bytes(buf[off : off + 4], "little")
            if seq_len == 0 or seq_len > len(buf) - off - 4:
                continue
            if seq_len % point_step != 0:
                continue
            after = len(buf) - off - 4 - seq_len
            if after > 8:
                continue

            n_points = seq_len // point_step
            if n_points < 10 or n_points > 500000:
                continue

            cloud_data = buf[off + 4 : off + 4 + seq_len]
            pts = np.frombuffer(cloud_data, dtype=np.float32).reshape(-1, point_step // 4)
            xyz = pts[:, :3].copy()

            # Filter invalid points
            valid = np.all(np.isfinite(xyz), axis=1)
            xyz = xyz[valid]

            if len(xyz) >= 10:
                return xyz

    return np.array([]).reshape(0, 3)


def main():
    parser = argparse.ArgumentParser(
        description="Evaluate merged 3D map quality (Chamfer Distance + F-score)"
    )
    parser.add_argument("--estimated", required=True, help="Path to estimated merged map (PLY/PCD)")
    parser.add_argument("--gt_cloud", help="Path to pre-built GT point cloud (PLY/PCD)")
    parser.add_argument("--s3e_db3", help="Path to S3E .db3 file (to build GT on-the-fly)")
    parser.add_argument("--gt_traj_dir", help="Directory containing {robot}_gt.txt files")
    parser.add_argument("--threshold", type=float, default=0.10, help="F-score distance threshold (m)")
    parser.add_argument("--output", default="", help="Output CSV path for results")
    parser.add_argument("--no-align", action="store_true", help="Skip ICP alignment")
    parser.add_argument("--dataset", default="unknown", help="Dataset name for CSV")
    parser.add_argument("--backend", default="unknown", help="Backend name for CSV")
    parser.add_argument("--gt_voxel", type=float, default=0.10, help="Voxel size (m) for GT construction")
    parser.add_argument("--gt_scan_stride", type=int, default=5, help="Use every Nth LiDAR scan for GT construction")
    parser.add_argument("--gt_max_voxels", type=int, default=5000000, help="Maximum GT voxel points to keep")
    parser.add_argument("--eval_voxel", type=float, default=0.20, help="Voxel size (m) for evaluation downsampling")

    args = parser.parse_args()

    # Load estimated point cloud
    print("[eval] Loading estimated map...")
    est_cloud = sanitize_cloud(load_point_cloud(args.estimated), max_radius=1000.0)

    # Load or build GT point cloud
    print("[eval] Preparing ground truth...")
    if args.gt_cloud and os.path.exists(args.gt_cloud):
        gt_cloud = sanitize_cloud(load_point_cloud(args.gt_cloud), max_radius=50000.0)
    elif args.s3e_db3 and args.gt_traj_dir:
        gt_cloud = sanitize_cloud(build_gt_cloud_from_s3e(
            args.s3e_db3,
            args.gt_traj_dir,
            voxel_size=args.gt_voxel,
            scan_stride=args.gt_scan_stride,
            max_voxels=args.gt_max_voxels,
        ), max_radius=50000.0)
        # Cache the GT cloud
        gt_cache = os.path.join(
            os.path.dirname(args.estimated), "gt_cloud_cache.ply"
        )
        o3d.io.write_point_cloud(gt_cache, gt_cloud)
        print(f"  GT cloud cached to {gt_cache}")
    else:
        print("[!] Must provide either --gt_cloud or (--s3e_db3 + --gt_traj_dir)")
        sys.exit(1)

    # Align estimated cloud to GT frame
    if not args.no_align:
        print("[eval] Aligning estimated map to ground truth...")
        est_cloud = align_clouds(est_cloud, gt_cloud)

    # Downsample both for evaluation
    voxel_size = max(args.eval_voxel, 0.05)
    est_down = sanitize_cloud(est_cloud).voxel_down_sample(voxel_size)
    gt_down = sanitize_cloud(gt_cloud).voxel_down_sample(voxel_size)
    print(f"  After {voxel_size}m voxel downsample: est={len(est_down.points)}, gt={len(gt_down.points)}")

    # Compute metrics
    est_count = len(est_down.points)
    gt_count = len(gt_down.points)

    print("[eval] Computing Chamfer Distance...")
    chamfer = compute_chamfer_distance(est_down, gt_down)

    print(f"[eval] Computing F-score (threshold={args.threshold}m)...")
    precision, recall, f_score = compute_fscore(est_down, gt_down, args.threshold)

    # Completeness penalty: a very sparse estimated cloud can achieve high
    # precision (few points, all close to GT) while recall stays moderate.
    # Penalize recall proportionally to the fraction of the GT space that
    # the estimated cloud *could* cover, clamped to [0, 1].
    completeness = min(1.0, est_count / max(gt_count, 1))
    recall_penalized = recall * completeness
    if precision + recall_penalized < 1e-12:
        f_score_penalized = 0.0
    else:
        f_score_penalized = 2.0 * precision * recall_penalized / (precision + recall_penalized)

    print(f"\n[eval] === Map Quality Results ===")
    print(f"  Chamfer Distance (m) : {chamfer:.6f}")
    print(f"  F-score (%)          : {f_score * 100:.2f}")
    print(f"  F-score penalized (%): {f_score_penalized * 100:.2f}")
    print(f"  Precision (%)        : {precision * 100:.2f}")
    print(f"  Recall (%)           : {recall * 100:.2f}")
    print(f"  Recall penalized (%) : {recall_penalized * 100:.2f}")
    print(f"  Completeness ratio   : {completeness:.4f}")
    print(f"  Est points           : {est_count}")
    print(f"  GT points            : {gt_count}")

    # Write results to CSV
    if args.output:
        write_header = not os.path.exists(args.output)
        with open(args.output, "a", newline="") as f:
            writer = csv.writer(f)
            if write_header:
                writer.writerow([
                    "Dataset", "Mode", "Chamfer_Dist_m", "F_Score_%",
                    "F_Score_Penalized_%", "Precision_%", "Recall_%",
                    "Recall_Penalized_%", "Completeness",
                    "Est_Points", "GT_Points",
                ])
            writer.writerow([
                args.dataset,
                args.backend,
                f"{chamfer:.6f}",
                f"{f_score * 100:.2f}",
                f"{f_score_penalized * 100:.2f}",
                f"{precision * 100:.2f}",
                f"{recall * 100:.2f}",
                f"{recall_penalized * 100:.2f}",
                f"{completeness:.4f}",
                est_count,
                gt_count,
            ])
        print(f"  Results appended to {args.output}")


if __name__ == "__main__":
    main()
