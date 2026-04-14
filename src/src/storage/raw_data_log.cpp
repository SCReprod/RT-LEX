#include "storage/raw_data_log.hpp"
#include <cstring>

namespace rtlex::storage {

constexpr uint8_t OP_MSG_DATA = 0x02; 

RawDataLog::RawDataLog(const std::string& path, std::optional<size_t> fixed_data_size) 
    : file_(path, true), fixed_data_size_(fixed_data_size) {}

RawDataLog::~RawDataLog() {
    file_.sync(false);
}

std::optional<size_t> RawDataLog::get_record_stride() const {
    if (fixed_data_size_.has_value()) {
        return sizeof(RecordHeader) + fixed_data_size_.value();
    }
    return std::nullopt;
}

uint64_t RawDataLog::append(uint64_t timestamp, const void* data, size_t size) {
    RecordHeader header;
    std::memset(&header, 0, sizeof(header));  // 清零，包括 reserved
    header.op = OP_MSG_DATA;
    header.timestamp = timestamp;

    uint64_t start_offset;

    // thread_local 复用 buffer: 消除每条消息的 malloc/free 开销，
    // 在多线程混合读写场景下避免内存分配器锁争用。
    thread_local std::vector<uint8_t> buf;

    if (fixed_data_size_.has_value()) {
        // 固定长度：header + data
        size_t total_size = sizeof(header) + fixed_data_size_.value();
        buf.resize(total_size);
        
        std::memcpy(buf.data(), &header, sizeof(header));
        std::memcpy(buf.data() + sizeof(header), data, fixed_data_size_.value());
        
        start_offset = file_.append(buf.data(), total_size);
    } else {
        // 变长：header_len + header + data_len + data
        uint32_t header_len = sizeof(RecordHeader);
        uint32_t data_len = static_cast<uint32_t>(size);
        
        size_t total_size = sizeof(header_len) + sizeof(header) + sizeof(data_len) + size;
        buf.resize(total_size);
        
        size_t offset = 0;
        std::memcpy(buf.data() + offset, &header_len, sizeof(header_len));
        offset += sizeof(header_len);
        std::memcpy(buf.data() + offset, &header, sizeof(header));
        offset += sizeof(header);
        std::memcpy(buf.data() + offset, &data_len, sizeof(data_len));
        offset += sizeof(data_len);
        std::memcpy(buf.data() + offset, data, size);
        
        start_offset = file_.append(buf.data(), total_size);
    }

    return start_offset;
}

std::optional<Message> RawDataLog::read(uint64_t offset) const {
    size_t file_size = file_.bytes_written();
    if (offset >= file_size) return std::nullopt;

    if (fixed_data_size_.has_value()) {
        // 固定长度记录
        size_t record_size = sizeof(RecordHeader) + fixed_data_size_.value();
        if (offset + record_size > file_size) return std::nullopt;
        
        std::vector<uint8_t> buf(record_size);
        ssize_t n = file_.read_at(buf.data(), record_size, offset);
        if (n < 0 || static_cast<size_t>(n) != record_size) return std::nullopt;
        
        const RecordHeader* header = reinterpret_cast<const RecordHeader*>(buf.data());
        if (header->op != OP_MSG_DATA) return std::nullopt;
        
        Message msg;
        msg.timestamp = header->timestamp;
        msg.data.resize(fixed_data_size_.value());
        std::memcpy(msg.data.data(), buf.data() + sizeof(RecordHeader), fixed_data_size_.value());
        
        return msg;
    } else {
        // 变长记录：先读 header_len
        uint32_t header_len;
        if (file_.read_at(&header_len, sizeof(header_len), offset) != sizeof(header_len)) {
            return std::nullopt;
        }
        
        // 读 header
        if (offset + sizeof(header_len) + header_len > file_size) return std::nullopt;
        
        RecordHeader header;
        if (file_.read_at(&header, sizeof(header), offset + sizeof(header_len)) != sizeof(header)) {
            return std::nullopt;
        }
        if (header.op != OP_MSG_DATA) return std::nullopt;
        
        // 读 data_len
        uint64_t data_len_offset = offset + sizeof(header_len) + header_len;
        uint32_t data_len;
        if (file_.read_at(&data_len, sizeof(data_len), data_len_offset) != sizeof(data_len)) {
            return std::nullopt;
        }
        
        // 读 data
        uint64_t data_offset = data_len_offset + sizeof(data_len);
        if (data_offset + data_len > file_size) return std::nullopt;
        
        Message msg;
        msg.timestamp = header.timestamp;
        msg.data.resize(data_len);
        if (file_.read_at(msg.data.data(), data_len, data_offset) != static_cast<ssize_t>(data_len)) {
            return std::nullopt;
        }
        
        return msg;
    }
}

size_t RawDataLog::size() const {
    return file_.bytes_written();
}

} // namespace rtlex::storage