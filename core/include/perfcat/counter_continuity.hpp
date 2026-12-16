#pragma once
#include "observations.hpp"
#include "network_rates.hpp"

namespace perfcat {
// Reconstructable from persisted raw v2/v3 field bounds and counters. Host
// calibration is evidence about the mapping, not the counter's identity.
struct CounterAnchor {
 bool valid=false;
 std::string identity;
 uint64_t mono{},boot{};
 int64_t offset_lower{},offset_upper{};
 std::vector<uint64_t> counters;
};
inline CounterAnchor counter_anchor(const json&raw,const std::string&id){
 CounterAnchor a;
 try{
  bool app=id=="app_cpu"||id=="app_cpu_normalized",system=id=="system_cpu"||id=="app_cpu_normalized";
  bool network=id=="system_network"||id.starts_with("system_network.");
  if((!app&&!system&&!network)||!raw.contains("clock_segment")||raw.value("clock_discontinuity",false)||raw.value("archive_recovery_gap",false))return a;
  const auto&fields=raw.at("fields");
  auto good=[&](const char*tag){return fields.contains(tag)&&fields[tag].value("status",1)==0&&fields[tag].value("clock_valid",false)&&fields[tag].contains("read_time");};
  const char*tag=app?"1":system?"2":"10";
  if(!good(tag)||(system&&(!good("2")||!good("4"))))return a;
  const auto&f=fields.at(tag);const auto&t=f.at("read_time");
  auto mb=number(t,"mono_begin_ns"),me=number(t,"mono_end_ns"),bb=number(t,"boot_begin_ns"),be=number(t,"boot_end_ns");
  if(!mb||me<mb||be<bb)return a;
  a.mono=mb+(me-mb)/2;a.boot=bb+(be-bb)/2;
  json identity=json::array({id,raw.value("resource_session",std::string()),raw.value("boot_id",std::string()),raw.at("clock_segment")});
  if(app){if(!number(raw,"pid")||!number(raw,"start_ticks")||!number(raw,"clock_ticks"))return a;identity.push_back(raw.at("pid"));identity.push_back(raw.at("start_ticks"));identity.push_back(raw.at("clock_ticks"));a.counters={number(f,"utime"),number(f,"stime")};}
  if(system){identity.push_back(fields.at("4").at("value"));for(const auto&n:fields.at("2").at("ticks"))a.counters.push_back(std::stoull(n.get<std::string>()));}
  if(network){
   std::map<std::string,json>interfaces;for(const auto&v:f.at("interfaces"))interfaces.emplace(v.at("name").get<std::string>(),v);
   const auto* rate=network_rate(id);
   for(const auto&[name,v]:interfaces){
    if(rate ? rate->includes(network_link(name,v.value("class",0))) :
       id=="system_network"||id=="system_network."+name+".rx"||id=="system_network."+name+".tx"){
     identity.push_back(name);identity.push_back(v.at("class"));
     if(rate ? rate->download : !id.ends_with(".tx"))a.counters.push_back(number(v,"rx_bytes"));
     if(rate ? !rate->download : !id.ends_with(".rx"))a.counters.push_back(number(v,"tx_bytes"));
    }
   }
  }
  const auto&mapping=raw.at("clock_mapping");a.offset_lower=std::stoll(mapping.at("offset_lower_ns").get<std::string>());a.offset_upper=std::stoll(mapping.at("offset_upper_ns").get<std::string>());
  a.identity=identity.dump();a.valid=!a.counters.empty()&&a.offset_upper>=a.offset_lower;
 }catch(const std::exception&){a.valid=false;}
 return a;
}
inline bool counters_continue(const CounterAnchor&a,const CounterAnchor&b){
 if(!a.valid||!b.valid||a.identity!=b.identity||a.counters.size()!=b.counters.size()||!awake_interval(a.boot,a.mono,b.boot,b.mono))return false;
 // Conflicting calibrations are not evidence of a shared offset. Keep a gap
 // rather than hiding a clock jump behind a counter epoch label.
 if(std::max(a.offset_lower,b.offset_lower)>std::min(a.offset_upper,b.offset_upper))return false;
 for(size_t i=0;i<a.counters.size();++i)if(b.counters[i]<a.counters[i])return false;
 return true;
}
}
