/*
 * Experiment 5: Robot Time-Series Periodicity & Jitter Analysis
 *
 * Purpose: Analyze the physical nature of robot sensor timestamps to prove:
 *   (a) Highly periodic sampling with minimal jitter
 *   (b) Second-order differences (Δ²t) are extremely concentrated
 *   (c) Resampling/frequency changes are extremely rare
 * This motivates the use of second-order difference compression and
 * piecewise linear models in RT-LEX.
 *
 * Metrics:
 *   - First-order difference (Δt) statistics and histogram
 *   - Second-order difference (Δ²t) CDF and concentration ratio
 *   - Percentage of Δ²t == 0
 *   - Percentage of Δ²t within ±1μs, ±10μs, ±100μs
 *   - Frequency stability statistics per topic
 *
 * Usage: ./exp5_jitter <output_csv> <bench_bin_dir1> [bench_bin_dir2 ...]
 */

#include "bench_bin_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <numeric>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct TopicJitterStats {
    std::string topic;
    std::string dataset;
    uint64_t num_timestamps;
    // First-order difference stats
    double delta1_mean_ns;
    double delta1_median_ns;
    double delta1_stddev_ns;
    double delta1_min_ns;
    double delta1_max_ns;
    double nominal_freq_hz;     // 1e9 / delta1_median
    double actual_freq_hz;      // num_timestamps / total_time
    // Second-order difference stats
    double delta2_mean_ns;
    double delta2_median_ns;
    double delta2_stddev_ns;
    double delta2_min_ns;
    double delta2_max_ns;
    double pct_delta2_zero;     // % where Δ²t == 0
    double pct_delta2_1us;      // % where |Δ²t| <= 1μs
    double pct_delta2_10us;     // % where |Δ²t| <= 10μs
    double pct_delta2_100us;    // % where |Δ²t| <= 100μs
    double pct_delta2_1ms;      // % where |Δ²t| <= 1ms
    // Compressibility indicator
    uint64_t unique_delta1_values; // How many distinct Δt values exist
    uint64_t unique_delta2_values; // How many distinct Δ²t values exist
};

TopicJitterStats analyze_topic(const std::vector<uint64_t>& timestamps,
                               const std::string& topic_name,
                               const std::string& dataset_name) {
    TopicJitterStats stats{};
    stats.topic = topic_name;
    stats.dataset = dataset_name;
    stats.num_timestamps = timestamps.size();

    if (timestamps.size() < 3) return stats;

    // === First-order differences ===
    std::vector<int64_t> delta1;
    delta1.reserve(timestamps.size() - 1);
    for (size_t i = 1; i < timestamps.size(); ++i) {
        delta1.push_back(static_cast<int64_t>(timestamps[i]) -
                         static_cast<int64_t>(timestamps[i - 1]));
    }

    // Stats
    std::vector<int64_t> sorted_d1 = delta1;
    std::sort(sorted_d1.begin(), sorted_d1.end());

    double sum1 = 0;
    for (auto d : delta1) sum1 += d;
    stats.delta1_mean_ns = sum1 / delta1.size();
    stats.delta1_median_ns = sorted_d1[sorted_d1.size() / 2];
    stats.delta1_min_ns = sorted_d1.front();
    stats.delta1_max_ns = sorted_d1.back();

    double var1 = 0;
    for (auto d : delta1) {
        double diff = d - stats.delta1_mean_ns;
        var1 += diff * diff;
    }
    stats.delta1_stddev_ns = std::sqrt(var1 / delta1.size());

    stats.nominal_freq_hz = 1e9 / stats.delta1_median_ns;
    double total_time_ns = static_cast<double>(timestamps.back() - timestamps.front());
    stats.actual_freq_hz = (timestamps.size() - 1) / (total_time_ns / 1e9);

    // Unique Δt values
    auto it = std::unique(sorted_d1.begin(), sorted_d1.end());
    stats.unique_delta1_values = std::distance(sorted_d1.begin(), it);

    // === Second-order differences ===
    std::vector<int64_t> delta2;
    delta2.reserve(delta1.size() - 1);
    for (size_t i = 1; i < delta1.size(); ++i) {
        delta2.push_back(delta1[i] - delta1[i - 1]);
    }

    if (delta2.empty()) return stats;

    std::vector<int64_t> sorted_d2 = delta2;
    std::sort(sorted_d2.begin(), sorted_d2.end());

    double sum2 = 0;
    for (auto d : delta2) sum2 += d;
    stats.delta2_mean_ns = sum2 / delta2.size();
    stats.delta2_median_ns = sorted_d2[sorted_d2.size() / 2];
    stats.delta2_min_ns = sorted_d2.front();
    stats.delta2_max_ns = sorted_d2.back();

    double var2 = 0;
    for (auto d : delta2) {
        double diff = d - stats.delta2_mean_ns;
        var2 += diff * diff;
    }
    stats.delta2_stddev_ns = std::sqrt(var2 / delta2.size());

    // Concentration ratios
    uint64_t cnt_zero = 0, cnt_1us = 0, cnt_10us = 0, cnt_100us = 0, cnt_1ms = 0;
    for (auto d : delta2) {
        int64_t abs_d = std::abs(d);
        if (d == 0) ++cnt_zero;
        if (abs_d <= 1000) ++cnt_1us;
        if (abs_d <= 10000) ++cnt_10us;
        if (abs_d <= 100000) ++cnt_100us;
        if (abs_d <= 1000000) ++cnt_1ms;
    }
    double n2 = delta2.size();
    stats.pct_delta2_zero = 100.0 * cnt_zero / n2;
    stats.pct_delta2_1us = 100.0 * cnt_1us / n2;
    stats.pct_delta2_10us = 100.0 * cnt_10us / n2;
    stats.pct_delta2_100us = 100.0 * cnt_100us / n2;
    stats.pct_delta2_1ms = 100.0 * cnt_1ms / n2;

    // Unique Δ²t values
    auto it2 = std::unique(sorted_d2.begin(), sorted_d2.end());
    stats.unique_delta2_values = std::distance(sorted_d2.begin(), it2);

    return stats;
}

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " <output_csv> <delta2_histogram_csv> <bench_bin_dir1> [bench_bin_dir2 ...]\n";
}

