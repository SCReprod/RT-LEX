#include "core/backend_metadata.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <mutex>
#include <shared_mutex>

namespace rtlex::core {

MetadataManager::MetadataManager(const std::string& workspace_path) 
    : workspace_path_(workspace_path) {
    load();
}

MetadataManager::~MetadataManager() {
    save();
}

void MetadataManager::update_topic(const std::string& name, uint64_t timestamp) {
    std::unique_lock lock(mutex_);
    if (topics_.find(name) == topics_.end()) {
        topics_[name].name = name;
    }
    topics_[name].update(timestamp);
}

// [NEW] 注册 Topic 实现
void MetadataManager::register_topic(const std::string& name, bool is_fixed, uint32_t size) {
    std::unique_lock lock(mutex_);
    // 如果不存在则创建，如果存在则更新属性
    if (topics_.find(name) == topics_.end()) {
        topics_[name].name = name;
    }
    topics_[name].is_fixed_length = is_fixed;
    topics_[name].fixed_record_size = size;
}

bool MetadataManager::has_topic(const std::string& name) const {
    std::shared_lock lock(mutex_);
    return topics_.find(name) != topics_.end();
}

TopicMetadata MetadataManager::get_metadata(const std::string& name) const {
    std::shared_lock lock(mutex_);
    auto it = topics_.find(name);
    if (it != topics_.end()) {
        return it->second;
    }
    return TopicMetadata();
}

void MetadataManager::save() {
    std::shared_lock lock(mutex_);
    std::string path = workspace_path_ + "/metadata.yaml";
    std::ofstream ofs(path);
    if (!ofs.is_open()) return;

    ofs << "rt_lex_storage:\n";
    ofs << "  version: 1.1\n"; // Version bump
    ofs << "  topics:\n";

    for (const auto& [name, meta] : topics_) {
        ofs << "    - name: " << name << "\n";
        ofs << "      message_count: " << meta.message_count << "\n";
        ofs << "      start_time: " << meta.start_time << "\n";
        ofs << "      end_time: " << meta.end_time << "\n";
        // [NEW] Save fixed length info
        ofs << "      is_fixed_length: " << (meta.is_fixed_length ? "true" : "false") << "\n";
        ofs << "      fixed_record_size: " << meta.fixed_record_size << "\n";
    }
    
    ofs.flush();
    ofs.close();
}

void MetadataManager::load() {
    std::unique_lock lock(mutex_);
    std::string path = workspace_path_ + "/metadata.yaml";
    std::ifstream ifs(path);
    if (!ifs.is_open()) return;

    std::string line;
    TopicMetadata current_meta;
    bool parsing_topic = false;

    topics_.clear();

    while (std::getline(ifs, line)) {
        line.erase(0, line.find_first_not_of(" \t"));
        line.erase(line.find_last_not_of(" \t") + 1);

        if (line.rfind("- name:", 0) == 0) {
            if (parsing_topic && !current_meta.name.empty()) {
                topics_[current_meta.name] = current_meta;
            }
            parsing_topic = true;
            current_meta = TopicMetadata();
            
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                current_meta.name = line.substr(colon + 1);
                current_meta.name.erase(0, current_meta.name.find_first_not_of(" "));
            }
        } 
        else if (parsing_topic) {
            if (line.rfind("message_count:", 0) == 0) {
                current_meta.message_count = std::stoull(line.substr(14));
            } else if (line.rfind("start_time:", 0) == 0) {
                current_meta.start_time = std::stoull(line.substr(11));
            } else if (line.rfind("end_time:", 0) == 0) {
                current_meta.end_time = std::stoull(line.substr(9));
            } 
            // [NEW] Load fixed length info
            else if (line.rfind("is_fixed_length:", 0) == 0) {
                std::string val = line.substr(16);
                val.erase(0, val.find_first_not_of(" "));
                current_meta.is_fixed_length = (val == "true");
            } else if (line.rfind("fixed_record_size:", 0) == 0) {
                current_meta.fixed_record_size = std::stoul(line.substr(18));
            }
        }
    }
    if (parsing_topic && !current_meta.name.empty()) {
        topics_[current_meta.name] = current_meta;
    }
}

} // namespace rtlex::core