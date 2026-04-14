#pragma once

#include "types.hpp"
#include <string>
#include <mutex>
#include <fstream>

namespace rtlex_bench {

class ResultLogger {
public:
    static ResultLogger& instance();
    
    void set_output_dir(const std::string& dir);
    void log_result(const BenchmarkResult& result);
    void flush();
    
private:
    ResultLogger() = default;
    void ensure_header_written();
    
    std::string output_dir_;
    std::mutex mutex_;
    bool header_written_ = false;
    std::ofstream csv_file_;
};

}  // namespace rtlex_bench