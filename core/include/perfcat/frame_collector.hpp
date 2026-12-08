#pragma once
#include "adb.hpp"
#include "frame_drain.hpp"
#include <algorithm>
#include <functional>
namespace perfcat {
namespace helper { struct FramePollResult; }
inline uint64_t frame_poll_deadline(uint64_t started_ns,uint64_t refresh_ns=0){
 if(!refresh_ns||refresh_ns>=13333333ULL)return started_ns+500000000ULL;
 return started_ns+(refresh_ns>=8000000ULL?300000000ULL:220000000ULL);
}
inline uint64_t frame_early_poll_interval_ns(uint64_t refresh_ns=0){
 const uint64_t four_frames=refresh_ns?refresh_ns*4ULL:133333333ULL;
 return std::clamp<uint64_t>(four_frames,100000000ULL,160000000ULL);
}
// A transport failure says nothing about the retained device frame history.
// The next successful poll must still prove target identity and frame overlap.
inline bool frame_transport_failure(const std::string&code){return code=="adb_service"||code=="adb_server"||code=="adb_cancelled"||code=="frame_query"||code=="frame_query_timeout"||code=="frame_stop_timeout";}
std::string frame_probe_failure_reason(const std::string&reason,uint64_t query_ns);
// Emit a gap/context row followed by each independently verified window. This
// preserves the existing storage/quality contract of one continuous window per row.
std::vector<json> frame_poll_samples(const helper::FramePollResult& result, const json& metadata);
class FrameRun {
 std::thread thread_;FrameStop stop_;std::atomic<bool> system_jank_{false};
 std::atomic<uint64_t> measurement_started_ns_{0};
 std::atomic<bool> early_prep_enabled_{false};
public:
 using Callback=std::function<void(std::string,json)>;
 FrameRun(Adb adb,fs::path helper,json target,uint64_t generation,std::string deployment,Callback callback,bool system_jank=false,bool early_prep_poll=false);
 ~FrameRun();
 void enable_system_jank(){system_jank_=true;}
 void disable_system_jank(){system_jank_=false;}
 void notify_measurement_started(uint64_t actual_start_host_ns){
  uint64_t expected=0;measurement_started_ns_.compare_exchange_strong(expected,actual_start_host_ns);
 }
 void stop(){stop_.abort=true;}
 void request_stop(uint64_t cutoff){stop_.request(cutoff);}
};
json probe_frames(const Adb&adb,const fs::path&helper,const json&target,uint64_t generation,bool system_jank=true,std::string deployment={},std::function<void(json)> basic_ready={});
}
