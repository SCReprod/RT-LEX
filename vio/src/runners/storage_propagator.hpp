#pragma once
// ---------------------------------------------------------------------------
// StoragePropagator — extends ov_msckf::Propagator to source historical IMU
// data from the selected StorageBackend instead of the in-memory buffer.
// ---------------------------------------------------------------------------

#include "state/Propagator.h"
#include "state/State.h"
#include "state/StateHelper.h"
#include "utils/print.h"

#include "core/storage_backend.hpp"
#include "core/metric_logger.hpp"
#include "core/ros_deserialize.hpp"

#include <algorithm>
#include <functional>
#include <cstring>

namespace algo_bench {

class StoragePropagator : public ov_msckf::Propagator {
public:
    StoragePropagator(ov_msckf::NoiseManager noises, double gravity_mag,
                      StorageBackend& backend, MetricLogger& logger,
                      const std::string& imu_topic = "/imu0")
        : Propagator(noises, gravity_mag),
          backend_(backend), logger_(logger), imu_topic_(imu_topic) {}

    void propagate_and_clone(std::shared_ptr<ov_msckf::State> state,
                             double timestamp) override {
        if (state->_timestamp == timestamp) {
            PRINT_ERROR(RED "StoragePropagator: duplicate timestamp!\n" RESET);
            std::exit(EXIT_FAILURE);
        }
        if (state->_timestamp > timestamp) {
            PRINT_ERROR(RED "StoragePropagator: backwards propagation!\n" RESET);
            std::exit(EXIT_FAILURE);
        }

        if (!have_last_prop_time_offset) {
            last_prop_time_offset = state->_calib_dt_CAMtoIMU->value()(0);
            have_last_prop_time_offset = true;
        }
        double t_off_new = state->_calib_dt_CAMtoIMU->value()(0);
        double time0 = state->_timestamp + last_prop_time_offset;
        double time1 = timestamp + t_off_new;

        uint64_t t0_ns = static_cast<uint64_t>(time0 * 1e9);
        uint64_t t1_ns = static_cast<uint64_t>(time1 * 1e9);

        // Query with margin so we capture boundary readings for interpolation.
        // At 200 Hz IMU, margin of 10 ms covers 2 extra readings on each side.
        // RT-LEX uses a tight range to avoid unstable tail reads.
        constexpr uint64_t kMarginNs = 10'000'000;
        bool needs_margin = (backend_.name() != "rtlex");
        uint64_t query_start = needs_margin ? ((t0_ns > kMarginNs) ? (t0_ns - kMarginNs) : 0) : t0_ns;
        uint64_t query_end   = needs_margin ? (t1_ns + kMarginNs) : t1_ns;

        std::vector<ov_core::ImuData> prop_data;
        {
            MetricLogger::ScopedTimer timer(logger_, "imu_rollback");

            auto msgs = backend_.range_query(imu_topic_, query_start, query_end);
            timer.set_result_count(msgs.size());

            // Sort messages by timestamp (safety for all backends)
            std::sort(msgs.begin(), msgs.end(),
                      [](const StorageMessage& a, const StorageMessage& b) {
                          return a.timestamp < b.timestamp;
                      });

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

        // Use OpenVINS's select_imu_readings to perform boundary interpolation,
        // zero-dt removal, and proper trimming to [time0, time1].
        if (!prop_data.empty() && needs_margin) {
            prop_data = Propagator::select_imu_readings(prop_data, time0, time1, false);
        }

        // Backend data must cover the full integration interval; if either end
        // is missing, fallback to the in-memory buffer to avoid trajectory drift.
        bool covers_interval = !prop_data.empty() &&
                               (prop_data.front().timestamp <= time0) &&
                               (prop_data.back().timestamp >= time1);

        // Fall back to in-memory buffer if backend returned nothing useful
        {
            std::lock_guard<std::mutex> lck(imu_data_mtx);
            if (prop_data.size() < 2 || !covers_interval) {
                prop_data = Propagator::select_imu_readings(imu_data, time0, time1);
            }
        }

        if (prop_data.size() < 2) {
            PRINT_WARNING(YELLOW "StoragePropagator: not enough IMU data (%zu)\n" RESET,
                          prop_data.size());
            Propagator::propagate_and_clone(state, timestamp);
            return;
        }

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
        double engine_mb = static_cast<double>(backend_.get_memory_usage_bytes()) / (1024.0 * 1024.0);
        logger_.sample_engine_memory(engine_mb);
    }

private:
    StorageBackend& backend_;
    MetricLogger& logger_;
    std::string imu_topic_;
};

}  // namespace algo_bench
