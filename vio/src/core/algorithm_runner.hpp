#pragma once
// ---------------------------------------------------------------------------
// AlgorithmRunner — abstract base class for all algorithm integrations.
//
// Decouples the RT-LEX data-feeding / metric-logging logic from the specific
// algorithm.  Concrete runners (OpenVinsRunner, KimeraRunner, …) inherit
// from this and implement the virtual methods.
// ---------------------------------------------------------------------------

#include "types.hpp"
#include <memory>
#include <string>

namespace algo_bench {

class AlgorithmRunner {
public:
    virtual ~AlgorithmRunner() = default;

    // ---- Lifecycle ----------------------------------------------------------

    /// One-time setup: load calibration, create algorithm objects, open RT-LEX.
    virtual void initialize(const Config& config) = 0;

    /// Process a single sensor message (IMU, camera, …).
    /// Implementations are responsible for writing to RT-LEX and feeding the
    /// algorithm.
    virtual void process_sensor_data(const SensorMessage& msg) = 0;

    /// Explicitly trigger a historical range query on RT-LEX for the given
    /// topic and time window.  Used for forced state-rollback benchmarks.
    virtual void trigger_history_query(const std::string& topic,
                                       uint64_t start_ts,
                                       uint64_t end_ts) = 0;

    /// Flush any internal state and return the collected metrics.
    virtual AlgorithmMetrics export_metrics() = 0;

    /// Cleanup / shutdown.
    virtual void shutdown() = 0;

    // ---- Identification -----------------------------------------------------
    virtual std::string name() const = 0;
};

}  // namespace algo_bench
