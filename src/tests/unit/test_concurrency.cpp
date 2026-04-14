#include <gtest/gtest.h>
#include "core/rt_lex.hpp"
#include <thread>
#include <vector>
#include <atomic>
#include <chrono>
#include <random>
#include <filesystem> // [FIX] 必须包含这个

// 定义别名方便使用
namespace fs = std::filesystem;
using namespace rtlex;

class ConcurrencyTest : public ::testing::Test {
protected:
    std::string ws_path = "test_concurrency_ws";

    void SetUp() override {
        // [FIX] 使用 fs:: 前缀
        if (fs::exists(ws_path)) fs::remove_all(ws_path);
    }
    
    void TearDown() override {
        // cleanup
        // if (fs::exists(ws_path)) fs::remove_all(ws_path);
    }
};

TEST_F(ConcurrencyTest, SingleWriterMultiReader) {
    Bag bag;
    bag.open(ws_path, BagMode::Write); 

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> max_written_ts{0};
    const std::string topic = "concurrent_topic";

    // 1. Writer Thread
    std::thread writer([&]() {
        uint64_t ts = 1000;
        struct Data { int id; };
        
        // 减少写入量以加快测试速度，但足够触发 mmap resize
        for (int i = 0; i < 10000; ++i) { 
            Data d{i};
            bag.write(topic, ts, &d, sizeof(d));
            max_written_ts.store(ts, std::memory_order_release);
            ts += 10;
        }
        stop = true;
    });

    // 2. Reader Threads (3 threads)
    auto reader_func = [&](int id) {
        std::mt19937 rng(id);
        
        while (!stop) {
            uint64_t current_max = max_written_ts.load(std::memory_order_acquire);
            if (current_max < 2000) {
                std::this_thread::yield();
                continue; 
            }

            std::uniform_int_distribution<uint64_t> dist(1000, current_max - 100);
            uint64_t target = dist(rng);
            target = (target / 10) * 10; // Align to write step

            auto msg = bag.read_at(topic, target);
            
            if (msg) {
                // 如果读到了，必须是正确的数据
                // 我们之前加了 < timestamp 的过滤，所以如果返回了 msg，肯定 >= target
                // 对于这个测试用例，因为数据是严格等间隔的，lower_bound 应该正好命中
                ASSERT_GE(msg->timestamp, target);
                
                int expected_id = (msg->timestamp - 1000) / 10;
                ASSERT_EQ(msg->data.size(), sizeof(int));
                int actual_id = *reinterpret_cast<const int*>(msg->data.data());
                ASSERT_EQ(actual_id, expected_id);
            }
        }
    };

    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i) readers.emplace_back(reader_func, i);

    writer.join();
    for (auto& t : readers) t.join();
}