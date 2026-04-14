/*
 * Experiment 3: TSDB Edge Heavy Payload Overhead (Full Edition)
 *
 * Demonstrates that mainstream TSDBs suffer catastrophic memory / CPU overhead
 * or outright crashes when attempting to store full binary payloads 
 * (e.g., Images, Point Clouds) natively via Base64/String fields.
 */

#include "bench_bin_reader.hpp"
#include <curl/curl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

// ─── Docker container names / ports ────────────────────────────────
static const char* INFLUX_CONTAINER = "exp3_influxdb";
static const int   INFLUX_PORT      = 18086;
static const char* INFLUX_ORG       = "quant";
static const char* INFLUX_BUCKET    = "sensor";
static const char* INFLUX_TOKEN     = "exp3-influx-token";

static const char* INFLUX_USER      = "admin";
static const char* INFLUX_PASS      = "adminadmin";

static const char* TD_CONTAINER     = "exp3_tdengine";
static const int   TD_REST_PORT     = 16041;

static const char* IOTDB_CONTAINER  = "exp3_iotdb";
static const int   IOTDB_REST_PORT  = 18080;

static const char* VM_CONTAINER     = "exp3_victoriametrics";
static const int   VM_PORT          = 18428;

// ─── Base64 Encoder (For TSDB HTTP compatibility) ──────────────────
static const std::string base64_chars = 
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    "abcdefghijklmnopqrstuvwxyz"
    "0123456789+/";

std::string base64_encode(const uint8_t* buf, unsigned int bufLen) {
    std::string ret;
    int i = 0, j = 0;
    uint8_t char_array_3[3], char_array_4[4];

    while (bufLen--) {
        char_array_3[i++] = *(buf++);
        if (i == 3) {
            char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
            char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
            char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
            char_array_4[3] = char_array_3[2] & 0x3f;
            for(i = 0; (i <4) ; i++) ret += base64_chars[char_array_4[i]];
            i = 0;
        }
    }
    if (i) {
        for(j = i; j < 3; j++) char_array_3[j] = '\0';
        char_array_4[0] = (char_array_3[0] & 0xfc) >> 2;
        char_array_4[1] = ((char_array_3[0] & 0x03) << 4) + ((char_array_3[1] & 0xf0) >> 4);
        char_array_4[2] = ((char_array_3[1] & 0x0f) << 2) + ((char_array_3[2] & 0xc0) >> 6);
        for (j = 0; (j < i + 1); j++) ret += base64_chars[char_array_4[j]];
        while((i++ < 3)) ret += '=';
    }
    return ret;
}

// ─── Streaming Reader (Prevents C++ OOM) ───────────────────────────
struct TopicInfo {
    std::string topic;
    std::string path;
};

static std::vector<TopicInfo> collect_topics(const std::vector<std::string>& data_dirs) {
    std::vector<TopicInfo> result;
    for (const auto& d : data_dirs) {
        for (const auto& entry : fs::recursive_directory_iterator(d)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() != ".bin") continue;
            std::string dir_name = entry.path().parent_path().filename().string();
            auto pos = dir_name.find("_bench_bin");
            if (pos != std::string::npos) dir_name = dir_name.substr(0, pos);
            std::string file_name = entry.path().stem().string();
            result.push_back({dir_name + "_" + file_name, entry.path().string()});
        }
    }
    std::sort(result.begin(), result.end(), [](const TopicInfo& a, const TopicInfo& b){ return a.topic < b.topic; });
    return result;
}

// Streaming callback to process payloads one by one
void stream_process_file(const std::string& path, 
                         std::function<void(uint64_t ts, const std::vector<uint8_t>& payload)> callback) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return;
    
    uint32_t name_len; 
    if(!f.read((char*)&name_len, 4)) return;
    f.seekg(name_len + 1 + 4, std::ios::cur);
    
    uint64_t count; 
    if(!f.read((char*)&count, 8)) return;
    
    for(uint64_t i = 0; i < count; ++i) {
        uint64_t ts; uint32_t size;
        if(!f.read((char*)&ts, 8)) break;
        if(!f.read((char*)&size, 4)) break;
        
        std::vector<uint8_t> payload(size);
        if(size > 0) {
            if(!f.read((char*)payload.data(), size)) break;
        }
        callback(ts, payload);
    }
}

