#pragma once
#include "common.hpp"
#include <set>
namespace perfcat {
struct CpuReading {
  uint64_t boot_ns{},mono_ns{},start_ticks{},pid{},clock_ticks{100},user{},system{};
  std::array<uint64_t,8> total{};
  std::string online;
  bool app_valid{},system_valid{},online_valid{};
};
struct CpuResult {bool hotplug_reset{}; std::optional<double> app,normalized,system;std::string reason; };
CpuResult cpu_delta(const CpuReading& prev,const CpuReading& next);
struct Frame { uint64_t timestamp_ns{};std::string segment;std::optional<bool> jank; };
struct Window {uint64_t start_ns{},end_ns{};bool complete{};};
struct Condition {uint64_t time_ns{};std::optional<double> target_fps;std::string expectation="unknown";};
json frame_statistics(const std::vector<Frame>& frames,const std::vector<Window>& windows,const std::vector<Condition>& conditions,uint64_t from,uint64_t to,const std::set<std::string>& selected);
json interval_statistics(const std::vector<double>& intervals_ms,std::optional<double> target_fps,const std::string& expectation);
}
