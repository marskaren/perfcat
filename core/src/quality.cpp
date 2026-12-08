#include "perfcat/quality.hpp"
#include "perfcat/comparison.hpp"
#include "perfcat/observations.hpp"
#include "perfcat/components.hpp"
#include "perfcat/frame_time.hpp"
#include "perfcat/counter_continuity.hpp"
#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace perfcat {
namespace {
const json empty;
const json& field(const json& value,const char* key){if(!value.is_object())return empty;auto at=value.find(key);return at==value.end()?empty:*at;}

bool difference(const std::string&id){return frame_metric(id)||id=="app_cpu"||id=="app_cpu_normalized"||id=="system_cpu"||id.find("network")!=std::string::npos||id.find("traffic")!=std::string::npos||id.ends_with("_rx")||id.ends_with("_tx");}
std::string policy_id(const std::string&id){auto parent=component_parent(id);if(!parent.empty())return parent;if(id=="app_pss")return "app_rss";if(id=="uid_traffic")return "uid_network";return id;}
uint64_t add_limit(uint64_t a,uint64_t b){return a>UINT64_MAX-b?UINT64_MAX:a+b;}
std::optional<uint64_t> shifted(uint64_t a,int64_t b){if(b>=0){auto positive=static_cast<uint64_t>(b);if(a>UINT64_MAX-positive)return {};return a+positive;}auto magnitude=static_cast<uint64_t>(-(b+1))+1;if(a<magnitude)return {};return a-magnitude;}
json merge_conditions(json base,const json& source){return merge_condition_evidence(std::move(base),source);}
struct Window{uint64_t begin=0,end=0,source_begin=0,source_end=0;bool valid=false;json clock=nullptr;};
json clock_evidence(const json& raw){const auto& mapping=field(raw,"clock_mapping");if(!mapping.is_object()||!mapping.contains("offset_lower_ns")||!mapping.contains("offset_upper_ns"))return nullptr;try{auto lower=std::stoll(mapping.at("offset_lower_ns").get<std::string>()),upper=std::stoll(mapping.at("offset_upper_ns").get<std::string>());if(upper<lower)return false;if(raw.contains("source_host_lower_ns")&&raw.contains("source_host_upper_ns")&&number(raw,"source_host_upper_ns")<number(raw,"source_host_lower_ns"))return false;return true;}catch(const std::exception&){return false;}}
Window window_for(const json&sample,const json&metric,bool frames){Window w;const auto&raw=field(sample,"raw");try{
 if(frames){const auto&mapping=field(raw,"clock_mapping");const auto&source=field(raw,"window");if(source.is_object()&&mapping.is_object()&&mapping.contains("offset_lower_ns")&&mapping.contains("offset_upper_ns")){auto lo=std::stoll(mapping.at("offset_lower_ns").get<std::string>()),hi=std::stoll(mapping.at("offset_upper_ns").get<std::string>());w.source_begin=number(source,"start_ns");w.source_end=number(source,"end_ns");auto begin=shifted(w.source_begin,hi),end=shifted(w.source_end,lo);if(begin&&end&&hi>=lo){w.begin=*begin;w.end=*end;w.clock=true;w.valid=*end>*begin&&!raw.value("gap",false)&&!raw.value("context_baseline",false)&&!raw.value("archive_recovery_gap",false);}}}
 else {w.begin=number(metric,"interval_start_host_ns",number(sample,"interval_start_host_ns"));w.end=number(metric,"interval_end_host_ns",number(raw,"source_host_lower_ns",number(sample,"host_timestamp_ns")));w.clock=clock_evidence(raw);w.valid=metric.value("health",std::string("unknown"))=="valid"&&metric.value("fresh_observation",true)&&w.end>w.begin;}
 }catch(const std::exception&){w.clock=false;w.valid=false;}if(metric.value("source",std::string()).starts_with("perfetto_frametimeline")&&!field(metric,"jank_count").is_number())w.valid=false;return w;}
bool valid_value(const json&metric){if(metric.value("health",std::string("unknown"))!="valid"||!metric.value("fresh_observation",true))return false;if(field(metric,"value").is_number()||(metric.contains("parent_metric_id")&&field(metric,"value").is_string()))return true;const auto&details=field(metric,"details");if(details.is_array())for(const auto&detail:details)if(field(detail,"value").is_number())return true;return false;}
}
struct QualityAccumulator::Impl {
 struct Span{uint64_t begin{},end{},until{};json conditions;bool held=false;json clock=nullptr;std::optional<double> value;};
 struct State{CounterAnchor counter;uint64_t boundary{},until{},count{},effective{},applicable{},missing{},unknown{},excluded{},exclusions_count{},window_end{},source_begin{},source_end{},source_upper{};bool held=false,loss=false,clock_failed=false,clock_unknown=false,window_valid=false;std::string mapping_key;json conditions=json::object(),clock=nullptr,exclusions=json::array();std::deque<Span> pending;std::optional<double> value;double weighted_sum=0,weight=0;bool numeric=false;};
 uint64_t from,to,last_at=0,global_since=0;bool finished=false;json global=json::object(),result;std::map<std::string,State> states;
 std::optional<report::Ranges> selection;
 struct CachedPolicy{std::string id;uint64_t length,effective,applicable,missing,unknown,excluded;json conditions,clock,exclusions;bool valid,complete,offline,loss;};
 std::vector<CachedPolicy> policy_cache;
 QualityObserver*observer{};
 Impl(uint64_t f,uint64_t t):from(f),to(t){if(t<f)throw Error("quality_range","质量统计区间无效");}
 State& state(const std::string&id){if(!states.contains(id)){if(states.size()>=1024)throw Error("quality_metrics","质量统计指标超过有界上限");State s;s.boundary=from;if(global_since>from){auto boundary=std::min(global_since,to);if(boundary>from){s.pending.push_back({from,boundary,0,json::object(),false,nullptr});s.boundary=boundary;}}s.conditions=global;states.emplace(id,std::move(s));}return states.at(id);}
 void consume(const std::string&id,State&s,const Span&span,uint64_t lo,uint64_t hi,bool valid,json clock,bool complete){
  if(!selection){consume_part(id,s,span,lo,hi,valid,clock,complete);return;}
  for(auto range:report::intersection(*selection,report::Ranges{{lo,hi}}))consume_part(id,s,span,range.begin,range.end,valid,clock,complete);
 }
 void consume_part(const std::string&id,State&s,const Span&span,uint64_t lo,uint64_t hi,bool valid,json clock,bool complete){
  lo=std::max(lo,from);hi=std::min(hi,to);if(hi<=lo)return;
  const auto policy=policy_id(id);const bool offline=id.starts_with("cpu_frequency.")&&number(span.conditions,"component_not_applicable_until_ns")>=hi;
  auto cached=std::find_if(policy_cache.begin(),policy_cache.end(),[&](const auto&c){return c.id==policy&&c.length==hi-lo&&c.valid==valid&&c.complete==complete&&c.offline==offline&&c.clock==clock&&c.conditions==span.conditions;});
  if(cached==policy_cache.end()){
   json evidence=span.conditions;if(frame_metric(id)&&field(evidence,"owner_verified")!=true)evidence["foreground"]=nullptr;
   evidence["start_ns"]=dec(lo);evidence["end_ns"]=dec(hi);evidence["source_valid"]=valid;evidence["source_complete"]=complete;evidence["clock_mapping_valid"]=clock;evidence["unknown_loss"]=!complete;
   auto q=applicability_summary(policy,json::array({evidence}),lo,hi);
   if(offline){q["effective_time_ns"]="0";q["applicable_time_ns"]="0";q["missing_time_ns"]="0";q["unknown_time_ns"]="0";q["not_applicable_time_ns"]=dec(hi-lo);q["unknown_loss"]=false;q["exclusions"]=json::array({{{"start_ns",dec(lo)},{"end_ns",dec(hi)},{"reason","已核验CPU核心离线"}}});}
   if(policy_cache.size()>=16)policy_cache.erase(policy_cache.begin());
   policy_cache.push_back({policy,hi-lo,number(q,"effective_time_ns"),number(q,"applicable_time_ns"),number(q,"missing_time_ns"),number(q,"unknown_time_ns"),number(q,"not_applicable_time_ns"),span.conditions,clock,q["exclusions"],valid,complete,offline,q.value("unknown_loss",true)});cached=std::prev(policy_cache.end());
  }
  const auto&q=*cached;
  if(observer)observer->span(id,lo,hi,q.effective,q.applicable,q.missing,q.unknown,q.excluded,q.loss,clock,difference(id)?std::nullopt:span.value,q.exclusions);
  if(span.value&&!difference(id)){double seconds=q.effective/1e9;s.weighted_sum+=*span.value*seconds;s.weight+=seconds;}
  s.effective+=q.effective;s.applicable+=q.applicable;s.missing+=q.missing;s.unknown+=q.unknown;s.excluded+=q.excluded;s.loss=s.loss||q.loss;
  if(q.applicable>0){if(clock==false)s.clock_failed=true;else if(clock.is_null())s.clock_unknown=true;}
  for(auto exclusion:q.exclusions){exclusion["start_ns"]=dec(lo);exclusion["end_ns"]=dec(hi);s.exclusions_count++;if(s.exclusions.size()<32)s.exclusions.push_back(std::move(exclusion));}
 }
 void extend(const std::string&id,State&s,uint64_t at){at=std::min(at,to);if(at<=s.boundary)return;// Equal source conditions can wait for an arbitrarily late successor without
  // growing one pending span for every poll. Never evict a frame span on TTL.
  if(frame_metric(id)&&!s.pending.empty()&&s.pending.back().conditions==s.conditions)s.pending.back().end=at;
  else s.pending.push_back({s.boundary,at,s.until,s.conditions,s.held,s.clock,s.value});s.boundary=at;
  while(!frame_metric(id)&&s.pending.size()>512){auto span=std::move(s.pending.front());s.pending.pop_front();consume(id,s,span,span.begin,span.end,false,nullptr,false);s.loss=true;}
 }
 void settle(const std::string&id,State&s,uint64_t at,const Window* observed=nullptr){at=std::min(at,to);extend(id,s,at);while(!s.pending.empty()&&s.pending.front().begin<at){auto span=std::move(s.pending.front());s.pending.pop_front();if(span.end>at){auto remaining=span;remaining.begin=at;s.pending.push_front(std::move(remaining));span.end=at;}std::vector<uint64_t>cuts{span.begin,span.end};if(span.conditions.contains("component_not_applicable_until_ns"))cuts.push_back(std::clamp(number(span.conditions,"component_not_applicable_until_ns"),span.begin,span.end));if(difference(id)){if(observed&&observed->valid){cuts.push_back(std::clamp(observed->begin,span.begin,span.end));cuts.push_back(std::clamp(observed->end,span.begin,span.end));}}else cuts.push_back(std::clamp(span.until,span.begin,span.end));std::sort(cuts.begin(),cuts.end());cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
   for(size_t i=1;i<cuts.size();i++){auto lo=cuts[i-1],hi=cuts[i];if(hi<=lo)continue;bool valid=difference(id)?observed&&observed->valid&&lo>=observed->begin&&hi<=observed->end:span.held&&hi<=span.until;json clock=difference(id)&&observed?observed->clock:span.clock;consume(id,s,span,lo,hi,valid,clock,valid&&clock==true);}
  }}
};
QualityAccumulator::QualityAccumulator(uint64_t from,uint64_t to):impl_(std::make_unique<Impl>(from,to)){}
QualityAccumulator::QualityAccumulator(report::Ranges selection){
 auto ranges=report::normalize(std::move(selection));
 impl_=std::make_unique<Impl>(ranges.empty()?0:ranges.front().begin,ranges.empty()?0:ranges.back().end);
 impl_->selection=std::move(ranges);
}
QualityAccumulator::~QualityAccumulator()=default;
void QualityAccumulator::observe(QualityObserver*observer){impl_->observer=observer;}
QualityAccumulator::QualityAccumulator(const QualityAccumulator&other):impl_(std::make_unique<Impl>(*other.impl_)){}
QualityAccumulator&QualityAccumulator::operator=(const QualityAccumulator&other){if(this!=&other)impl_=std::make_unique<Impl>(*other.impl_);return *this;}
void QualityAccumulator::bound_end(uint64_t to){if(impl_->finished||to<impl_->last_at||to<impl_->from)throw Error("quality_range","质量统计快照超出区间");impl_->to=to;}
QualityAccumulator::QualityAccumulator(QualityAccumulator&&)noexcept=default;
QualityAccumulator&QualityAccumulator::operator=(QualityAccumulator&&)noexcept=default;
void QualityAccumulator::add(const json& sample){auto& p=*impl_;if(p.finished)throw Error("quality_finished","不能向已结算质量统计追加数据");auto at=number(sample,"host_timestamp_ns");const auto& raw=field(sample,"raw");
 if(at<p.last_at){for(auto&[id,s]:p.states){s.loss=true;s.clock_failed=true;s.held=false;s.until=std::min(s.until,at);}return;}p.last_at=at;
 auto conditions=field(raw,"condition_evidence");json update=conditions.is_object()?conditions:json::object();
 if(number(raw,"pid")>0&&number(raw,"start_ticks")>0){const auto&fields=field(raw,"fields");auto app=fields.is_object()&&((fields.contains("1")&&fields["1"].value("status",1)==0)||(fields.contains("3")&&fields["3"].value("status",1)==0));if(app){update["process_alive"]=true;update["process_evidence"]="helper_pid_start_ticks_fields";}}
 if(raw.contains("boot_ns")&&raw.contains("mono_ns"))update["device_valid"]=true;
 auto metrics=expanded_metrics(field(sample,"metrics"));
 for(const auto&[id,state]:p.states){auto parent=component_parent(id);if(!parent.empty()&&metrics.contains(parent)&&!metrics.contains(id))metrics[id]={{"value",nullptr},{"health","unknown"},{"parent_metric_id",parent}};}
 if(metrics.is_object())for(auto it=metrics.begin();it!=metrics.end();++it)p.state(it.key());
 // State changes are timestamped, never retroactively applied to an already
 // observed window. A prior sample may establish context before from_ns.
 if(!update.empty()){for(auto&[id,s]:p.states){p.extend(id,s,at);s.conditions=merge_conditions(s.conditions,update);}p.global=merge_conditions(p.global,update);p.global_since=at;}
 const auto& health=field(raw,"health_events");if(health.is_array())for(auto&event:health){auto id=event.value("metric_id",std::string(""));if(id.empty())continue;p.state(id);for(auto&[key,state]:p.states)if(key==id||component_parent(key)==id){if(frame_metric(key)&&event.value("inferred",false))continue;auto invalid_at=number(event,"host_time_ns",at);for(auto&span:state.pending)span.until=std::min(span.until,invalid_at);state.until=std::min(state.until,invalid_at);p.settle(key,state,at);state.held=false;state.conditions.erase("component_not_applicable_until_ns");}}
 if(!metrics.is_object())return;
 for(auto it=metrics.begin();it!=metrics.end();++it){const auto&id=it.key();const auto&metric=it.value();auto&s=p.state(id);auto observed=window_for(sample,metric,frame_metric(id));const auto& mapping=field(raw,"clock_mapping");auto mapping_key=field(mapping,"offset_lower_ns").dump()+"|"+field(mapping,"offset_upper_ns").dump();if(id=="app_cpu"||id=="app_cpu_normalized")mapping_key+="|"+field(raw,"pid").dump()+"|"+field(raw,"start_ticks").dump();
  // Identical calibration bounds represent one shared offset uncertainty.
  // Adjacent complete source windows form one union: shrink only its outside
  // boundaries, never charge that same uncertainty once per polling batch.
  // New captures prove continuity in device time. Calibration evidence can
  // change inside that same union; only the union's outer PC bounds are charged.
  if(frame_metric(id)&&device_frame_time(raw)&&raw.contains("frame_epoch"))mapping_key="frame_epoch/"+raw.at("frame_epoch").get<std::string>();
  const bool source_window=frame_metric(id)&&(!metric.value("source",std::string()).starts_with("perfetto_frametimeline")||field(metric,"jank_count").is_number())&&observed.clock==true&&observed.source_end>observed.source_begin&&!raw.value("gap",false)&&!raw.value("context_baseline",false)&&!raw.value("archive_recovery_gap",false);
  const bool adjacent_source=source_window&&s.source_end&&mapping_key==s.mapping_key&&observed.source_begin<=s.source_end&&observed.source_end>s.source_end;
  if(adjacent_source){observed.begin=s.window_valid?s.window_end:*shifted(s.source_begin,std::stoll(mapping.at("offset_upper_ns").get<std::string>()));observed.valid=observed.end>observed.begin;}
  if(source_window&&!observed.valid){if(!adjacent_source)s.source_begin=observed.source_begin;s.source_end=observed.source_end;s.mapping_key=mapping_key;s.window_valid=false;continue;}
  auto counter=counter_anchor(raw,id);
  const auto& resource_fields=field(raw,"fields");
  const bool raw_counter=raw.contains("clock_segment")&&resource_fields.is_object()&&std::any_of(resource_fields.begin(),resource_fields.end(),[](const json&f){return f.contains("read_time");});
  const bool continuous_counter=raw_counter?counters_continue(s.counter,counter):mapping_key==s.mapping_key;
  if(!frame_metric(id)&&valid_value(metric)&&observed.clock==true&&s.window_valid&&continuous_counter&&observed.begin==s.source_upper&&observed.end>s.window_end){observed.begin=s.window_end;observed.valid=true;}
  s.counter=std::move(counter);
  auto through=difference(id)&&observed.valid?std::min(at,observed.end):at;
  // A recovered poll is emitted as gap/context + independently valid runs.
  // Do not settle its yet-to-arrive valid suffix as missing at receipt time.
  if(frame_metric(id)&&!raw.value("archive_recovery_gap",false)&&clock_evidence(raw)==true){
   std::optional<uint64_t> source_end;
   if(raw.value("gap",false)&&raw.contains("gap_end_ns"))source_end=number(raw,"gap_end_ns");
   else if(!raw.value("gap",false)&&observed.source_end>observed.source_begin)source_end=observed.source_end;
   // Even a run shorter than clock uncertainty must not consume the next
   // recoverable run. Its own uncertainty remains excluded from coverage.
   if(source_end){auto boundary=shifted(*source_end,std::stoll(mapping.at("offset_upper_ns").get<std::string>()));
    if(boundary)through=std::min(through,*boundary);}
  }
  // Waiting/no-new-frame and inferred health rows are provisional. Their
  // receipt time cannot settle source time; a later closed window may cover it.
  const bool pending_frame=frame_metric(id)&&!observed.valid&&observed.source_end==0&&
   !raw.value("gap",false)&&!raw.value("context_baseline",false)&&!raw.value("archive_recovery_gap",false)&&
   (metric.value("health","")=="waiting"||(sample.value("source","")=="core_health_v1"||metric.value("source","")=="core_health_v1"));
  if(pending_frame)continue;
  p.settle(id,s,through,difference(id)?&observed:nullptr);
  if(difference(id)){s.window_valid=observed.valid&&observed.clock==true;if(s.window_valid){s.window_end=observed.end;if(!adjacent_source)s.source_begin=observed.source_begin;s.source_end=observed.source_end;s.source_upper=number(metric,"observation_host_upper_ns",number(raw,"source_host_upper_ns",at));s.mapping_key=mapping_key;}else if(frame_metric(id))s.source_end=0;}
  bool valid=valid_value(metric);if(metric.contains("health")&&field(metric,"value").is_number())s.numeric=true;s.value=valid&&field(metric,"value").is_number()?std::optional<double>(metric["value"].get<double>()):std::nullopt;if(valid&&(p.selection?report::contains(*p.selection,at):at>=p.from&&at<p.to))s.count++;
  auto period=number(metric,"sampling_period_ns");auto lower=number(metric,"observation_host_lower_ns",number(raw,"source_host_lower_ns",at));auto ttl=period&&period<=(UINT64_MAX-1000000000ULL)/2?period*2+1000000000ULL:0;
  if(id.starts_with("cpu_frequency.")){if(metric.value("health","")=="not_applicable"&&metric.value("online",json(nullptr))==0&&metric.value("fresh_observation",true))s.conditions["component_not_applicable_until_ns"]=dec(add_limit(lower,ttl));else s.conditions.erase("component_not_applicable_until_ns");}
   s.held=valid&&ttl>0;s.until=ttl?add_limit(lower,ttl):lower;s.clock=clock_evidence(raw);
 }
}
json QualityAccumulator::finish(const json&record){auto&p=*impl_;if(p.finished)return p.result;auto start=number(record,"actual_start_host_ns",p.from),end=number(record,"end_host_ns",p.to);p.to=std::min(p.to,end);if(start>p.from&&p.states.empty())p.from=start;json result=json::object();
 const auto&selected=field(record,"selected_metrics");if(!selected.is_array())throw Error("quality_metrics","记录缺少所选指标集合");
 auto ids=selected.get<std::vector<std::string>>();for(const auto&[id,state]:p.states){auto parent=component_parent(id);if(!parent.empty()&&std::find(ids.begin(),ids.end(),parent)!=ids.end())ids.push_back(id);}
 for(auto&id:ids){auto&s=p.state(id);p.settle(id,s,p.to);json q={{"applicable_time_ns",dec(s.applicable)},{"effective_time_ns",dec(s.effective)},{"unknown_time_ns",dec(s.unknown)},{"not_applicable_time_ns",dec(s.excluded)},{"missing_time_ns",dec(s.missing)},{"coverage",s.applicable?json(100.0*s.effective/s.applicable):json(nullptr)},{"valid_sample_count",s.count},{"unknown_loss",s.loss||s.unknown>0},{"clock_mapping_valid",s.clock_failed?json(false):s.clock_unknown?json(nullptr):json(true)},{"exclusions_count",s.exclusions_count},{"exclusions",s.exclusions},{"exclusions_truncated",s.exclusions_count>s.exclusions.size()},{"policy_version","quality-v1.3"},{"hold_policy","2*actual_period+1s; no carry across invalidation"}};
  if(s.numeric&&!difference(id)){q["value_mean"]=s.weight?json(s.weighted_sum/s.weight):json(nullptr);q["value_weight"]=s.weight;}
  if(id=="slow_frames"){auto config=record.contains("analysis_config")?record.at("analysis_config"):record;auto fps=field(config,"target_fps");auto expectation=config.value("update_expectation",std::string("unknown"));bool eligible=fps.is_number()&&fps.get<double>()>0&&expectation!="on_demand";q["budget_applicability"]=eligible?"applicable":expectation=="on_demand"?"not_applicable":"unknown";q["budget_eligible_time_ns"]=eligible?json(dec(s.effective)):json("0");q["budget_coverage_note"]="预算可判定性不改写帧源适用时长或覆盖率";}
  result[id]=std::move(q);
 }p.finished=true;p.result=result;return result;
}
}