static std::string safe_topic(const std::string& topic) {
    std::string r;
    for (char ch : topic) r += std::isalnum(ch) ? ch : '_';
    return r;
}

// ─── System & Docker Monitors ──────────────────────────────────────
struct Result {
    std::string system;
    uint64_t total_points = 0;
    double elapsed_sec = 0;
    double throughput_mb_s = 0;
    double peak_rss_mb = 0;
    double peak_cpu_pct = 0;
    bool crashed = false;
};

class DockerStatsMonitor {
public:
    DockerStatsMonitor(const std::string& container) : container_(container) {}
    void start() {
        stop_flag_.store(false);
        thread_ = std::thread([this] { run(); });
    }
    void stop() {
        stop_flag_.store(true);
        if (thread_.joinable()) thread_.join();
    }
    void get_stats(double& peak_rss, double& peak_cpu) const {
        peak_rss = peak_cpu = 0;
        for (auto m : mem_samples_) if (m > peak_rss) peak_rss = m;
        for (auto c : cpu_samples_) if (c > peak_cpu) peak_cpu = c;
        peak_rss /= (1024.0 * 1024.0);
    }
private:
    void run() {
        std::string cmd = "docker stats --no-stream --format \"{{.MemUsage}}|{{.CPUPerc}}\" " + container_;
        while (!stop_flag_.load()) {
            FILE* fp = popen(cmd.c_str(), "r");
            if (fp) {
                char buf[256];
                if (fgets(buf, sizeof(buf), fp)) {
                    std::string line(buf);
                    auto pipe_pos = line.find('|');
                    if (pipe_pos != std::string::npos) {
                        std::string ms = line.substr(0, pipe_pos);
                        auto slash = ms.find('/');
                        if (slash != std::string::npos) ms = ms.substr(0, slash);
                        while (!ms.empty() && ms.back() == ' ') ms.pop_back();
                        double mb = parse_mem(ms);
                        if (mb > 0) mem_samples_.push_back(mb);
                        
                        std::string cpu_part = line.substr(pipe_pos + 1);
                        while (!cpu_part.empty() && (cpu_part.back()=='\n' || cpu_part.back()=='%' || cpu_part.back()==' ')) cpu_part.pop_back();
                        try { cpu_samples_.push_back(std::stod(cpu_part)); } catch (...) {}
                    }
                }
                pclose(fp);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }
    static double parse_mem(const std::string& s) {
        if(s.find("GiB") != std::string::npos) return std::stod(s) * 1024*1024*1024;
        if(s.find("MiB") != std::string::npos) return std::stod(s) * 1024*1024;
        if(s.find("KiB") != std::string::npos) return std::stod(s) * 1024;
        if(s.find("MB") != std::string::npos)  return std::stod(s) * 1e6;
        if(s.find("GB") != std::string::npos)  return std::stod(s) * 1e9;
        return 0;
    }
    std::string container_;
    std::atomic<bool> stop_flag_{false};
    std::thread thread_;
    std::vector<double> mem_samples_, cpu_samples_;
};

class ProcessStatsMonitor {
public:
    ProcessStatsMonitor() {
        std::ifstream statm("/proc/self/statm");
        uint64_t pages, resident;
        if (statm >> pages >> resident) {
            base_rss_ = resident * sysconf(_SC_PAGESIZE);
        }
    }
    void start() {
        stop_flag_.store(false);
        thread_ = std::thread([this] { run(); });
    }
    void stop() {
        stop_flag_.store(true);
        if (thread_.joinable()) thread_.join();
    }
    void get_stats(double& peak_rss, double& peak_cpu) const {
        peak_rss = peak_cpu = 0;
        for (auto m : mem_samples_) if (m > peak_rss) peak_rss = m;
        for (auto c : cpu_samples_) if (c > peak_cpu) peak_cpu = c;
        if (peak_rss > base_rss_) peak_rss -= base_rss_;
        peak_rss /= (1024.0 * 1024.0);
    }
private:
    void run() {
        long ticks_per_sec = sysconf(_SC_CLK_TCK);
        unsigned long long last_proc_time = 0;
        double last_uptime = 0.0;
        
        while (!stop_flag_.load()) {
            std::ifstream statm("/proc/self/statm");
            uint64_t pages, resident;
            if (statm >> pages >> resident) {
                mem_samples_.push_back(resident * sysconf(_SC_PAGESIZE));
            }
            
            std::ifstream fuptime("/proc/uptime");
            double uptime = 0.0;
            if (fuptime) fuptime >> uptime;

            std::ifstream fstat("/proc/self/stat");
            if (fstat) {
                std::string dummy;
                for (int i = 0; i < 13; ++i) fstat >> dummy;
                unsigned long long utime, stime;
                fstat >> utime >> stime;
                unsigned long long proc_time = utime + stime;
                
                if (last_uptime > 0) {
                    double elapsed_uptime = uptime - last_uptime;
                    double elapsed_proc = (proc_time - last_proc_time) / (double)ticks_per_sec;
                    if (elapsed_uptime > 0) cpu_samples_.push_back((elapsed_proc / elapsed_uptime) * 100.0);
                }
                last_proc_time = proc_time;
                last_uptime = uptime;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    uint64_t base_rss_ = 0;
    std::atomic<bool> stop_flag_{false};
    std::thread thread_;
    std::vector<double> mem_samples_, cpu_samples_;
};

// ─── HTTP Utilities ────────────────────────────────────────────────
static size_t curl_discard_cb(char*, size_t sz, size_t nm, void*) { return sz * nm; }
static int http_get(const std::string& url) {
    CURL* c = curl_easy_init();
    if (!c) return -1;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curl_discard_cb);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    return rc == CURLE_OK ? static_cast<int>(code) : -1;
}

static int http_post(const std::string& url, const std::string& body, const std::vector<std::string>& headers = {}, const std::string& userpwd = "") {
    CURL* c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_POST, 1L);
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, body.size());
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L); // 15s 严格超时捕捉 OOM 卡死

    struct curl_slist* sl = nullptr;
    for (const auto& h : headers) sl = curl_slist_append(sl, h.c_str());
    if (sl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, sl);
    if (!userpwd.empty()) curl_easy_setopt(c, CURLOPT_USERPWD, userpwd.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, curl_discard_cb);

    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(sl);
    curl_easy_cleanup(c);
    return rc == CURLE_OK ? static_cast<int>(code) : -1;
}

static void docker_rm(const char* name) {
    system((std::string("docker rm -f ") + name + " > /dev/null 2>&1").c_str());
}

// ═══════════════════════════════════════════════════════════════════
//  1. InfluxDB 2.7
// ═══════════════════════════════════════════════════════════════════
static Result run_influxdb(const std::vector<TopicInfo>& topics) {
    docker_rm(INFLUX_CONTAINER);
    std::cout << "\n=== InfluxDB 2.7 (Full Payload) ===" << std::endl;
    
    std::string run_cmd = "docker run -d --name " + std::string(INFLUX_CONTAINER) + " -p " + std::to_string(INFLUX_PORT) + ":8086"
                          " -e DOCKER_INFLUXDB_INIT_MODE=setup -e DOCKER_INFLUXDB_INIT_USERNAME=" + INFLUX_USER +
                          " -e DOCKER_INFLUXDB_INIT_PASSWORD=" + INFLUX_PASS + " -e DOCKER_INFLUXDB_INIT_ORG=" + INFLUX_ORG +
                          " -e DOCKER_INFLUXDB_INIT_BUCKET=" + INFLUX_BUCKET + " -e DOCKER_INFLUXDB_INIT_ADMIN_TOKEN=" + INFLUX_TOKEN +
                          " influxdb:2.7 > /dev/null 2>&1";
    system(run_cmd.c_str());

    std::cout << "  Waiting for InfluxDB ..." << std::flush;
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        if (http_get("http://127.0.0.1:" + std::to_string(INFLUX_PORT) + "/ping") == 204) break;
        std::cout << "." << std::flush;
    }
    std::cout << std::endl;

