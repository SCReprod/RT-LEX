#pragma once

#include "common/types.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace rtlex_bench {

class TopicMetadataLoader {
public:
    // 从 CSV 文件加载 topic 元数据
    static std::vector<TopicInfo> load_from_csv(const std::string& csv_path);
    
    // 获取所有定长 topic
    static std::vector<TopicInfo> get_fixed_topics(const std::vector<TopicInfo>& topics);
    
    // 获取所有变长 topic  
    static std::vector<TopicInfo> get_variable_topics(const std::vector<TopicInfo>& topics);
    
    // 构建 topic_name -> TopicInfo 的映射
    static std::unordered_map<std::string, TopicInfo> build_topic_map(
        const std::vector<TopicInfo>& topics);
};

}  // namespace rtlex_bench