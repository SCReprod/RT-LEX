#include "core/rt_lex.hpp"
#include <stdexcept>

namespace rtlex {

Bag::Bag() = default;

Bag::~Bag() {
    close();
}

void Bag::open(const std::string& path, BagMode mode) {
    if (is_open_) {
        throw std::runtime_error("Bag is already open");
    }
    manager_ = std::make_unique<core::TopicManager>(path);
    path_ = path;
    mode_ = mode;
    is_open_ = true;
}

void Bag::close() {
    if (!is_open_) return;
    manager_.reset();
    is_open_ = false;
}

// [NEW] 实现 register_topic
void Bag::register_topic(const std::string& topic, bool is_fixed_length, uint32_t fixed_size) {
    if (!is_open_) throw std::runtime_error("Bag is not open");
    if (mode_ == BagMode::Read) throw std::runtime_error("Cannot register topic in Read mode");
    
    manager_->register_topic(topic, is_fixed_length, fixed_size);
}

void Bag::write(const std::string& topic, uint64_t timestamp, const void* data, size_t size) {
    if (!is_open_) throw std::runtime_error("Bag is not open");
    if (mode_ == BagMode::Read) throw std::runtime_error("Bag is open in Read mode");

    manager_->append(topic, timestamp, data, size);
}

void Bag::write(const std::string& topic, uint64_t timestamp, const std::vector<uint8_t>& data) {
    write(topic, timestamp, data.data(), data.size());
}

std::optional<storage::Message> Bag::read_at(const std::string& topic, uint64_t timestamp) {
    if (!is_open_) throw std::runtime_error("Bag is not open");
    return manager_->read_message(topic, timestamp);
}

std::vector<storage::Message> Bag::read_messages(const std::string& topic, uint64_t start_ts, uint64_t end_ts) {
    if (!is_open_) throw std::runtime_error("Bag is not open");
    return manager_->read_messages(topic, start_ts, end_ts);
}

size_t Bag::get_memory_usage_bytes() const {
    if (!is_open_ || !manager_) return 0;
    return manager_->get_memory_usage_bytes();
}

} // namespace rtlex