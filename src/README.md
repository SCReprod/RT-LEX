# RT-LEX: Real-Time Learned Index for eXtreme-scale Time Series Data

RT-LEX is a high-performance storage and indexing system for robotic time series data, featuring a learned index architecture with sliding window recovery mechanisms.

## Architecture Overview

RT-LEX implements a four-iteration evolution from traditional B+ trees to a sophisticated learned index system:

1. **Version 1**: B+ tree with decoupled file data and metadata
2. **Version 2**: Learned index (PGM-index) with bounded-error piecewise linear models
3. **Version 3**: Second-order difference key compression + key-pointer separation (Wisckey-inspired)
4. **Version 4**: Sliding window dynamic local prefix sum recovery with paged second-order differences

## Core Components

### 1. SegmentedModel (`.model` files)
- Tree-structured piecewise linear models based on PGM-index
- Bottom-up construction with guaranteed error bounds ε
- Mmap persistence with concurrent control only at root nodes
- Supports both batch training and streaming updates

### 2. PagedIndex (`.pck` + `.ptr` files)
- Paged storage of second-order difference compressed key sequences
- Sliding window recovery mechanism for efficient last-mile search
- SIMD-optimized vector comparisons
- Support for both fixed-size and variable-size data

### 3. PointerArray (`.ptr` files)
- Flat array implementation for variable-length data pointers
- Mmap persistence with fast random access
- Synchronized with PagedIndex for consistency

### 4. TopicManager
- Manages multiple data topics (similar to ROS topics)
- Coordinates between models and indexes
- Handles fixed-size vs variable-size data differences

### 5. RTLexSystem
- Top-level system API
- Unified configuration and statistics
- System-level optimization and health checks

## Building the Project

### Prerequisites
- CMake 3.20 or higher
- C++20 compatible compiler (GCC 10+, Clang 12+)
- Linux system with mmap support
- AVX2 instruction set support (for SIMD optimizations)

### Build Instructions

```bash
# Clone the repository
git clone <repository-url>
cd RT-LEX

# Create build directory
mkdir build && cd build

# Configure with CMake
cmake .. -DCMAKE_BUILD_TYPE=Release

# Build the project
make -j$(nproc)

# Run tests
ctest --output-on-failure

# Run examples
./examples/simple_example
```

## Usage Examples

### Basic System Usage

```cpp
#include "core/rt_lex.hpp"

using namespace rtlex::core;

int main() {
    // Create system configuration
    SystemConfig config;
    config.topic_config.model_epsilon = 5.0;
    config.topic_config.page_size = 4096;
    config.topic_config.window_size = 2048;
    
    // Create RT-LEX system
    RTLexSystem system("my_database", config);
    
    // Create a topic for fixed-size data
    system.create_topic("sensor_data", 128); // 128-byte fixed size
    
    // Write data
    uint64_t timestamp = 1609459200000000; // microseconds
    uint8_t data[128] = {0};
    system.write("sensor_data", timestamp, data, sizeof(data));
    
    // Query data
    auto result = system.query("sensor_data", timestamp);
    if (result.found) {
        // Data found at result.data_offset
    }
    
    return 0;
}
```

### Variable-Size Data Example

```cpp
// Create topic for variable-size data (logs, messages, etc.)
system.create_topic("logs", 0); // 0 indicates variable-size data

// Write variable-size data
std::string message = "System started successfully";
system.write("logs", timestamp, message.data(), message.size());
```

## Performance Features

### 1. Learned Index Optimization
- **PGM-index based models** with ε-bounded error guarantees
- **Tree-structured hierarchy** for O(log n) query complexity
- **Streaming updates** without full retraining

### 2. Compression Techniques
- **Second-order difference compression** for monotonic timestamps
- **ZigZag encoding** for signed differences
- **Varint encoding** for efficient storage
- **Page-level compression** with skip pointers

### 3. Memory Management
- **Mmap-based persistence** for zero-copy I/O
- **Sliding window caching** for hot data access
- **SIMD vectorization** for batch operations
- **Lock-free data structures** where possible

### 4. Concurrency Support
- **Reader-writer locks** for model access
- **Per-topic isolation** for parallel operations
- **Atomic counters** for statistics
- **Thread-safe buffer management**

## File Structure

```
RT-LEX/
├── include/                 # Header files
│   ├── common/             # Utilities (bit streams, compression, mmap)
│   ├── model/              # Segmented linear models
│   ├── storage/            # Paged index and pointer arrays
│   └── core/               # System and topic management
├── src/                    # Implementation files
│   ├── common/             # Utility implementations
│   ├── model/              # Model implementations
│   ├── storage/            # Storage implementations
│   └── core/               # Core system implementations
├── tests/                  # Unit and integration tests
├── examples/               # Example programs
├── benchmarks/             # Performance benchmarks
├── third_party/            # External dependencies
└── doc/                    # Documentation and proposals
```

## Testing

The project includes comprehensive tests:

```bash
# Run all tests
cd build
ctest --output-on-failure

# Run specific test
./tests/test_basic
./tests/test_model
./tests/test_storage
./tests/test_system
./tests/test_performance
```

## Benchmarking

Performance benchmarks are available to measure:

1. **Write throughput** (records/second)
2. **Query latency** (microseconds)
3. **Compression ratio** (raw vs compressed)
4. **Memory usage** (RSS, working set)
5. **Concurrent performance** (scalability)

## Configuration Options

### System Configuration
```cpp
struct SystemConfig {
    TopicConfig topic_config;
    // Additional system-wide settings
};
```

### Topic Configuration
```cpp
struct TopicConfig {
    double model_epsilon = 10.0;      // Model error bound
    size_t page_size = 4096;          // Page size in bytes
    size_t window_size = 8192;        // Sliding window size
    size_t flush_threshold = 1000;    // Memory buffer threshold
    size_t initial_training_size = 1000; // Initial model training size
    uint32_t error_bound = 100;       // Query error bound
    bool enable_simd = true;          // Enable SIMD optimizations
};
```

## Roadmap

### Short-term (Next Release)
- [ ] ROS 2 integration
- [ ] Python bindings
- [ ] Docker deployment
- [ ] More compression algorithms

### Medium-term
- [ ] Distributed version
- [ ] GPU acceleration
- [ ] Advanced query operators
- [ ] Time series analytics

### Long-term
- [ ] Machine learning integration
- [ ] Automatic parameter tuning
- [ ] Cloud-native deployment
- [ ] Edge computing optimization

## Contributing

Please read [CONTRIBUTING.md](CONTRIBUTING.md) for details on our code of conduct and the process for submitting pull requests.

## License

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.

## Citation

If you use RT-LEX in your research, please cite:

```bibtex
@inproceedings{rtlex2024,
  title={RT-LEX: Real-Time Learned Index for Robotic Time Series Data},
  author={Your Name},
  booktitle={Proceedings of the ... Conference on ...},
  year={2024}
}
```

## Acknowledgments

- Inspired by PGM-index (VLDB 2022)
- Builds upon ideas from Wisckey (FAST 2017)
- Thanks to the ROS community for inspiration
- Supported by research grants from ...