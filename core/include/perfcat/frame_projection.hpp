#pragma once
#include "perfcat/common.hpp"
#include "perfcat/frame_time.hpp"
#include <functional>
#include <optional>
#include <set>
#include <vector>
struct sqlite3;
namespace perfcat {
// Publish every available observation immediately. Closed-frame evidence, not a
// wall-clock delay, decides whether a second is known; late successors backfill.
inline constexpr uint64_t presentation_delay_ns=0;
inline uint64_t presentation_end(const json& record,uint64_t now){
 auto origin=number(record,"actual_start_host_ns"),end=number(record,"end_host_ns",now);
 return std::max(origin,end);
}
// Rebuild from durable closed intervals at the requested watermark. Receipt-time
// health expiry is diagnostic evidence, not a permanent hole in event time.
// Returns the metric IDs handled; old archives fall back to scalar observations.
std::set<std::string> project_frames(sqlite3* db,uint64_t origin,uint64_t from,uint64_t to,uint64_t sequence,
 const std::vector<std::string>& ids,const std::function<void(const std::string&,uint64_t,std::optional<double>)>& emit,
 const std::function<void()>& checkpoint={},bool device_time=false);
}
