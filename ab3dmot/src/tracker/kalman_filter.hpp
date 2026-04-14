#pragma once
// ---------------------------------------------------------------------------
// KalmanFilter3D — Constant Velocity 3D Kalman Filter for AB3DMOT.
//
// State: [x, y, z, theta, l, w, h, dx, dy, dz]   (10-D)
// Measurement: [x, y, z, theta, l, w, h]           (7-D)
// ---------------------------------------------------------------------------

#include <Eigen/Dense>

namespace ab3dmot_bench {

class KalmanFilter3D {
public:
    static constexpr int kStateDim = 10;
    static constexpr int kMeasDim  = 7;

    using StateVec  = Eigen::Matrix<float, kStateDim, 1>;
    using StateMat  = Eigen::Matrix<float, kStateDim, kStateDim>;
    using MeasVec   = Eigen::Matrix<float, kMeasDim, 1>;
    using MeasMat   = Eigen::Matrix<float, kMeasDim, kMeasDim>;
    using H_Mat     = Eigen::Matrix<float, kMeasDim, kStateDim>;

    KalmanFilter3D() {
        // State transition: constant velocity model
        F_ = StateMat::Identity();
        F_(0, 7) = 1.0f;  // x += dx
        F_(1, 8) = 1.0f;  // y += dy
        F_(2, 9) = 1.0f;  // z += dz

        // Observation model: we observe [x,y,z,theta,l,w,h]
        H_ = H_Mat::Zero();
        for (int i = 0; i < kMeasDim; ++i) H_(i, i) = 1.0f;

        // Process noise
        Q_ = StateMat::Identity();
        Q_.block<7, 7>(0, 0) *= 1.0f;
        Q_.block<3, 3>(7, 7) *= 0.01f;

        // Measurement noise
        R_ = MeasMat::Identity();
        R_.block<3, 3>(0, 0) *= 1.0f;
        R_(3, 3) = 0.1f;      // theta
        R_.block<3, 3>(4, 4) *= 0.1f;  // l, w, h

        // Initial covariance
        P_ = StateMat::Identity() * 10.0f;
        P_.block<3, 3>(7, 7) *= 1000.0f;  // high uncertainty on velocity
    }

    void init(const MeasVec& z) {
        x_.setZero();
        x_.head<kMeasDim>() = z;
        // Reset covariance
        P_ = StateMat::Identity() * 10.0f;
        P_.block<3, 3>(7, 7) *= 1000.0f;
    }

    void predict() {
        x_ = F_ * x_;
        P_ = F_ * P_ * F_.transpose() + Q_;
    }

    void update(const MeasVec& z) {
        MeasVec y = z - H_ * x_;                                     // innovation
        MeasMat S = H_ * P_ * H_.transpose() + R_;                   // innovation cov
        Eigen::Matrix<float, kStateDim, kMeasDim> K = P_ * H_.transpose() * S.inverse();
        x_ = x_ + K * y;
        P_ = (StateMat::Identity() - K * H_) * P_;
    }

    const StateVec& state() const { return x_; }
    MeasVec predicted_measurement() const { return H_ * x_; }

    float x() const { return x_(0); }
    float y() const { return x_(1); }
    float z() const { return x_(2); }
    float theta() const { return x_(3); }
    float l() const { return x_(4); }
    float w() const { return x_(5); }
    float h() const { return x_(6); }

private:
    StateVec x_ = StateVec::Zero();
    StateMat P_;
    StateMat F_;
    StateMat Q_;
    H_Mat    H_;
    MeasMat  R_;
};

}  // namespace ab3dmot_bench
