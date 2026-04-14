#pragma once
// ---------------------------------------------------------------------------
// KittiReader — parse KITTI tracking label files (one per sequence).
//
// File format (space-separated, one detection per line):
//   frame track_id type truncation occlusion alpha
//   bbox2d_x1 bbox2d_y1 bbox2d_x2 bbox2d_y2
//   height width length x y z rotation_y
// ---------------------------------------------------------------------------

#include "core/types.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace ab3dmot_bench {

class KittiReader {
public:
    explicit KittiReader(const std::string& label_file) {
        std::ifstream ifs(label_file);
        if (!ifs.is_open()) {
            throw std::runtime_error("Cannot open label file: " + label_file);
        }
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.empty()) continue;
            KittiDetection det;
            std::istringstream ss(line);
            ss >> det.frame >> det.id >> det.type
               >> det.truncation >> det.occlusion >> det.alpha
               >> det.bbox2d[0] >> det.bbox2d[1] >> det.bbox2d[2] >> det.bbox2d[3]
               >> det.h >> det.w >> det.l
               >> det.x >> det.y >> det.z >> det.ry;
            if (ss.fail()) continue;
            // Skip DontCare
            if (det.type == "DontCare") continue;
            detections_by_frame_[det.frame].push_back(std::move(det));
            if (det.frame > max_frame_) max_frame_ = det.frame;
        }
        std::cout << "[KittiReader] Loaded " << label_file
                  << " (" << (max_frame_ + 1) << " frames)\n";
    }

    int max_frame() const { return max_frame_; }

    const std::vector<KittiDetection>& detections_at(int frame) const {
        static const std::vector<KittiDetection> empty;
        auto it = detections_by_frame_.find(frame);
        return it != detections_by_frame_.end() ? it->second : empty;
    }

private:
    std::unordered_map<int, std::vector<KittiDetection>> detections_by_frame_;
    int max_frame_ = -1;
};

}  // namespace ab3dmot_bench
