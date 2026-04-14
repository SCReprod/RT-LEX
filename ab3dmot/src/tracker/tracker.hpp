#pragma once
// ---------------------------------------------------------------------------
// AB3DMOT Tracker — lightweight C++ port.
//
// - Constant Velocity 3D Kalman Filter (10-D state)
// - Euclidean distance association + Hungarian matching
// - Track birth / death management
// ---------------------------------------------------------------------------

#include "tracker/kalman_filter.hpp"
#include "tracker/hungarian.hpp"
#include "core/types.hpp"

#include <cmath>
#include <unordered_set>
#include <vector>

namespace ab3dmot_bench {

struct Track {
    int                id;
    KalmanFilter3D     kf;
    int                hits            = 0;
    int                time_since_update = 0;
    bool               confirmed       = false;
};

class AB3DMOTTracker {
public:
    // Tuning parameters (KITTI Car defaults from the reference)
    int    max_age    = 3;     // frames before deletion
    int    min_hits   = 3;     // hits before confirmation
    float  dist_thresh = 4.0f; // Euclidean distance threshold (metres)

    /// Process one frame of detections. Returns the set of active track IDs.
    std::unordered_set<int> update(const std::vector<KittiDetection>& dets) {
        // 1. PREDICT all existing tracks
        for (auto& trk : tracks_)
            trk.kf.predict();

        // 2. BUILD cost matrix (Euclidean distance)
        int N = static_cast<int>(tracks_.size());
        int M = static_cast<int>(dets.size());
        std::vector<std::vector<float>> cost(N, std::vector<float>(M, 0.0f));
        for (int i = 0; i < N; ++i) {
            for (int j = 0; j < M; ++j) {
                float dx = tracks_[i].kf.x() - dets[j].x;
                float dy = tracks_[i].kf.y() - dets[j].y;
                float dz = tracks_[i].kf.z() - dets[j].z;
                cost[i][j] = std::sqrt(dx * dx + dy * dy + dz * dz);
            }
        }

        // 3. HUNGARIAN matching
        auto result = hungarian_match(cost, dist_thresh, M);

        // 4. UPDATE matched tracks
        for (auto& [r, c] : result.matches) {
            auto& trk = tracks_[r];
            KalmanFilter3D::MeasVec z;
            z << dets[c].x, dets[c].y, dets[c].z,
                 dets[c].ry, dets[c].l, dets[c].w, dets[c].h;
            trk.kf.update(z);
            trk.hits++;
            trk.time_since_update = 0;
            if (trk.hits >= min_hits) trk.confirmed = true;
        }

        // 5. BIRTH — create new tracks for unmatched detections
        for (int j : result.unmatched_cols) {
            Track trk;
            trk.id = next_id_++;
            KalmanFilter3D::MeasVec z;
            z << dets[j].x, dets[j].y, dets[j].z,
                 dets[j].ry, dets[j].l, dets[j].w, dets[j].h;
            trk.kf.init(z);
            trk.hits = 1;
            trk.time_since_update = 0;
            tracks_.push_back(std::move(trk));
        }

        // 6. INCREMENT age for unmatched tracks
        for (int r : result.unmatched_rows)
            tracks_[r].time_since_update++;

        // 7. PRUNE dead tracks
        std::vector<Track> alive;
        alive.reserve(tracks_.size());
        for (auto& trk : tracks_) {
            if (trk.time_since_update <= max_age)
                alive.push_back(std::move(trk));
        }
        tracks_ = std::move(alive);

        // Return active confirmed track IDs
        std::unordered_set<int> active_ids;
        for (auto& trk : tracks_) {
            if (trk.confirmed)
                active_ids.insert(trk.id);
        }
        return active_ids;
    }

    const std::vector<Track>& tracks() const { return tracks_; }
    int total_tracks_created() const { return next_id_; }

    /// Build an ObjectState for a confirmed track (for storage)
    ObjectState to_object_state(const Track& trk, uint64_t timestamp_ns) const {
        ObjectState s{};
        s.track_id     = trk.id;
        s.timestamp_ns = timestamp_ns;
        s.x     = trk.kf.x();
        s.y     = trk.kf.y();
        s.z     = trk.kf.z();
        s.l     = trk.kf.l();
        s.w     = trk.kf.w();
        s.h     = trk.kf.h();
        s.theta = trk.kf.theta();
        // Fill ReID embedding with deterministic pseudo-features
        for (int i = 0; i < 256; ++i)
            s.feature_embedding[i] = static_cast<float>(trk.id * 256 + i) * 0.001f;
        return s;
    }

private:
    std::vector<Track> tracks_;
    int next_id_ = 0;
};

}  // namespace ab3dmot_bench
