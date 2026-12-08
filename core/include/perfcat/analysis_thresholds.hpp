#pragma once
#include "common.hpp"
#include "unavailable_metrics.hpp"
#include <cmath>
namespace perfcat {
inline json validate_statistics_thresholds(json config){
 if(!config.is_object())throw Error("statistics_threshold","统计阈值格式无效");auto low=config.value("fps_low",55.0);if(!std::isfinite(low)||low<1||low>480)throw Error("statistics_threshold","FPS低值门限须在1到480之间");auto rules=config.value("rules",json::array());if(!rules.is_array()||rules.size()>16)throw Error("statistics_threshold","最多16条绝对阈值规则");
 for(auto&rule:rules){auto id=rule.at("metric_id").get<std::string>(),stat=rule.at("statistic").get<std::string>(),direction=rule.at("direction").get<std::string>();auto limit=rule.at("limit").get<double>(),coverage=rule.value("min_coverage",99.0);if(id.empty()||id.size()>80||stat.empty()||stat.size()>80||!std::isfinite(limit)||!std::isfinite(coverage)||coverage<0||coverage>100||(direction!="at_least"&&direction!="at_most")||rule.value("unit","").size()>80)throw Error("statistics_threshold","阈值须明确统计量、方向、单位、有限数值及覆盖门槛");}
 config["rules"]=rules;config["fps_low"]=low;config["definition_version"]="absolute-threshold-v1";return config;
}
inline json evaluate_statistics_thresholds(const json&summary,const json&config){
 json result=json::array();for(auto&rule:config.value("rules",json::array())){
  auto id=rule.at("metric_id").get<std::string>(),stat=rule.at("statistic").get<std::string>();auto metric=summary.at("metrics").value(id,json::object());auto value=metric.value(stat,json(nullptr));std::string status="unavailable",reason="未采集或缺少所需原始证据";bool numeric=value.is_number()&&std::isfinite(value.get<double>());auto coverage=metric.value("coverage",json(nullptr));if(stat.starts_with("fps_")&&metric.contains("stability_coverage"))coverage=metric["stability_coverage"];if(stat=="stutter_time_ratio")coverage=metric.value("stutter_coverage",json(nullptr));
  std::string unit=stat=="stutter_time_ratio"||stat=="fps_med_range"||stat=="fps_below_threshold_ratio"?"%":stat=="p95_ms"||stat=="p99_ms"||stat=="stddev_ms"?"ms":metric.value("unit","");
  if(numeric){if(unit!=rule.at("unit").get<std::string>())reason="统计量单位与阈值模板不一致";else if(!coverage.is_number()||coverage.get<double>()<rule.value("min_coverage",99.0))reason="有效覆盖不足阈值模板要求";else if((stat=="one_percent_low_fps"?metric.value("one_percent_low_count",0ULL):stat.starts_with("fps_")?metric.value("complete_one_second_buckets",0ULL):metric.value("count",0ULL))<rule.value("min_samples",1ULL)||(stat=="one_percent_low_fps"&&metric.value("one_percent_low_small_sample",true)))reason="有效样本不足，无法判定";else{auto limit=rule.at("limit").get<double>();bool passed=rule.at("direction")=="at_least"?value.get<double>()>=limit:value.get<double>()<=limit;status=passed?"passed":"failed";reason=passed?"达到配置阈值":"未达到配置阈值";}}
  result.push_back({{"rule",rule},{"value",value},{"coverage",coverage},{"status",status},{"reason",reason}});
 }return result;
}
}
