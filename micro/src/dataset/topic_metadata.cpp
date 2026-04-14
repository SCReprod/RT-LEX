#include "dataset/topic_metadata.hpp"
#include <fstream>
#include <sstream>
#include <iostream>
#include <algorithm>

namespace rtlex_bench {

std::vector<TopicInfo> TopicMetadataLoader::load_from_csv(const std::string& csv_path) {
    std::vector<TopicInfo> topics;
    std::ifstream file(csv_path);
    
    if (!file.is_open()) {
        std::cerr << "[Error] Cannot open topic metadata file: " << csv_path << std::endl;
        return topics;
    }
    
    std::string line;
    // 跳过表头
    std::getline(file, line);
    
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        
        std::istringstream iss(line);
        std::string token;
        std::vector<std::string> tokens;
        
        while (std::getline(iss, token, ',')) {
            tokens.push_back(token);
        }
        
        if (tokens.size() < 9) continue;
        
        TopicInfo info;
        info.name = tokens[0];
        info.msg_type = tokens[1];
        info.is_fixed_length = (tokens[2] == "FIXED");
        info.message_count = std::stoull(tokens[3]);
        info.frequency_hz = std::stod(tokens[4]);
        info.avg_size = std::stod(tokens[5]);
        info.size_std = std::stod(tokens[6]);
        info.jitter_us = std::stod(tokens[7]);
        
        if (info.is_fixed_length) {
            info.fixed_size = static_cast<uint32_t>(info.avg_size);
        } else {
            info.fixed_size = 0;
        }
        
        topics.push_back(info);
    }
    
    std::cout << "[TopicMetadata] Loaded " << topics.size() << " topics from " << csv_path << std::endl;
    return topics;
}

std::vector<TopicInfo> TopicMetadataLoader::get_fixed_topics(const std::vector<TopicInfo>& topics) {
    std::vector<TopicInfo> result;
    std::copy_if(topics.begin(), topics.end(), std::back_inserter(result),
                 [](const TopicInfo& t) { return t.is_fixed_length; });
    return result;
}

std::vector<TopicInfo> TopicMetadataLoader::get_variable_topics(const std::vector<TopicInfo>& topics) {
    std::vector<TopicInfo> result;
    std::copy_if(topics.begin(), topics.end(), std::back_inserter(result),
                 [](const TopicInfo& t) { return !t.is_fixed_length; });
    return result;
}

std::unordered_map<std::string, TopicInfo> TopicMetadataLoader::build_topic_map(
    const std::vector<TopicInfo>& topics) {
    std::unordered_map<std::string, TopicInfo> result;
    for (const auto& t : topics) {
        result[t.name] = t;
    }
    return result;
}

}  // namespace rtlex_bench