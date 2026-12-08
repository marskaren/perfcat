#include "perfcat/health.hpp"
#include "perfcat/frame_metrics.hpp"
#include "perfcat/power.hpp"
#include <algorithm>
namespace perfcat {

uint64_t HealthTracker::period_ns(const std::string& id,unsigned period_ms){
 if(frame_metric(id))return 500000000ULL;
 if(id=="battery"||id=="app_pss"||id=="thermal")return 5000000000ULL;
 return period_ms*1000000ULL;
}
void HealthTracker::reset(const std::set<std::string>&selected,uint64_t at,unsigned period_ms){entries_.clear();period_ms_=period_ms;ensure(selected,at);}
void HealthTracker::ensure(const std::set<std::string>&selected,uint64_t at){for(auto&id:selected)if(!entries_.contains(id)){Entry state;state.period=period_ns(id,period_ms_);state.changed=at;entries_[id]=state;}}
void HealthTracker::reset_sources(const std::set<std::string>&selected,uint64_t at){for(auto&id:selected)entries_.erase(id);ensure(selected,at);}
json HealthTracker::invalidate_metrics(const std::set<std::string>&selected,uint64_t now,const std::string&reason){json events=json::array();for(auto&[id,state]:entries_)if(selected.contains(id)){events.push_back({{"metric_id",id},{"health","unknown"},{"host_time_ns",dec(now)},{"reason",reason},{"inferred",false}});state.query_until=0;state.until=now;state.changed=now;state.health="unknown";state.reason=reason;state.recovery_at=0;}return events;}
bool HealthTracker::observe(json&values,uint64_t received,uint64_t sequence,uint64_t generation,uint64_t now,uint64_t waiting){
 bool recovered=false;
 for(auto it=values.begin();it!=values.end();++it){auto found=entries_.find(it.key());if(found==entries_.end())continue;auto&state=found->second;auto&value=it.value();auto status=value.value("health","unknown");const auto ttl=state.period*3;auto observed=std::min(received,number(value,"observation_host_lower_ns",received));
  if(state.seen&&generation!=state.generation){state.recovery_at=0;state.recovery_wait=0;}
  bool fresh=now<=observed+ttl&&(!state.seen||generation!=state.generation||sequence>state.sequence);
  if(state.seen&&generation==state.generation&&sequence<=state.sequence){value["health"]="unknown";value["reason"]="重复或乱序观测不计入健康恢复";value["value"]=nullptr;value["fresh_observation"]=false;value["health_valid_until_host_ns"]=dec(state.until);value["sampling_period_ns"]=dec(state.period);continue;}
  const bool late_frame=status=="valid"&&!fresh&&frame_metric(it.key());
  if(status=="valid"&&!fresh&&!late_frame){status="unknown";value["health"]=status;value["reason"]="迟到或重复观测不能延长健康有效期";value["value"]=nullptr;}
  if(status!=state.health){state.changed=received;state.health=status;}
  state.reason=value.value("reason","");state.sequence=sequence;state.generation=generation;state.seen=true;
  const bool query_fresh=frame_metric(it.key())&&value.value("source_query_healthy",false)&&now<=received+ttl;
  state.query_until=query_fresh?received+ttl:0;
  if(status=="valid"||query_fresh){
   state.until=status=="valid"?observed+ttl:received;
   auto recovery_observed=query_fresh?received:observed;
   if((fresh||query_fresh)&&waiting&&recovery_observed>=waiting){
    if(state.recovery_wait!=waiting){state.recovery_wait=waiting;state.recovery_at=0;}
    if(state.recovery_at&&sequence!=state.recovery_sequence&&recovery_observed>=state.recovery_at+state.period)recovered=true;
    else if(!state.recovery_at){state.recovery_at=recovery_observed;state.recovery_sequence=sequence;}
   }else{state.recovery_at=0;state.recovery_wait=0;}
  }else{state.until=received;state.recovery_at=0;}
  value["health_valid_until_host_ns"]=dec(state.until);value["sampling_period_ns"]=dec(state.period);value["source_sequence"]=dec(sequence);value["target_generation"]=dec(generation);value["fresh_observation"]=fresh||late_frame;
  if(late_frame){value["late_observation"]=true;state.health="unknown";state.reason="历史帧已确认，当前呈现仍待更新";}
 }
 return recovered;
}
json HealthTracker::expire(uint64_t now){json events=json::array();for(auto&[id,state]:entries_)if(state.health=="valid"&&now>=state.until){events.push_back({{"metric_id",id},{"health","unknown"},{"host_time_ns",dec(state.until)},{"reason","超过已选指标健康TTL"},{"inferred",true}});state.changed=state.until;state.health="unknown";state.reason="超过已选指标健康TTL";state.recovery_at=0;}return events;}
json HealthTracker::invalidate(bool frames,uint64_t now,const std::string&reason){json events=json::array();for(auto&[id,state]:entries_)if(frame_metric(id)==frames){events.push_back({{"metric_id",id},{"health","unknown"},{"host_time_ns",dec(now)},{"reason",reason},{"inferred",false}});state.query_until=0;state.until=now;state.changed=now;state.health="unknown";state.reason=reason;state.recovery_at=0;}return events;}
json HealthTracker::snapshot()const{json result=json::object();for(auto&[id,state]:entries_)result[id]={{"health",state.health},{"reason",state.reason},{"health_valid_until_host_ns",dec(state.until)},{"changed_host_ns",dec(state.changed)},{"sampling_period_ns",dec(state.period)},{"last_source_sequence",dec(state.sequence)},{"target_generation",dec(state.generation)}};return result;}
uint64_t HealthTracker::boundary()const{uint64_t result=0;for(auto&[id,state]:entries_)result=std::max(result,std::max({state.until,state.query_until,state.changed}));return result;}
bool HealthTracker::all_unobservable(uint64_t now)const{if(entries_.empty())return false;for(auto&[id,state]:entries_)if((state.health=="valid"&&now<state.until)||now<state.query_until)return false;return true;}
}