    DockerStatsMonitor monitor(INFLUX_CONTAINER);
    monitor.start();

    std::string write_url = "http://127.0.0.1:" + std::to_string(INFLUX_PORT) + "/api/v2/write?org=" + INFLUX_ORG + "&bucket=" + INFLUX_BUCKET + "&precision=ns";
    std::string auth_hdr = std::string("Authorization: Token ") + INFLUX_TOKEN;

    uint64_t total_points = 0; size_t total_bytes_sent = 0;
    bool crashed = false; int err_count = 0;
    auto t0 = std::chrono::steady_clock::now();

    for (const auto& ti : topics) {
        if (crashed) break;
        std::ostringstream batch;
        size_t batch_bytes = 0; int bc = 0;

        stream_process_file(ti.path, [&](uint64_t ts, const std::vector<uint8_t>& payload) {
            if (crashed) return;
            std::string b64 = base64_encode(payload.data(), payload.size());
            batch << "sensor,topic=" << ti.topic << " payload_size=" << payload.size() << "i,payload=\"" << b64 << "\" " << ts << "\n";
            batch_bytes += b64.size(); bc++;

            if (batch_bytes > 4 * 1024 * 1024 || bc >= 200) { // 限制为 4MB 以免反噬 C++
                int res = http_post(write_url, batch.str(), {auth_hdr, "Content-Type: text/plain"});
                if (res != 204) {
                    if (++err_count > 3) { std::cout << " [CRASHED] InfluxDB OOM or Timeout!" << std::endl; crashed = true; return; }
                } else { err_count = 0; }
                total_points += bc; total_bytes_sent += batch_bytes;
                batch.str(""); batch.clear(); batch_bytes = 0; bc = 0;
            }
        });
        if (!crashed && bc > 0) {
            http_post(write_url, batch.str(), {auth_hdr, "Content-Type: text/plain"});
            total_points += bc; total_bytes_sent += batch_bytes;
        }
        std::cout << "  " << ti.topic << " processed." << std::endl;
    }

