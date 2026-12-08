#pragma once
#include "common.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace perfcat {
inline void validate_capture_conditions(const json& payload){
 const auto fps=payload.value("target_fps",json(nullptr));
 if(!fps.is_null()&&(!fps.is_number()||!std::isfinite(fps.get<double>())||fps.get<double>()<=0||fps.get<double>()>480))
  throw Error("invalid_fps","目标帧率应大于0且不超过480，或留空");
 const auto expectation=payload.value("update_expectation",std::string("unknown"));
 if(expectation!="unknown"&&expectation!="continuous"&&expectation!="on_demand")throw Error("invalid_expectation","场景更新预期无效");
 for(auto key:{"graphics_preset","scene_occurrence_id"})if(payload.contains(key)&&(!payload[key].is_string()||payload[key].get_ref<const std::string&>().size()>200))throw Error("condition_limit","场景条件名称过长或格式无效");
}
struct CapturePlan {
 std::set<std::string> requested, available;
 json unavailable=json::array();
 bool strict=false;
};
inline CapturePlan capture_plan(const json& payload,const json& capabilities){
 CapturePlan plan;
 auto mode=payload.value("startup_mode",std::string("available"));
 if(mode!="available"&&mode!="strict")throw Error("invalid_startup_mode","启动模式无效");
 plan.strict=mode=="strict";
 for(const auto& value:payload.at("selected_metrics")){
  auto id=value.get<std::string>();
  if(!plan.requested.insert(id).second)continue;
  auto cap=std::find_if(capabilities.begin(),capabilities.end(),[&](const auto& c){return c.at("id")==id;});
  if(cap==capabilities.end())throw Error("unknown_metric","未知采集指标: "+id);
  if(cap->value("available",false))plan.available.insert(id);
  else if(cap->value("state","")!="checking")plan.unavailable.push_back({{"id",id},{"name",cap->value("name",id)},{"unit",cap->value("unit","")},{"reason",cap->value("reason","当前设备不支持此指标")}});
 }
 if(plan.available.empty())throw Error("no_metrics","所选指标当前均不可采集，请检查设备或调整选择");
 if(plan.strict&&!plan.unavailable.empty())throw Error("selected_unavailable","严格模式要求全部所选指标可用: "+plan.unavailable.dump());
 return plan;
}
}