int main(int argc, char* argv[]) {
    if (argc < 4) {
        print_usage(argv[0]);
        return 1;
    }

    std::string output_csv = argv[1];
    std::string hist_csv = argv[2];
    std::vector<std::string> bench_dirs;
    for (int i = 3; i < argc; ++i) {
        bench_dirs.push_back(argv[i]);
    }

    std::ofstream csv(output_csv);
    csv << "dataset,topic,num_timestamps,"
        << "delta1_mean_ns,delta1_median_ns,delta1_stddev_ns,"
        << "delta1_min_ns,delta1_max_ns,"
        << "nominal_freq_hz,actual_freq_hz,"
        << "delta2_mean_ns,delta2_median_ns,delta2_stddev_ns,"
        << "delta2_min_ns,delta2_max_ns,"
        << "pct_delta2_zero,pct_delta2_1us,pct_delta2_10us,"
        << "pct_delta2_100us,pct_delta2_1ms,"
        << "unique_delta1_values,unique_delta2_values\n";

    // Aggregate Δ²t histogram across all high-freq topics
    std::map<int64_t, uint64_t> global_delta2_hist;

    for (const auto& bench_dir : bench_dirs) {
        std::string dataset_name = fs::path(bench_dir).filename().string();
        // Remove _bench_bin suffix
        if (dataset_name.size() > 10 &&
            dataset_name.substr(dataset_name.size() - 10) == "_bench_bin") {
            dataset_name = dataset_name.substr(0, dataset_name.size() - 10);
        }

        std::cout << "\n=== Dataset: " << dataset_name << " ===\n";

        auto bin_files = quant::list_bin_files(bench_dir);
        for (const auto& bin_path : bin_files) {
            std::string topic = fs::path(bin_path).stem().string();
            auto timestamps = quant::extract_timestamps(bin_path);
            if (timestamps.size() < 10) continue;

            auto stats = analyze_topic(timestamps, topic, dataset_name);

            std::cout << "  " << topic
                      << " [" << stats.num_timestamps << " msgs, "
                      << std::fixed << std::setprecision(1)
                      << stats.nominal_freq_hz << " Hz]: "
                      << "Δ²t=0: " << stats.pct_delta2_zero << "%, "
                      << "|Δ²t|≤10μs: " << stats.pct_delta2_10us << "%\n";

            csv << dataset_name << "," << topic << ","
                << stats.num_timestamps << ","
                << stats.delta1_mean_ns << "," << stats.delta1_median_ns << ","
                << stats.delta1_stddev_ns << ","
                << stats.delta1_min_ns << "," << stats.delta1_max_ns << ","
                << stats.nominal_freq_hz << "," << stats.actual_freq_hz << ","
                << stats.delta2_mean_ns << "," << stats.delta2_median_ns << ","
                << stats.delta2_stddev_ns << ","
                << stats.delta2_min_ns << "," << stats.delta2_max_ns << ","
                << stats.pct_delta2_zero << "," << stats.pct_delta2_1us << ","
                << stats.pct_delta2_10us << ","
                << stats.pct_delta2_100us << "," << stats.pct_delta2_1ms << ","
                << stats.unique_delta1_values << "," << stats.unique_delta2_values << "\n";

            // Build Δ²t histogram for high-frequency topics (>50Hz)
            if (stats.nominal_freq_hz > 50 && timestamps.size() > 100) {
                for (size_t i = 2; i < timestamps.size(); ++i) {
                    int64_t d1_prev = static_cast<int64_t>(timestamps[i-1]) -
                                      static_cast<int64_t>(timestamps[i-2]);
                    int64_t d1_cur  = static_cast<int64_t>(timestamps[i]) -
                                      static_cast<int64_t>(timestamps[i-1]);
                    int64_t d2 = d1_cur - d1_prev;
                    // Bin to nearest microsecond for manageable histogram
                    int64_t binned = (d2 / 1000) * 1000;
                    global_delta2_hist[binned]++;
                }
            }
        }
    }

    csv.close();

    // Write Δ²t histogram
    std::ofstream hcsv(hist_csv);
    hcsv << "delta2_ns,count\n";
    for (const auto& [val, cnt] : global_delta2_hist) {
        hcsv << val << "," << cnt << "\n";
    }
    hcsv.close();

    std::cout << "\nTopic stats written to: " << output_csv << "\n";
    std::cout << "Delta2 histogram written to: " << hist_csv << "\n";
    return 0;
}
