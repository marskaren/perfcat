#pragma once
#include "report_selection.hpp"
#include <set>
namespace perfcat::report {
inline const std::vector<std::string> condition_fields={"scene_id","target_fps","update_expectation","quality","resolution","render_api","operation_path","foreground","screen_on","charging","network"};
inline json condition_values(const json&source){json out=json::object();for(const auto&key:condition_fields)if(source.contains(key)){auto value=source.at(key);out[key]=value.is_object()&&value.contains("value")?value.at("value"):value;}return out;}
inline void append_conditions(json&metadata,const json&event){
 if(!event.contains("raw")||!event["raw"].contains("condition_evidence"))return;
 auto update=condition_values(event["raw"]["condition_evidence"]);if(update.empty())return;
 auto&timeline=metadata["condition_timeline"];if(timeline.is_null())timeline=json::array();
 auto values=timeline.empty()?json::object():timeline.back().at("values");values.update(update);
 if(!timeline.empty()&&timeline.back().at("values")==values)return;
 if(timeline.size()>=10000)throw Failure("condition_budget","条件变化超过报告支持的10000段");
 timeline.push_back({{"at",event.at("host_timestamp_ns")},{"values",values}});
}
inline json condition_distribution(const json&metadata,const Selection&selection){
 const auto&record=metadata.at("record");json base=json::object();for(const auto&key:condition_fields)base[key]=nullptr;
 if(record.contains("comparison_conditions"))base.update(condition_values(record["comparison_conditions"]));
 if(record.contains("analysis_config"))base.update(condition_values(record["analysis_config"]));
 const auto timeline=metadata.value("condition_timeline",json::array()),overrides=record.value("analysis_overrides",json::object());json output=json::array();
 for(auto range:selection.ranges){std::set<uint64_t>cuts{range.begin,range.end};for(const auto&entry:timeline){auto at=integer(entry.at("at"));if(at>range.begin&&at<range.end)cuts.insert(at);}for(const auto&entry:overrides)for(auto key:{"from_host_ns","to_host_ns"}){auto at=integer(entry.at(key));if(at>range.begin&&at<range.end)cuts.insert(at);}
  std::vector<uint64_t>bounds(cuts.begin(),cuts.end());for(size_t i=1;i<bounds.size();i++){auto values=base;for(const auto&entry:timeline)if(integer(entry.at("at"))<=bounds[i-1])values.update(entry.at("values"));for(const auto&entry:overrides)if(integer(entry.at("from_host_ns"))<=bounds[i-1]&&integer(entry.at("to_host_ns"))>=bounds[i])values.update(condition_values(entry));
   if(!output.empty()&&output.back()["conditions"]==values&&integer(output.back()["range"][1])==bounds[i-1]){output.back()["range"][1]=std::to_string(bounds[i]);output.back()["duration_ns"]=std::to_string(bounds[i]-integer(output.back()["range"][0]));}
   else output.push_back({{"range",json::array({std::to_string(bounds[i-1]),std::to_string(bounds[i])})},{"duration_ns",std::to_string(bounds[i]-bounds[i-1])},{"conditions",values}});
  }
 }return output;
}
}
