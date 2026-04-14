#include "benchmark/benchmark_runner.hpp"
#include "engine/engine_factory.hpp"
#include <getopt.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace rtlex_bench;

namespace {

BenchmarkMode parse_mode(const std::string& mode) {
    if (mode == "write") return BenchmarkMode::WRITE_ONLY;
    if (mode == "read") return BenchmarkMode::READ_ONLY;
    if (mode == "mixed") return BenchmarkMode::MIXED_RW;
    throw std::invalid_argument("Unknown mode: " + mode);
}

AccessPattern parse_pattern(const std::string& pattern) {
    if (pattern == "random") return AccessPattern::RANDOM_RANGE;
    if (pattern == "seq" || pattern == "sequential") return AccessPattern::SEQUENTIAL_SCAN;
    if (pattern == "loop") return AccessPattern::LOOP_CLOSURE;
    if (pattern == "sync") return AccessPattern::TEMPORAL_SYNC;
    if (pattern == "recent") return AccessPattern::RECENT_WINDOW;
    if (pattern == "keyframe") return AccessPattern::KEYFRAME_ACCESS;
    throw std::invalid_argument("Unknown pattern: " + pattern);
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "\nRequired:\n"
              << "  -e, --engine <name>     Storage engine (rtlex, rocksdb, mcap, rosfs, rosbag)\n"
              << "  -d, --dataset <path>    Path to converted dataset directory\n"
              << "  -n, --name <name>       Dataset name (e.g., Circle_01)\n"
              << "  -m, --meta <path>       Path to topic metadata CSV\n"
              << "\nOptional:\n"
              << "  -o, --output <dir>      Output directory (default: ./output)\n"
              << "  -M, --mode <mode>       Benchmark mode: write, read, mixed (default: write)\n"
              << "  -p, --pattern <pattern> Access pattern: random, seq, loop, sync, recent, keyframe (default: loop)\n"
              << "  -t, --threads <num>     Number of read threads (default: 4)\n"
              << "  -q, --queries <num>     Number of queries for read benchmark (default: 10000)\n"
              << "  -r, --range <ns>        Query range in nanoseconds (default: 100000000)\n"
              << "  -h, --help              Show this help\n"
              << "\nAvailable engines: ";

    for (const auto& e : EngineFactory::available_engines()) {
        std::cout << e << " ";
    }
    std::cout << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    BenchmarkConfig config;
    config.output_dir = "./output";

    static struct option long_options[] = {
        {"engine",   required_argument, nullptr, 'e'},
        {"dataset",  required_argument, nullptr, 'd'},
        {"name",     required_argument, nullptr, 'n'},
        {"meta",     required_argument, nullptr, 'm'},
        {"output",   required_argument, nullptr, 'o'},
        {"mode",     required_argument, nullptr, 'M'},
        {"pattern",  required_argument, nullptr, 'p'},
        {"threads",  required_argument, nullptr, 't'},
        {"queries",  required_argument, nullptr, 'q'},
        {"range",    required_argument, nullptr, 'r'},
        {"help",     no_argument,       nullptr, 'h'},
        {nullptr,     0,                 nullptr,  0 }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "e:d:n:m:o:M:p:t:q:r:h", long_options, nullptr)) != -1) {
        try {
            switch (opt) {
                case 'e':
                    config.engine_name = optarg;
                    break;
                case 'd':
                    config.dataset_path = optarg;
                    break;
                case 'n':
                    config.dataset_name = optarg;
                    break;
                case 'm':
                    config.topic_meta_path = optarg;
                    break;
                case 'o':
                    config.output_dir = optarg;
                    break;
                case 'M':
                    config.mode = parse_mode(optarg);
                    break;
                case 'p':
                    config.access_pattern = parse_pattern(optarg);
                    break;
                case 't':
                    config.read_threads = std::stoi(optarg);
                    break;
                case 'q':
                    config.num_queries = static_cast<size_t>(std::stoull(optarg));
                    break;
                case 'r':
                    config.query_range_ns = static_cast<uint64_t>(std::stoull(optarg));
                    break;
                case 'h':
                default:
                    print_usage(argv[0]);
                    return 0;
            }
        } catch (const std::exception& ex) {
            std::cerr << "[Error] " << ex.what() << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (config.engine_name.empty() || config.dataset_path.empty() ||
        config.dataset_name.empty() || config.topic_meta_path.empty()) {
        std::cerr << "[Error] Missing required arguments.\n";
        print_usage(argv[0]);
        return 1;
    }

    auto engines = EngineFactory::available_engines();
    if (std::find(engines.begin(), engines.end(), config.engine_name) == engines.end()) {
        std::cerr << "[Error] Unsupported engine: " << config.engine_name << "\n";
        print_usage(argv[0]);
        return 1;
    }

    try {
        std::filesystem::create_directories(config.output_dir);

        BenchmarkRunner runner(config);
        runner.run();
    } catch (const std::exception& ex) {
        std::cerr << "[Fatal] " << ex.what() << "\n";
        return 1;
    }

    return 0;
}
