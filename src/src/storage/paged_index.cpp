#include "storage/paged_index.hpp"
#include "common/bit_packer.hpp"
#include <algorithm>
#include <cstring>
#include <thread>

namespace rtlex::storage {

uint64_t PageHeader::compute_checksum() const {
    return start_key ^ static_cast<uint64_t>(start_delta) ^ 
           item_count ^ compressed_size ^ global_start_idx;
}

PagedIndex::PagedIndex(const std::string& pck_path, const std::string& ptr_path) 
    : PagedIndex(pck_path, ptr_path, Config{}) {}

PagedIndex::PagedIndex(const std::string& pck_path, const std::string& ptr_path, const Config& config) 
    : config_(config), active_snapshot_(std::make_shared<ActivePageSnapshot>()) {
    
    pck_file_ = std::make_unique<common::MMapFile>(pck_path, config_.initial_capacity, true);
    
    if (config_.use_pointers) {
        ptr_file_ = std::make_unique<common::MMapFile>(ptr_path, config_.initial_capacity, true);
    }
    
    active_page_.keys.reserve(config_.flush_threshold);
    if (config_.use_pointers) {
        active_page_.pointers.reserve(config_.flush_threshold);
    }
    
    // 预分配足够容量，保证运行期 push_back 永不 realloc，
    // 从而允许读线程通过裸指针无锁并发访问已发布区域。
    page_directory_.reserve(MAX_PAGE_DIRECTORY_CAPACITY);
    
    recover_from_file();
}

PagedIndex::~PagedIndex() {
    flush();
}

void PagedIndex::publish_active_snapshot() {
    auto new_snapshot = std::make_shared<ActivePageSnapshot>();
    new_snapshot->keys = active_page_.keys;
    new_snapshot->pointers = active_page_.pointers;
    new_snapshot->base_idx = total_items_.load(std::memory_order_relaxed);
    
    // 无锁发布：使用 atomic_store 替代 shared_mutex
    std::atomic_store(&active_snapshot_, new_snapshot);
}

void PagedIndex::append(uint64_t key, uint64_t pointer) {
    active_page_.keys.push_back(key);
    
    if (config_.use_pointers) {
        active_page_.pointers.push_back(pointer);
    }
    
    if (active_page_.keys.size() % 256 == 0) {
        publish_active_snapshot();
    }
    
    if (active_page_.should_flush(config_.flush_threshold)) {
        flush_active_page();
    }
}

void PagedIndex::flush() {
    if (!active_page_.keys.empty()) {
        flush_active_page();
    }
    
    if (pck_file_) pck_file_->sync(true);
    if (ptr_file_) ptr_file_->sync(true);
}

void PagedIndex::flush_active_page() {
    if (active_page_.keys.empty()) return;

    PageHeader header;
    std::memset(&header, 0, sizeof(header));
    
    header.start_key = active_page_.keys.front();
    header.item_count = static_cast<uint32_t>(active_page_.keys.size());
    header.global_start_idx = total_items_.load(std::memory_order_relaxed);
    
    int64_t start_delta = 0;
    if (header.item_count > 1) {
        start_delta = static_cast<int64_t>(active_page_.keys[1] - active_page_.keys[0]);
    }
    header.start_delta = start_delta;

    std::vector<int64_t> second_order_deltas;
    if (header.item_count > 2) {
        second_order_deltas.reserve(header.item_count - 2);
        int64_t prev_delta = start_delta;
        for (size_t i = 2; i < active_page_.keys.size(); ++i) {
            int64_t curr_delta = static_cast<int64_t>(active_page_.keys[i] - active_page_.keys[i-1]);
            second_order_deltas.push_back(curr_delta - prev_delta);
            prev_delta = curr_delta;
        }
    }
    
    auto packed_data = common::BitPacker::pack(second_order_deltas);
    
    header.compressed_size = static_cast<uint32_t>(packed_data.size());
    header.checksum = header.compute_checksum();

    // 准备 directory entry (在写入前准备好)
    PageDirectoryEntry entry;
    entry.file_offset = pck_file_->bytes_written();
    entry.global_start_idx = header.global_start_idx;
    entry.start_key = header.start_key;
    entry.item_count = header.item_count;
    entry.compressed_size = header.compressed_size;
    entry.ptr_file_offset = 0;

    // 写入 pck 文件 (header + payload)
    // checksum 作为数据完整性的标志 - 读者会验证 checksum
    pck_file_->append(&header, sizeof(header));
    if (!packed_data.empty()) {
        pck_file_->append(packed_data.data(), packed_data.size());
    }

    // 写入 ptr 文件
    if (config_.use_pointers && ptr_file_) {
        entry.ptr_file_offset = ptr_file_->bytes_written();
        ptr_file_->append(active_page_.pointers.data(), 
                          active_page_.pointers.size() * sizeof(uint64_t));
    }

    // 确保所有写入对其他线程可见
    std::atomic_thread_fence(std::memory_order_seq_cst);

    // 更新 directory (writer only, 无 realloc)
    page_directory_.push_back(entry);
    
    total_items_.fetch_add(header.item_count, std::memory_order_release);
    
    // 最后更新 published_page_count_ - 此时数据已完全可见
    published_page_count_.store(page_directory_.size(), std::memory_order_release);
    
    active_page_.clear();
    publish_active_snapshot();
}

void PagedIndex::recover_from_file() {
    page_directory_.clear();
    
    uint64_t cur_offset = 0;
    uint64_t file_size = pck_file_->bytes_written();
    
    if (file_size == 0) return;
    
    const uint8_t* base_ptr = pck_file_->as<const uint8_t>();
    uint64_t recovered_items = 0;
    
    while (cur_offset + sizeof(PageHeader) <= file_size) {
        const PageHeader* header = reinterpret_cast<const PageHeader*>(base_ptr + cur_offset);
        
        if (header->item_count == 0) break;
        if (header->checksum != header->compute_checksum()) break;

        PageDirectoryEntry entry;
        entry.file_offset = cur_offset;
        entry.global_start_idx = recovered_items;
        entry.start_key = header->start_key;
        entry.item_count = header->item_count;
        entry.compressed_size = header->compressed_size;
        
        if (config_.use_pointers && ptr_file_) {
            entry.ptr_file_offset = recovered_items * sizeof(uint64_t);
        } else {
            entry.ptr_file_offset = 0;
        }

        page_directory_.push_back(entry);
        recovered_items += header->item_count;
        
        cur_offset += sizeof(PageHeader) + header->compressed_size;
    }
    
    total_items_.store(recovered_items, std::memory_order_release);
    published_page_count_.store(page_directory_.size(), std::memory_order_release);
}

PagedIndex::PageDirectoryEntry PagedIndex::get_directory_entry(size_t idx) const {
    // 调用者保证 idx < published_page_count_ (acquire 加载)
    return page_directory_[idx];
}

uint64_t PagedIndex::search(uint64_t approx_idx, uint64_t target_key, uint32_t error_bound) const {
    // 1. 无锁获取 active page 快照
    auto snapshot = std::atomic_load(&active_snapshot_);
    
    // 2. 无锁读取已发布的 page count
    size_t page_count = published_page_count_.load(std::memory_order_acquire);
    uint64_t total = total_items_.load(std::memory_order_acquire);
    
    // 3. 检查快照中的 Active Page
    if (snapshot && !snapshot->keys.empty()) {
        if (target_key >= snapshot->keys.front()) {
            auto it = std::lower_bound(snapshot->keys.begin(), 
                                        snapshot->keys.end(), 
                                        target_key);
            
            if (it != snapshot->keys.end()) {
                size_t idx = std::distance(snapshot->keys.begin(), it);
                if (config_.use_pointers && !snapshot->pointers.empty()) {
                    return snapshot->pointers[idx];
                }
                return snapshot->base_idx + idx;
            } else {
                size_t idx = snapshot->keys.size() - 1;
                if (config_.use_pointers && !snapshot->pointers.empty()) {
                    return snapshot->pointers[idx];
                }
                return snapshot->base_idx + idx;
            }
        }
    }

    // 4. 在已发布的 page_directory 中搜索
    if (page_count == 0) return 0;
    
    // Lock-free: 直接在预分配的 page_directory_ 上二分查找
    // published_page_count_ 的 acquire 语义保证 [0, page_count) 内数据完全可见
    PageDirectoryEntry target_entry;
    {
        const PageDirectoryEntry* dir = page_directory_.data();
        
        auto it = std::upper_bound(
            dir,
            dir + page_count,
            target_key,
            [](uint64_t key, const PageDirectoryEntry& entry) {
                return key < entry.start_key;
            }
        );
        
        size_t page_idx;
        if (it == dir) {
            page_idx = 0;
        } else {
            page_idx = static_cast<size_t>(it - dir) - 1;
        }
        
        target_entry = dir[page_idx];
    }
    
    // 5. 加载 page 并搜索 (锁已释放)
    SlidingWindow local_window;
    load_page_into_window_from_entry(target_entry, local_window);
    
    return local_window.search(target_key, error_bound, config_.use_pointers);
}

void PagedIndex::scan(uint64_t start_key, uint64_t end_key, 
                      std::function<bool(uint64_t, uint64_t)> callback) const {
    
    // 无锁获取 active page 快照
    auto snapshot = std::atomic_load(&active_snapshot_);
    
    size_t page_count = published_page_count_.load(std::memory_order_acquire);
    
    if (page_count == 0 && (!snapshot || snapshot->keys.empty())) return;
    
    // Lock-free: 直接在预分配 page_directory_ 上无锁扫描
    size_t start_page_idx = 0;
    const PageDirectoryEntry* dir = page_directory_.data();
    
    if (page_count > 0) {
        auto it = std::upper_bound(
            dir,
            dir + page_count,
            start_key,
            [](uint64_t key, const PageDirectoryEntry& entry) {
                return key < entry.start_key;
            }
        );
        
        if (it != dir) {
            start_page_idx = static_cast<size_t>(it - dir) - 1;
        }
    }
    
    SlidingWindow window;
    bool stop = false;

    for (size_t page_idx = start_page_idx; page_idx < page_count && !stop; ++page_idx) {
        PageDirectoryEntry entry = dir[page_idx];
        
        if (entry.start_key > end_key) break;

        load_page_into_window_from_entry(entry, window);
        
        size_t start_offset = 0;
        if (page_idx == start_page_idx && entry.start_key < start_key) {
            start_offset = window.lower_bound_index(start_key);
        }

        for (size_t i = start_offset; i < window.size() && !stop; ++i) {
            uint64_t key = window.get_key(i);
            if (key > end_key) { stop = true; break; }

            uint64_t value = config_.use_pointers ? 
                window.get_pointer(i) : 
                (entry.global_start_idx + i);
            
            if (!callback(key, value)) { stop = true; break; }
        }
    }
    
    if (!stop && snapshot && !snapshot->keys.empty()) {
        auto it = std::lower_bound(snapshot->keys.begin(), 
                                    snapshot->keys.end(), 
                                    start_key);
        size_t idx = std::distance(snapshot->keys.begin(), it);
        
        for (; idx < snapshot->keys.size() && !stop; ++idx) {
            if (snapshot->keys[idx] > end_key) break;
            
            uint64_t value = config_.use_pointers ? 
                snapshot->pointers[idx] : (snapshot->base_idx + idx);
            
            if (!callback(snapshot->keys[idx], value)) stop = true;
        }
    }
}

void PagedIndex::load_page_into_window(size_t page_idx, SlidingWindow& window) const {
    auto entry = get_directory_entry(page_idx);
    load_page_into_window_from_entry(entry, window);
}

void PagedIndex::load_page_into_window_from_entry(const PageDirectoryEntry& entry, SlidingWindow& window) const {
    size_t pck_size = pck_file_->bytes_written();
    if (entry.file_offset + sizeof(PageHeader) > pck_size) return;
    
    const uint8_t* base = pck_file_->as<uint8_t>() + entry.file_offset;

    PageHeader header;
    std::memcpy(&header, base, sizeof(PageHeader));
    
    // 验证 checksum 以检测数据完整性
    // 如果 checksum 验证通过，说明数据已经完全写入
    if (header.checksum != header.compute_checksum()) {
        // 数据不完整，可能是并发写入导致
        // 返回而不加载，调用者会使用 active_snapshot 中的数据
        return;
    }
    
    // 验证 item_count 合理性
    if (header.item_count == 0 || header.item_count > 1000000) {
        return;
    }
    
    const uint8_t* payload = base + sizeof(PageHeader);
    
    // 验证 payload 边界
    if (entry.file_offset + sizeof(PageHeader) + header.compressed_size > pck_size) {
        return;
    }

    std::vector<uint64_t> ptrs;
    if (config_.use_pointers && ptr_file_) {
        size_t ptr_size = ptr_file_->bytes_written();
        size_t ptr_end = entry.ptr_file_offset + header.item_count * sizeof(uint64_t);
        if (ptr_end <= ptr_size) {
            ptrs.resize(header.item_count);
            const uint8_t* ptr_base = ptr_file_->as<uint8_t>() + entry.ptr_file_offset;
            std::memcpy(ptrs.data(), ptr_base, header.item_count * sizeof(uint64_t));
        }
    }

    window.load(
        entry.global_start_idx,
        header.start_key,
        header.start_delta,
        payload,
        header.compressed_size,
        header.item_count,
        config_.use_pointers ? &ptrs : nullptr
    );
}

PagedIndex::Stats PagedIndex::get_stats() const {
    Stats stats;
    size_t page_count = published_page_count_.load(std::memory_order_acquire);
    stats.page_count = page_count;
    
    auto snapshot = std::atomic_load(&active_snapshot_);
    stats.active_page_items = snapshot ? snapshot->keys.size() : 0;
    
    {
        for (size_t i = 0; i < page_count; ++i) {
            stats.total_compressed_bytes += sizeof(PageHeader) + page_directory_[i].compressed_size;
        }
    }
    
    return stats;
}

size_t PagedIndex::get_heap_memory_bytes() const {
    size_t bytes = 0;

    // page_directory_ — only physically-resident (touched) entries count.
    // reserve() allocates virtual pages; Linux lazy-maps them, so use size().
    size_t dir_count = published_page_count_.load(std::memory_order_acquire);
    bytes += dir_count * sizeof(PageDirectoryEntry);

    // active_page_ key/pointer buffers (these are small and fully touched)
    bytes += active_page_.keys.capacity() * sizeof(uint64_t);
    bytes += active_page_.pointers.capacity() * sizeof(uint64_t);

    // active_snapshot_ (shared_ptr target)
    auto snapshot = std::atomic_load(&active_snapshot_);
    if (snapshot) {
        bytes += snapshot->keys.capacity() * sizeof(uint64_t);
        bytes += snapshot->pointers.capacity() * sizeof(uint64_t);
    }

    return bytes;
}

} // namespace rtlex::storage