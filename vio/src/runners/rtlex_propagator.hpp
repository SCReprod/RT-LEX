#pragma once
// ---------------------------------------------------------------------------
// RtlexPropagator — extends ov_msckf::Propagator to source historical IMU
// data from RT-LEX instead of the in-memory std::vector buffer.
//
// Prerequisites:
//   * The patch `propagator_virtual.patch` must be applied to OpenVINS so
//     that Propagator::propagate_and_clone() is virtual.
// ---------------------------------------------------------------------------

#include "state/Propagator.h"
#include "state/State.h"
#include "state/StateHelper.h"
#include "utils/print.h"

#include "core/data_bridge.hpp"
#include "core/metric_logger.hpp"
#include "core/ros_deserialize.hpp"

#include <functional>
#include <cstring>

namespace algo_bench {

class RtlexPropagator : public ov_msckf::Propagator {
public:
    RtlexPropagator(ov_msckf::NoiseManager noises, double gravity_mag,
                    DataBridge& bridge, MetricLogger& logger,
                    const std::string& imu_topic = "/imu0")
        : Propagator(noises, gravity_mag),
          bridge_(bridge), logger_(logger), imu_topic_(imu_topic) {}

    /// Override propagate_and_clone to fetch IMU history from RT-LEX.
    void propagate_and_clone(std::shared_ptr<ov_msckf::State> state,
                             double timestamp) override {
        if (state->_timestamp == timestamp) {
            PRINT_ERROR(RED "RtlexPropagator: duplicate timestamp!\n" RESET);
            std::exit(EXIT_FAILURE);
        }
        if (state->_timestamp > timestamp) {
            PRINT_ERROR(RED "RtlexPropagator: backwards propagation!\n" RESET);
            std::exit(EXIT_FAILURE);
        }

        // Time offset handling (same logic as original Propagator)
        if (!have_last_prop_time_offset) {
            last_prop_time_offset = state->_calib_dt_CAMtoIMU->value()(0);
            have_last_prop_time_offset = true;
        }
        double t_off_new = state->_calib_dt_CAMtoIMU->value()(0);
        double time0 = state->_timestamp + last_prop_time_offset;
        double time1 = timestamp + t_off_new;

        // Convert seconds → nanoseconds for RT-LEX query
        uint64_t t0_ns = static_cast<uint64_t>(time0 * 1e9);
        uint64_t t1_ns = static_cast<uint64_t>(time1 * 1e9);

        // ---- CRITICAL: Query RT-LEX for historical IMU data ----
        std::vector<ov_core::ImuData> prop_data;
        {
            MetricLogger::ScopedTimer timer(logger_, "imu_rollback");

            auto msgs = bridge_.range_query(imu_topic_, t0_ns, t1_ns);
            timer.set_result_count(msgs.size());

            // Deserialize RT-LEX messages back into ov_core::ImuData
            for (auto& m : msgs) {
                ImuReading reading;
                if (!parse_ros_imu(m.data.data(), m.data.size(), reading))
                    continue;
                ov_core::ImuData d;
                d.timestamp = static_cast<double>(m.timestamp) * 1e-9;
                d.wm = reading.angular_velocity;
                d.am = reading.linear_acceleration;
                prop_data.push_back(d);
            }
        }

        // Also keep the in-memory buffer in sync so that select_imu_readings
        // works for fast_state_propagate if needed
        {
            std::lock_guard<std::mutex> lck(imu_data_mtx);
            if (prop_data.empty()) {
                // Fall back to in-memory buffer
                prop_data = Propagator::select_imu_readings(imu_data, time0, time1);
            }
        }

        // If we still have no data, issue a warning
        if (prop_data.size() < 2) {
            PRINT_WARNING(YELLOW "RtlexPropagator: not enough IMU data for propagation (%zu)\n" RESET,
                          prop_data.size());
            // Fall back to parent implementation as last resort
            Propagator::propagate_and_clone(state, timestamp);
            return;
        }

        // ---- Standard propagation logic (same as original) ----
        Eigen::MatrixXd Phi_summed = Eigen::MatrixXd::Identity(
            state->imu_intrinsic_size() + 15, state->imu_intrinsic_size() + 15);
        Eigen::MatrixXd Qd_summed = Eigen::MatrixXd::Zero(
            state->imu_intrinsic_size() + 15, state->imu_intrinsic_size() + 15);
        double dt_summed = 0;

        for (size_t i = 0; i < prop_data.size() - 1; i++) {
            Eigen::MatrixXd F, Qdi;
            predict_and_compute(state, prop_data.at(i), prop_data.at(i + 1), F, Qdi);
            Phi_summed = F * Phi_summed;
            Qd_summed = F * Qd_summed * F.transpose() + Qdi;
            Qd_summed = 0.5 * (Qd_summed + Qd_summed.transpose());
            dt_summed += prop_data.at(i + 1).timestamp - prop_data.at(i).timestamp;
        }

        // Last angular velocity for cloning
        Eigen::Vector3d last_a = Eigen::Vector3d::Zero();
        Eigen::Vector3d last_w = Eigen::Vector3d::Zero();
        if (!prop_data.empty()) {
            Eigen::Matrix3d Dw = ov_msckf::State::Dm(state->_options.imu_model, state->_calib_imu_dw->value());
            Eigen::Matrix3d Da = ov_msckf::State::Dm(state->_options.imu_model, state->_calib_imu_da->value());
            Eigen::Matrix3d Tg = ov_msckf::State::Tg(state->_calib_imu_tg->value());
            last_a = state->_calib_imu_ACCtoIMU->Rot() * Da *
                     (prop_data.back().am - state->_imu->bias_a());
            last_w = state->_calib_imu_GYROtoIMU->Rot() * Dw *
                     (prop_data.back().wm - state->_imu->bias_g() - Tg * last_a);
        }

        // EKF propagation
        std::vector<std::shared_ptr<ov_type::Type>> Phi_order;
        Phi_order.push_back(state->_imu);
        if (state->_options.do_calib_imu_intrinsics) {
            Phi_order.push_back(state->_calib_imu_dw);
            Phi_order.push_back(state->_calib_imu_da);
            if (state->_options.do_calib_imu_g_sensitivity)
                Phi_order.push_back(state->_calib_imu_tg);
            if (state->_options.imu_model == ov_msckf::StateOptions::ImuModel::KALIBR)
                Phi_order.push_back(state->_calib_imu_GYROtoIMU);
            else
                Phi_order.push_back(state->_calib_imu_ACCtoIMU);
        }
        ov_msckf::StateHelper::EKFPropagation(state, Phi_order, Phi_order,
                                               Phi_summed, Qd_summed);

        state->_timestamp = timestamp;
        last_prop_time_offset = t_off_new;
        ov_msckf::StateHelper::augment_clone(state, last_w);

        logger_.sample_memory();
    }

private:
    DataBridge& bridge_;
    MetricLogger& logger_;
    std::string imu_topic_;
};

}  // namespace algo_bench
