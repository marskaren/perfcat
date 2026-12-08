#pragma once
#include "common.hpp"

namespace perfcat {
// A skipped source must never acquire derived values from another source sharing
// its frame stream. Keep the requested metric visible, with zero evidence.
inline void apply_unavailable_metrics(json& summary,const json& record){
 const auto duration=summary.value("duration_ms",0ULL)*1000000ULL;
 for(const auto& item:record.value("unavailable_metrics",json::array())){
  auto& m=summary["metrics"][item.at("id").get<std::string>()];
  m={{"mean",nullptr},{"min",nullptr},{"max",nullptr},{"count",0},{"unit",item.value("unit","")},
     {"health","unsupported"},{"reason",item.at("reason")},{"coverage",duration?json(0):json(nullptr)},
     {"effective_time_ns","0"},{"applicable_time_ns",dec(duration)},{"unknown_time_ns",dec(duration)},
     {"missing_time_ns",dec(duration)},{"not_applicable_time_ns","0"},{"unknown_loss",true},{"clock_mapping_valid",false}};
  m["quality"]={{"coverage",m["coverage"]},{"effective_time_ns","0"},{"applicable_time_ns",dec(duration)},
                {"unknown_time_ns",dec(duration)},{"missing_time_ns",dec(duration)},{"not_applicable_time_ns","0"},
                {"valid_sample_count",0},{"unknown_loss",true},{"clock_mapping_valid",false},{"reason",item.at("reason")}};
 }
}
}
