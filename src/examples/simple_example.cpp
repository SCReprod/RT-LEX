#include <iostream>
#include <vector>
#include <string>
#include "core/rt_lex.hpp"

// 模拟一个简单的数据包
struct MySensorData {
    float x, y, z;
};

int main() {
    std::string ws_path = "my_robot_data";

    // === 1. 写模式 (Online Recording) ===
    {
        std::cout << "Opening bag for writing..." << std::endl;
        rtlex::Bag bag;
        bag.open(ws_path, rtlex::BagMode::Write);

        // 模拟写入 100 条数据
        for (int i = 0; i < 100; ++i) {
            uint64_t ts = 1000 + i * 10; // 1000, 1010, 1020...
            MySensorData data{ (float)i, (float)i*2, (float)i*3 };
            
            bag.write("lidar_points", ts, &data, sizeof(data));
        }
        std::cout << "Write finished." << std::endl;
        // bag 析构自动 close
    }

    // === 2. 读模式 (Query Interface) ===
    {
        std::cout << "Opening bag for reading..." << std::endl;
        rtlex::Bag bag;
        bag.open(ws_path, rtlex::BagMode::Read);

        // 查询一个特定的时间点
        uint64_t query_ts = 1055; // 应该找到 1050 或 1060 (取决于 lower_bound 实现)
        auto msg = bag.read_at("lidar_points", query_ts);

        if (msg) {
            const MySensorData* d = reinterpret_cast<const MySensorData*>(msg->data.data());
            std::cout << "Query TS: " << query_ts << "\n"
                      << "Found TS: " << msg->timestamp << "\n"
                      << "Data: x=" << d->x << ", y=" << d->y << std::endl;
        } else {
            std::cout << "Msg not found!" << std::endl;
        }
    }

    return 0;
}