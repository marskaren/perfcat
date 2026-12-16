#pragma once
#include "common.hpp"
#include "frame_metrics.hpp"
#include "network_rates.hpp"
#include <set>
namespace perfcat {
inline std::string component_parent(const std::string&id){auto dot=id.find('.');return dot==std::string::npos?"":id.substr(0,dot);}
inline json expanded_metrics(const json&metrics){
 json result=metrics;if(!metrics.is_object())return json::object();
 for(auto it=metrics.begin();it!=metrics.end();++it){
  if(it.key()!="battery"&&it.key()!="cpu_frequency"&&it.key()!="system_network"&&it.key()!="thermal")continue;
  const auto&group=it.value();if(!group.contains("details")||!group["details"].is_array())continue;
  auto& details=result[it.key()]["details"];
  if(it.key()=="system_network")append_network_rates(details);
  for(auto detail:details){
   auto id=detail.value("id","");
   // Older archives did not have IDs. Their labels remain stable within that
   // record; namespace them explicitly so they cannot alias a new adapter ID.
   if(id.empty()){auto label=detail.value("label","");if(label.empty()||label.size()>256)continue;id=it.key()+".legacy."+label;}
   if(!id.starts_with(it.key()+".")||id.size()>384||result.contains(id))throw Error("component_identity","分项标识重复或不属于所选来源");
   detail["id"]=id;detail["parent_metric_id"]=it.key();
   for(auto key:{"sampling_period_ns","fresh_observation","health_valid_until_host_ns","observation_host_lower_ns","observation_host_upper_ns","interval_start_host_ns","interval_end_host_ns","device_timestamp_ns","source"})if(!detail.contains(key)&&group.contains(key))detail[key]=group[key];
   if(!detail.contains("health"))detail["health"]=group.value("health","unknown");
   if(group.value("health","unknown")!="valid"&&detail.value("health","")!="not_applicable"){detail["health"]=group.value("health","unknown");detail["value"]=nullptr;}
   result[id]=std::move(detail);if(result.size()>1024)throw Error("component_limit","分项超过1024项上限");
  }
 }return result;
}
inline std::vector<std::string> summary_metric_ids(const json&summary,const std::vector<std::string>&selected){
 auto result=selected;const auto&metrics=summary.at("metrics");
 for(auto it=metrics.begin();it!=metrics.end();++it){auto parent=it.value().value("parent_metric_id","");if(!parent.empty()&&std::find(selected.begin(),selected.end(),parent)!=selected.end())result.push_back(it.key());}
 return result;
}
}
