#include "perfcat/sample_statistics.hpp"
#include "perfcat/components.hpp"
#include <algorithm>
#include <cmath>
namespace perfcat {
void SampleAccumulator::hold_until(Metric& m,uint64_t end) {
 if(!m.held)return;
 auto lo=std::max(from_,m.held_at);
 auto hi=std::min<uint64_t>({to_,end,m.held_at+m.held_ttl});
 if(hi>lo){double seconds=static_cast<double>(selected_time(lo,hi))/1e9;m.weighted_sum+=*m.held*seconds;m.weight+=seconds;if(observer_)observer_->weight(m.id,lo,hi,*m.held,seconds);}
 m.held.reset();
}
void SampleAccumulator::add(const json& s,std::span<const uint64_t> presentations) {
 auto at=number(s,"host_timestamp_ns");
 if(observer_)observer_->row(at);
 if(selected(at))rows_++;
 if(s.contains("raw")){
  const auto&raw=s["raw"];
  if(raw.contains("health_events"))for(const auto&e:raw["health_events"])if(power_metric(e.value("metric_id","")))power_.reset();
  if(raw.contains("archive_recovery_gap")||raw.value("clock_discontinuity",false))power_.reset();
  if(raw.contains("condition_evidence")&&raw["condition_evidence"].value("device_valid",json(nullptr))==false)power_.reset();
  if(raw.contains("power_observation"))power_.add(raw["power_observation"]);
  if(raw.contains("health_events"))for(const auto&e:raw["health_events"]){auto id=e.at("metric_id").get<std::string>();for(auto&[key,metric]:metrics_)if(key==id||metric.parent==id)hold_until(metric,number(e,"host_time_ns",at));}
  if(raw.contains("condition_evidence")){const auto&c=raw["condition_evidence"];for(auto&[id,m]:metrics_)if(c.value("device_valid",json(nullptr))==false||(id.starts_with("app_")&&c.value("process_alive",json(nullptr))==false))hold_until(m,at);}
 }
 if(s.at("metrics").contains("fps")&&s.contains("raw")&&s["raw"].contains("clock_mapping")&&s["raw"].contains("window")&&!s["raw"]["window"].is_null()&&!s["raw"].value("gap",false)&&!s["raw"].contains("archive_recovery_gap")){
  const auto&raw=s["raw"];auto offset_lo=std::stoll(raw["clock_mapping"]["offset_lower_ns"].get<std::string>()),offset_hi=std::stoll(raw["clock_mapping"]["offset_upper_ns"].get<std::string>());
  auto source_bound=[](uint64_t host,int64_t offset)->uint64_t{if(offset>=0)return host>=static_cast<uint64_t>(offset)?host-static_cast<uint64_t>(offset):0;auto add=static_cast<uint64_t>(-(offset+1))+1;return host>UINT64_MAX-add?UINT64_MAX:host+add;};
  mapped_fps_=true;clock_error_ns_=std::max<uint64_t>(clock_error_ns_,offset_hi-offset_lo);
  const auto accumulate_window=[&](uint64_t from,uint64_t to){
   auto begin=std::max(number(raw["window"],"start_ns"),source_bound(from,offset_lo));auto end=std::min(number(raw["window"],"end_ns"),source_bound(to,offset_hi));
   if(end>begin){fps_effective_ns_+=end-begin;auto context=number(raw["window"],"start_ns");if(context>=begin&&context<end)fps_frames_++;if(raw.contains("report_presentations")){for(auto t:presentations)if(t>=begin&&t<end)fps_frames_++;}else for(auto&time:raw["new_presented_ns"]){auto t=std::stoull(time.get<std::string>());if(t>=begin&&t<end)fps_frames_++;}}
  };
  if(selection_)for(auto range:*selection_)accumulate_window(range.begin,range.end);else accumulate_window(from_,to_);
 }
 auto expanded=expanded_metrics(s.at("metrics"));
 for(const auto&[id,old]:metrics_)if(!old.parent.empty()&&expanded.contains(old.parent)&&!expanded.contains(id))expanded[id]={{"value",nullptr},{"health","unknown"},{"parent_metric_id",old.parent},{"label",old.label},{"unit",old.unit}};
 for(auto it=expanded.begin();it!=expanded.end();++it){
  auto id=it.key();auto& value=it.value();auto&m=metrics_[id];m.id=id;if(observer_)observer_->observation(id,at,value);
  m.parent=value.value("parent_metric_id",m.parent);m.label=value.value("label",m.label);m.unit=value.value("unit",m.unit);
  if(selected(at)){m.last=value.value("value",json(nullptr));m.health=value.value("health","unknown");}
  bool cpu=id=="app_cpu"||id=="app_cpu_normalized"||id=="system_cpu"||id.starts_with("system_network.");
  if(!cpu)hold_until(m,at);
  if(value.contains("details")&&!value["value"].is_number()){
   m.group=true;if(value.value("health","")=="valid"&&selected(at)){m.details=value["details"];m.details_at=at;m.count++;if(observer_){observer_->count(id,at,{});observer_->details(id,at,value["details"]);}}continue;
  }
  if(!m.parent.empty()&&value.value("value",json(nullptr)).is_string()&&value.value("health","")=="valid"&&value.value("fresh_observation",true)&&selected(at)){m.count++;if(observer_)observer_->count(id,at,{});}
  if(!value.contains("value")||!value["value"].is_number()||value.value("health","valid")!="valid"||!value.value("fresh_observation",true))continue;
  double v=value["value"].get<double>();m.numeric=true;
  m.unit=value.value("unit","");
  if(selected(at)){if(m.count==0)m.min=m.max=v;m.min=std::min(m.min,v);m.max=std::max(m.max,v);m.count++;if(observer_)observer_->count(id,at,v);}
  bool frames=frame_metric(id);
  if(cpu||frames){
   auto begin=number(value,"aggregation_start_host_ns",number(value,"interval_start_host_ns",number(s,"interval_start_host_ns",at)));
   auto end=number(value,"aggregation_end_host_ns",number(value,"interval_end_host_ns",number(s,"interval_end_host_ns",at)));
   // Differential samples at boundaries are included only for their valid overlap.
   auto lo=std::max(from_,begin),hi=std::min(to_,end);
   if(hi<=lo||end<=begin)continue;
   double weight=value.value("aggregation_weight",static_cast<double>(end-begin));
   weight*=static_cast<double>(selected_time(lo,hi))/(end-begin);
   m.weighted_sum+=v*weight;m.weight+=weight;
   if(observer_)observer_->weight(id,lo,hi,v,weight);
  }else{m.held=v;m.held_at=at;m.held_ttl=2*number(value,"sampling_period_ns",1000000000ULL)+1000000000ULL;}
 }
}
json SampleAccumulator::finish(const json&r) {
 auto start=number(r,"actual_start_host_ns");
 auto end=number(r,"end_host_ns",start);
 auto lo=std::max(from_,start),hi=std::min(to_,end);
 const auto duration_ns=hi>lo?selected_time(lo,hi):0;
 json metrics=json::object();
 auto ids=r.at("selected_metrics").get<std::vector<std::string>>();auto selected=ids;
 for(const auto&[id,m]:metrics_)if(!m.parent.empty()&&std::find(selected.begin(),selected.end(),m.parent)!=selected.end())ids.push_back(id);
 for(auto&key:ids){auto&m=metrics_[key];hold_until(m,end);
  bool cpu=key=="app_cpu"||key=="app_cpu_normalized"||key=="system_cpu";
  metrics[key]={{"mean",m.weight>0?json(m.weighted_sum/m.weight):json(nullptr)},
   {"min",m.count&&m.numeric?json(m.min):json(nullptr)},{"max",m.count&&m.numeric?json(m.max):json(nullptr)},
   {"count",m.count},{"unit",m.unit},{"aggregation",cpu?(key=="app_cpu"?"awake_time_weighted":"cumulative_total_ticks_weighted"):"valid_time_weighted_ttl_2p_plus_1s"},
   {"aggregation_weight",m.weight}};
  if(!m.parent.empty()){metrics[key]["parent_metric_id"]=m.parent;metrics[key]["label"]=m.label;metrics[key]["last"]=m.last;metrics[key]["health"]=m.health;metrics[key]["numeric"]=m.numeric;if(key.starts_with("system_network."))metrics[key]["aggregation"]="valid_interval_time_weighted";}
  if(m.group){metrics[key]["mean"]=nullptr;metrics[key]["min"]=nullptr;metrics[key]["max"]=nullptr;metrics[key]["details"]=m.details;metrics[key]["details_host_time_ns"]=m.count?json(dec(m.details_at)):json(nullptr);metrics[key]["reason"]="分项指标见明细";metrics[key]["aggregation"]="per_component_no_sum";}
  if(key=="fps"){
   if(mapped_fps_){m.weight=static_cast<double>(fps_effective_ns_);metrics[key]["mean"]=fps_effective_ns_?json(fps_frames_*1e9/fps_effective_ns_):json(nullptr);metrics[key]["presented_frame_count"]=fps_frames_;metrics[key]["clock_error_interval_ns"]=dec(clock_error_ns_);metrics[key]["range_precision"]="bounded_device_clock_mapping";}
   metrics[key]["effective_time_ns"]=dec(static_cast<uint64_t>(m.weight));
   metrics[key]["applicable_time_ns"]=dec(duration_ns);
   metrics[key]["coverage"]=duration_ns?json(100.0*m.weight/static_cast<double>(duration_ns)):json(nullptr);
   metrics[key]["coverage_basis"]="已确认呈现连续窗口；未证明不适用的时段保留在分母中";
  }
 }
 auto power=power_.finish(lo,hi,std::set<std::string>(selected.begin(),selected.end()));for(auto it=power.begin();it!=power.end();++it)metrics[it.key()]=it.value();
 return {{"metrics",metrics},{"sample_count",rows_},{"duration_ms",duration_ns/1000000ULL},{"selected_metrics",r.at("selected_metrics")}};
}
json summarize(const std::vector<json>&samples,const json&r) {
 SampleAccumulator sum(number(r,"actual_start_host_ns"),number(r,"end_host_ns",UINT64_MAX));
 for(auto&s:samples)sum.add(s);
 return sum.finish(r);
}
}
