#pragma once
// ---------------------------------------------------------------------------
// ros_deserialize.hpp — Lightweight deserialization for ROS1 sensor messages
// stored as raw rosbag bytes (the format written by convert_bag.py).
// ---------------------------------------------------------------------------

#include <cstdint>
#include <cstring>
#include <vector>
#include <Eigen/Core>
#include <opencv2/core.hpp>

namespace algo_bench {

// ---- sensor_msgs/Imu (ROS1 serialized, 316 bytes for frame_id="imu4") -----
// Layout:
//   Header:  seq(u32) stamp.secs(u32) stamp.nsecs(u32) frame_id_len(u32) frame_id[N]
//   Quaternion orientation:           4×f64  (32 bytes)
//   float64[9] orientation_cov:       9×f64  (72 bytes)
//   Vector3 angular_velocity:         3×f64  (24 bytes)  ← we need this
//   float64[9] angular_velocity_cov:  9×f64  (72 bytes)
//   Vector3 linear_acceleration:      3×f64  (24 bytes)  ← we need this
//   float64[9] linear_accel_cov:      9×f64  (72 bytes)
// Total fixed after header: 296 bytes

struct ImuReading {
    double timestamp_sec;
    Eigen::Vector3d angular_velocity;
    Eigen::Vector3d linear_acceleration;
};

inline bool parse_ros_imu(const uint8_t* data, size_t len,
                          ImuReading& out) {
    if (len < 20) return false;  // minimum: header(16) + at least 4 for frame_id_len

    uint32_t frame_id_len;
    std::memcpy(&frame_id_len, data + 12, 4);

    size_t offset = 16 + frame_id_len;
    size_t needed = offset + 32 + 72 + 24 + 72 + 24 + 72;
    if (len < needed) return false;

    // angular_velocity at offset + 32(orientation) + 72(ori_cov)
    size_t ang_off = offset + 32 + 72;
    double wx, wy, wz;
    std::memcpy(&wx, data + ang_off,      8);
    std::memcpy(&wy, data + ang_off + 8,  8);
    std::memcpy(&wz, data + ang_off + 16, 8);

    // linear_acceleration at ang_off + 24(ang_vel) + 72(ang_vel_cov)
    size_t acc_off = ang_off + 24 + 72;
    double ax, ay, az;
    std::memcpy(&ax, data + acc_off,      8);
    std::memcpy(&ay, data + acc_off + 8,  8);
    std::memcpy(&az, data + acc_off + 16, 8);

    out.angular_velocity  << wx, wy, wz;
    out.linear_acceleration << ax, ay, az;
    return true;
}

// ---- sensor_msgs/Image (ROS1 serialized) -----------------------------------
// Layout:
//   Header:  seq(u32) stamp.secs(u32) stamp.nsecs(u32) frame_id_len(u32) frame_id[N]
//   uint32 height
//   uint32 width
//   uint32 encoding_len  +  encoding[M]   (e.g. "mono8")
//   uint8  is_bigendian
//   uint32 step
//   uint32 data_len
//   uint8  data[data_len]

struct ImageInfo {
    uint32_t height;
    uint32_t width;
    uint32_t step;
    const uint8_t* pixel_data;
    uint32_t pixel_data_len;
    bool is_mono8;
};

inline bool parse_ros_image(const uint8_t* data, size_t len,
                            ImageInfo& out) {
    if (len < 20) return false;

    uint32_t frame_id_len;
    std::memcpy(&frame_id_len, data + 12, 4);
    size_t offset = 16 + frame_id_len;

    if (len < offset + 8) return false;
    std::memcpy(&out.height, data + offset, 4);
    std::memcpy(&out.width, data + offset + 4, 4);
    offset += 8;

    if (len < offset + 4) return false;
    uint32_t enc_len;
    std::memcpy(&enc_len, data + offset, 4);
    offset += 4;

    if (len < offset + enc_len) return false;
    std::string encoding(reinterpret_cast<const char*>(data + offset), enc_len);
    out.is_mono8 = (encoding == "mono8");
    offset += enc_len;

    if (len < offset + 9) return false;
    // skip is_bigendian (1 byte)
    std::memcpy(&out.step, data + offset + 1, 4);
    uint32_t data_len;
    std::memcpy(&data_len, data + offset + 5, 4);
    offset += 9;

    if (len < offset + data_len) return false;
    out.pixel_data = data + offset;
    out.pixel_data_len = data_len;
    return true;
}

/// Build cv::Mat from parsed image info (zero-copy for mono8)
inline cv::Mat image_info_to_mat(const ImageInfo& info) {
    int type = info.is_mono8 ? CV_8UC1 : CV_8UC3;
    // Create a Mat pointing to the raw data (no copy)
    cv::Mat img(info.height, info.width, type,
                const_cast<uint8_t*>(info.pixel_data), info.step);
    return img.clone(); // clone to own the data
}

} // namespace algo_bench