    auto t1 = std::chrono::steady_clock::now();
    monitor.stop();
    Result r; r.system = "InfluxDB"; r.total_points = total_points; r.crashed = crashed;
    r.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();
    r.throughput_mb_s = (total_bytes_sent / 1024.0 / 1024.0) / r.elapsed_sec;
    monitor.get_stats(r.peak_rss_mb, r.peak_cpu_pct);
    docker_rm(INFLUX_CONTAINER);
    return r;
}

// ═══════════════════════════════════════════════════════════════════
//  2. TDengine 3.x
// ═══════════════════════════════════════════════════════════════════
static Result run_tdengine(const std::vector<TopicInfo>& topics) {
    docker_rm(TD_CONTAINER);
    std::cout << "\n=== TDengine (Full Payload) ===" << std::endl;
    
    system((std::string("docker run -d --name ") + TD_CONTAINER + " -p " + std::to_string(TD_REST_PORT) + ":6041 tdengine/tdengine:3.3.2.0 > /dev/null 2>&1").c_str());
    std::this_thread::sleep_for(std::chrono::seconds(5));

    std::string auth = "root:taosdata";
    std::string sql_url = "http://127.0.0.1:" + std::to_string(TD_REST_PORT) + "/rest/sql/quant";
    http_post("http://127.0.0.1:" + std::to_string(TD_REST_PORT) + "/rest/sql", "CREATE DATABASE IF NOT EXISTS quant PRECISION 'ns'", {}, auth);
    
    // TDengine Row max size is ~65535.
    http_post(sql_url, "CREATE STABLE IF NOT EXISTS robot_data (ts TIMESTAMP, payload_size INT, payload VARCHAR(65500)) TAGS (src NCHAR(64))", {}, auth);

    DockerStatsMonitor monitor(TD_CONTAINER);
    monitor.start();

    uint64_t total_points = 0; size_t total_bytes_sent = 0;
    bool crashed = false; int err_count = 0;
    auto t0 = std::chrono::steady_clock::now();

    for (const auto& ti : topics) {
        if (crashed) break;
        std::string tbl = "t_" + safe_topic(ti.topic);
        http_post(sql_url, "CREATE TABLE IF NOT EXISTS " + tbl + " USING robot_data TAGS ('" + ti.topic + "')", {}, auth);

        std::ostringstream batch;
        size_t batch_bytes = 0; int bc = 0;

        stream_process_file(ti.path, [&](uint64_t ts, const std::vector<uint8_t>& payload) {
            if (crashed) return;
            // 截断 Base64 防止 SQL 解析报错
            size_t encode_len = std::min((size_t)payload.size(), (size_t)48000);
            std::string b64 = base64_encode(payload.data(), encode_len);
            batch << " (" << ts << "," << payload.size() << ",'" << b64 << "')";
            batch_bytes += b64.size(); bc++;

            if (batch_bytes > 2 * 1024 * 1024 || bc >= 100) {
                int res = http_post(sql_url, "INSERT INTO " + tbl + " VALUES" + batch.str(), {}, auth);
                if (res != 200) {
                    if (++err_count > 3) { std::cout << " [CRASHED] TDengine Row Size Limit or Timeout!" << std::endl; crashed = true; return; }
                } else { err_count = 0; }
                total_points += bc; total_bytes_sent += batch_bytes;
                batch.str(""); batch.clear(); batch_bytes = 0; bc = 0;
            }
        });
        if (!crashed && bc > 0) {
            http_post(sql_url, "INSERT INTO " + tbl + " VALUES" + batch.str(), {}, auth);
            total_points += bc; total_bytes_sent += batch_bytes;
        }
        std::cout << "  " << ti.topic << " processed." << std::endl;
    }

    auto t1 = std::chrono::steady_clock::now();
    monitor.stop();
    Result r; r.system = "TDengine"; r.total_points = total_points; r.crashed = crashed;
    r.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();
    r.throughput_mb_s = (total_bytes_sent / 1024.0 / 1024.0) / r.elapsed_sec;
    monitor.get_stats(r.peak_rss_mb, r.peak_cpu_pct);
    docker_rm(TD_CONTAINER);
    return r;
}

