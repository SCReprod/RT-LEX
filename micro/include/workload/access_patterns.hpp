#pragma once

#include "common/types.hpp"
#include <vector>

namespace rtlex_bench {

// 访问模式生成器接口
class AccessPatternGenerator {
public:
    virtual ~AccessPatternGenerator() = default;
    virtual std::vector<QueryRequest> generate(size_t count) = 0;
    virtual std::string name() const = 0;
};

// 随机范围查询
class RandomRangePattern : public AccessPatternGenerator {
public:
    RandomRangePattern(uint64_t min_ts, uint64_t max_ts, 
                       uint64_t range_duration, int seed = 42);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "RandomRange"; }
    
private:
    uint64_t min_ts_, max_ts_, range_duration_;
    int seed_;
};

// 最近窗口查询（边缘设备常见）
class RecentWindowPattern : public AccessPatternGenerator {
public:
    RecentWindowPattern(uint64_t max_ts, uint64_t window_size, int seed = 42);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "RecentWindow"; }
    
private:
    uint64_t max_ts_, window_size_;
    int seed_;
};

// 热点分布（Zipfian）
class HotspotPattern : public AccessPatternGenerator {
public:
    HotspotPattern(uint64_t min_ts, uint64_t max_ts,
                   double hotspot_ratio, uint64_t range_duration, int seed = 42);
    std::vector<QueryRequest> generate(size_t count) override;
    std::string name() const override { return "Hotspot"; }
    
private:
    uint64_t min_ts_, max_ts_, range_duration_;
    double hotspot_ratio_;
    int seed_;
};

}  // namespace rtlex_bench