#pragma once
#include "adb.hpp"
#include "metrics.hpp"
#include <functional>
#include <set>
namespace perfcat {
struct HelperMessage {uint16_t kind{};uint64_t sequence{};json data;};
struct HelperCapabilities {
 bool legacy = false;
 std::set<std::string> features;
};
HelperCapabilities probe_helper_capabilities(const Adb&adb,const std::string&serial,const std::string&deployed_path,const std::string&boot_id,const std::string&helper_sha256);
class HelperDecoder {
 std::vector<uint8_t> buffer_;
 uint64_t sequence_{};
public:
 std::vector<HelperMessage> feed(const std::vector<uint8_t>&bytes);
 bool has_buffered_bytes()const{return !buffer_.empty();}
};
std::vector<uint8_t> helper_control(uint16_t kind,uint64_t sequence,const std::string&session);
std::vector<uint8_t> helper_finalize_control(uint64_t sequence,const std::string&session,uint64_t target_mono_ns);
std::optional<uint64_t> helper_terminal_target(const json&clock,uint64_t cutoff_host_ns);
CpuReading cpu_reading(const json&sample,const json&hello);
json helper_clock_map(const std::string&serial,const std::string&deployed_path,const Adb*adb=nullptr,bool force=false,const std::string&boot_id={},uint16_t server_port=0);
// Returns false only when two uncertain Wi-Fi refreshes may defer to a recent awake mapping.
bool refresh_collection_clock(bool wifi,bool rebase,uint64_t mapping_age,const std::function<void(bool)>& refresh);
bool clock_requires_remap(const json&clock,uint64_t boot_ns,uint64_t mono_ns);
json map_helper_sample(json sample,const json&clock);
class HelperRun {
 std::thread worker_;
 std::atomic<bool>stop_{false};
 std::atomic<uint64_t>stop_cutoff_{0};
public:
 using Callback=std::function<void(std::string,json)>;
 HelperRun(const Adb&adb,fs::path helper,json target,std::string session,std::vector<std::string>metrics,Callback callback,bool probe=false,unsigned period_ms=1000,unsigned initial_baseline_ms=0);
 ~HelperRun();
 void stop(){stop_=true;}
 void request_stop(uint64_t cutoff){stop_cutoff_=cutoff;stop_=true;}
};
}