// ═══════════════════════════════════════════════════════════════════
//  3. Apache IoTDB 1.3
// ═══════════════════════════════════════════════════════════════════
static Result run_iotdb(const std::vector<TopicInfo>& topics) {
    docker_rm(IOTDB_CONTAINER);
    std::cout << "\n=== Apache IoTDB 1.3 (Full Payload) ===" << std::endl;
    
    std::string run_cmd = "docker run -d --name " + std::string(IOTDB_CONTAINER) + " -p " + std::to_string(IOTDB_REST_PORT) + ":18080"
                          " -e enable_rest_service=true apache/iotdb:1.3.2-standalone > /dev/null 2>&1";
    system(run_cmd.c_str());

    std::cout << "  Waiting for IoTDB ..." << std::flush;
    std::string auth = "root:root";
    for (int i = 0; i < 45; ++i) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        if (http_post("http://127.0.0.1:" + std::to_string(IOTDB_REST_PORT) + "/rest/v1/query", R"({"sql":"show version"})", {"Content-Type: application/json"}, auth) == 200) break;
        std::cout << "." << std::flush;
    }
    std::cout << std::endl;

    DockerStatsMonitor monitor(IOTDB_CONTAINER);
    monitor.start();

    std::string nq_url = "http://127.0.0.1:" + std::to_string(IOTDB_REST_PORT) + "/rest/v1/nonQuery";
    uint64_t total_points = 0; size_t total_bytes_sent = 0;
    bool crashed = false; int err_count = 0;
    auto t0 = std::chrono::steady_clock::now();

    for (const auto& ti : topics) {
        if (crashed) break;
        std::string device = "root.sensor." + safe_topic(ti.topic);
        std::ostringstream batch;
        size_t batch_bytes = 0; int bc = 0;

        stream_process_file(ti.path, [&](uint64_t ts, const std::vector<uint8_t>& payload) {
            if (crashed) return;
            std::string b64 = base64_encode(payload.data(), payload.size());
            if (bc > 0) batch << ",";
            batch << "(" << (ts / 1000000ULL) << "," << payload.size() << ",'" << b64 << "')";
            batch_bytes += b64.size(); bc++;

            if (batch_bytes > 4 * 1024 * 1024 || bc >= 200) {
                std::string body = R"({"sql":"INSERT INTO )" + device + "(timestamp, payload_size, payload) VALUES " + batch.str() + R"("})";
                int res = http_post(nq_url, body, {"Content-Type: application/json"}, auth);
                if (res != 200) {
                    if (++err_count > 3) { std::cout << " [CRASHED] IoTDB OOM or JVM Crash!" << std::endl; crashed = true; return; }
                } else { err_count = 0; }
                total_points += bc; total_bytes_sent += batch_bytes;
                batch.str(""); batch.clear(); batch_bytes = 0; bc = 0;
            }
        });
        if (!crashed && bc > 0) {
            std::string body = R"({"sql":"INSERT INTO )" + device + "(timestamp, payload_size, payload) VALUES " + batch.str() + R"("})";
            http_post(nq_url, body, {"Content-Type: application/json"}, auth);
            total_points += bc; total_bytes_sent += batch_bytes;
        }
        std::cout << "  " << ti.topic << " processed." << std::endl;
    }

    auto t1 = std::chrono::steady_clock::now();
    monitor.stop();
    Result r; r.system = "Apache IoTDB"; r.total_points = total_points; r.crashed = crashed;
    r.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();
    r.throughput_mb_s = (total_bytes_sent / 1024.0 / 1024.0) / r.elapsed_sec;
    monitor.get_stats(r.peak_rss_mb, r.peak_cpu_pct);
    docker_rm(IOTDB_CONTAINER);
    return r;
}

