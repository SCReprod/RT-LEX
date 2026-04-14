#include "common/result_logger.hpp"
#include <filesystem>
#include <iomanip>
#include <iostream>

namespace fs = std::filesystem;

namespace rtlex_bench {

ResultLogger& ResultLogger::instance() {
    static ResultLogger instance;
    return instance;
}

void ResultLogger::set_output_dir(const std::string& dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    output_dir_ = dir;
    
    fs::create_directories(dir);
    
    std::string csv_path = dir + "/benchmark_results.csv";
    csv_file_.open(csv_path, std::ios::app);
    
    header_written_ = false;
}

void ResultLogger::ensure_header_written() {
    if (header_written_) return;
    
    // 检查文件是否为空
    csv_file_.seekp(0, std::ios::end);
    if (csv_file_.tellp() == 0) {
        csv_file_ << "Engine,Dataset,Operation,WorkloadType,"
                  << "Duration(s),Throughput(MB/s),IOPS,"
                  << "Lat_Avg(us),Lat_P50(us),Lat_P99(us),Lat_Max(us),"
                  << "PeakMem(MB),AvgCPU(%),PeakCPU(%),"
                  << "Storage_Total(MB),Storage_Data(MB),Storage_Index(MB),SpaceAmp,"
                  << "TopicCount,TotalMsgs,FixedTopics,VarTopics\n";
    }
    
    header_written_ = true;
}

void ResultLogger::log_result(const BenchmarkResult& r) {
    std::lock_guard<std::mutex> lock(mutex_);
    
    ensure_header_written();
    
    csv_file_ << std::fixed << std::setprecision(2)
              << r.engine << ","
              << r.dataset << ","
              << r.operation << ","
              << r.workload_type << ","
              << r.duration_sec << ","
              << r.throughput_mb_s << ","
              << r.iops << ","
              << r.latency_avg_us << ","
              << r.latency_p50_us << ","
              << r.latency_p99_us << ","
              << r.latency_max_us << ","
              << r.peak_memory_mb << ","
              << r.avg_cpu_percent << ","
              << r.peak_cpu_percent << ","
              << r.storage_total_mb << ","
              << r.storage_data_mb << ","
              << r.storage_index_mb << ","
              << r.space_amplification << ","
              << r.topic_count << ","
              << r.total_messages << ","
              << r.fixed_topic_count << ","
              << r.variable_topic_count << "\n";
    
    csv_file_.flush();
    
    // 同时打印到控制台
    std::cout << "[Result] " << r.engine << " | " << r.dataset << " | " << r.operation
              << " | Tput: " << r.throughput_mb_s << " MB/s"
              << " | P99: " << r.latency_p99_us << " us"
              << " | Mem: " << r.peak_memory_mb << " MB"
              << " | CPU: " << r.avg_cpu_percent << "%\n";
}

void ResultLogger::flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (csv_file_.is_open()) {
        csv_file_.flush();
    }
}

}  // namespace rtlex_bench