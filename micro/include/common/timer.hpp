#pragma once

#include <chrono>

namespace rtlex_bench {

class Timer {
public:
    Timer() : start_(std::chrono::high_resolution_clock::now()) {}
    
    void reset() {
        start_ = std::chrono::high_resolution_clock::now();
    }
    
    double elapsed_sec() const {
        auto now = std::chrono::high_resolution_clock::now();
        return std::chrono::duration<double>(now - start_).count();
    }
    
    double elapsed_ms() const {
        return elapsed_sec() * 1000.0;
    }
    
    double elapsed_us() const {
        return elapsed_sec() * 1000000.0;
    }
    
private:
    std::chrono::high_resolution_clock::time_point start_;
};

// RAII 风格的计时器
class ScopedTimer {
public:
    explicit ScopedTimer(double& out_us) : out_us_(out_us) {}
    
    ~ScopedTimer() {
        out_us_ = timer_.elapsed_us();
    }
    
private:
    Timer timer_;
    double& out_us_;
};

}  // namespace rtlex_bench