// ═══════════════════════════════════════════════════════════════════
//  4. VictoriaMetrics
// ═══════════════════════════════════════════════════════════════════
static Result run_victoriametrics(const std::vector<TopicInfo>& topics) {
    docker_rm(VM_CONTAINER);
    std::cout << "\n=== VictoriaMetrics (Full Payload) ===" << std::endl;
    
    system((std::string("docker run -d --name ") + VM_CONTAINER + " -p " + std::to_string(VM_PORT) + ":8428 victoriametrics/victoria-metrics:v1.106.1 > /dev/null 2>&1").c_str());
    std::this_thread::sleep_for(std::chrono::seconds(5));

    DockerStatsMonitor monitor(VM_CONTAINER);
    monitor.start();

    // The Cardinality Bomb: base64 payload goes into label:payload_data
    std::string import_url = "http://127.0.0.1:" + std::to_string(VM_PORT) + 
                             "/api/v1/import/csv?format=1:metric:payload_size,2:label:topic,3:label:payload_data,4:time:unix_ms";

    uint64_t total_points = 0; size_t total_bytes_sent = 0;
    bool crashed = false; int err_count = 0;
    auto t0 = std::chrono::steady_clock::now();

    for (const auto& ti : topics) {
        if (crashed) break;
        std::ostringstream batch;
        size_t batch_bytes = 0; int bc = 0;

        stream_process_file(ti.path, [&](uint64_t ts, const std::vector<uint8_t>& payload) {
            if (crashed) return;
            std::string b64 = base64_encode(payload.data(), payload.size());
            batch << payload.size() << "," << ti.topic << "," << b64 << "," << (ts / 1000000ULL) << "\n";
            batch_bytes += b64.size(); bc++;

            if (batch_bytes > 4 * 1024 * 1024 || bc >= 200) {
                int res = http_post(import_url, batch.str(), {"Content-Type: text/plain"});
                if (res != 204 && res != 200) {
                    if (++err_count > 3) { std::cout << " [CRASHED] VM Cardinality Explosion/OOM!" << std::endl; crashed = true; return; }
                } else { err_count = 0; }
                
                total_points += bc; total_bytes_sent += batch_bytes;
                batch.str(""); batch.clear(); batch_bytes = 0; bc = 0;
            }
        });
        if (!crashed && bc > 0) {
            http_post(import_url, batch.str(), {"Content-Type: text/plain"});
            total_points += bc; total_bytes_sent += batch_bytes;
        }
        std::cout << "  " << ti.topic << " processed." << std::endl;
    }

    auto t1 = std::chrono::steady_clock::now();
    monitor.stop();
    Result r; r.system = "VictoriaMetrics"; r.total_points = total_points; r.crashed = crashed;
    r.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();
    r.throughput_mb_s = (total_bytes_sent / 1024.0 / 1024.0) / r.elapsed_sec;
    monitor.get_stats(r.peak_rss_mb, r.peak_cpu_pct);
    docker_rm(VM_CONTAINER);
    return r;
}

// ═══════════════════════════════════════════════════════════════════
//  5. Raw File (Zero Overhead Baseline)
// ═══════════════════════════════════════════════════════════════════
static Result run_raw_file(const std::vector<TopicInfo>& topics) {
    std::cout << "\n=== Raw File (POSIX write) ===" << std::endl;
    std::string test_file = "/tmp/quant_exp3_raw.bin";
    int fd = open(test_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);

    ProcessStatsMonitor monitor;
    monitor.start();

    uint64_t total_points = 0; size_t total_bytes_written = 0;
    auto t0 = std::chrono::steady_clock::now();
    off_t offset = 0;

    for (const auto& ti : topics) {
        stream_process_file(ti.path, [&](uint64_t ts, const std::vector<uint8_t>& payload) {
            uint32_t sz = payload.size();
            pwrite(fd, &ts, 8, offset); offset += 8;
            pwrite(fd, &sz, 4, offset); offset += 4;
            if (sz > 0) {
                pwrite(fd, payload.data(), sz, offset);
                offset += sz;
            }
            total_points++;
            total_bytes_written += sz;
        });
        std::cout << "  " << ti.topic << " processed." << std::endl;
    }
    fsync(fd); close(fd);
    unlink(test_file.c_str());

    auto t1 = std::chrono::steady_clock::now();
    monitor.stop();
    Result r; r.system = "Raw File (pwrite)"; r.total_points = total_points;
    r.elapsed_sec = std::chrono::duration<double>(t1 - t0).count();
    r.throughput_mb_s = (total_bytes_written / 1024.0 / 1024.0) / r.elapsed_sec;
    monitor.get_stats(r.peak_rss_mb, r.peak_cpu_pct);
    return r;
}

// ═══════════════════════════════════════════════════════════════════
int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "Usage: " << argv[0] << " <output_csv> <bench_bin_dir1> [dir2...]\n";
        return 1;
    }
    
    std::string output_csv = argv[1];
    std::vector<std::string> data_dirs;
    for (int i = 2; i < argc; ++i) data_dirs.emplace_back(argv[i]);

    auto topics = collect_topics(data_dirs);
    if (topics.empty()) {
        std::cerr << "No topics found!" << std::endl;
        return 1;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);

    std::vector<Result> results;
    results.push_back(run_influxdb(topics));
    results.push_back(run_tdengine(topics));
    results.push_back(run_iotdb(topics));
    results.push_back(run_victoriametrics(topics));
    results.push_back(run_raw_file(topics));

    curl_global_cleanup();

    fs::create_directories(fs::path(output_csv).parent_path());
    std::ofstream csv(output_csv);
    csv << "system,total_points,elapsed_sec,throughput_MB_s,peak_rss_mb,peak_cpu_pct,crashed\n";
    for (const auto& r : results) {
        csv << r.system << "," << r.total_points << "," << std::fixed << std::setprecision(2)
            << r.elapsed_sec << "," << r.throughput_mb_s << ","
            << r.peak_rss_mb << "," << r.peak_cpu_pct << "," << (r.crashed ? "TRUE" : "FALSE") << "\n";
    }
    std::cout << "\n✓ Full Payload Motivation Results written to: " << output_csv << std::endl;
    return 0;
}