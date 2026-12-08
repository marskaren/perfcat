#include "perfcat/power.hpp"
#include <charconv>
#include <cmath>
#include <sstream>
#include <regex>
namespace perfcat {
namespace {
std::string clean(std::string s){auto a=s.find_first_not_of(" \r\n\t"),b=s.find_last_not_of(" \r\n\t");return a==std::string::npos?"":s.substr(a,b-a+1);}
std::optional<int64_t> integer(std::string text){text=clean(text);if(text.size()>1&&text[0]=='+'&&std::isdigit(static_cast<unsigned char>(text[1])))text.erase(0,1);int64_t n{};auto[end,ec]=std::from_chars(text.data(),text.data()+text.size(),n);if(ec!=std::errc{}||end!=text.data()+text.size()||n==INT64_MIN||n==INT32_MIN)return {};return n;}
std::map<std::string,std::string> properties(const std::string&text){std::map<std::string,std::string>r;std::istringstream in(text);std::string line;while(std::getline(in,line)){auto at=line.find(':');if(at!=std::string::npos)r.emplace(clean(line.substr(0,at)),clean(line.substr(at+1)));}return r;}
bool finite(const json&o,const char*key){return o.contains(key)&&o[key].is_number()&&std::isfinite(o[key].get<double>());}
json electrical_sources(const json& observation){
 auto sources=observation.at("sources");sources.erase("level");sources.erase("temperature_c");
 if(!sources.contains("current_ma")&&observation.contains("rejected_currents")){
  for(const auto& rejected:observation.at("rejected_currents"))if(rejected.at("reason")=="current_unit_suspect"){
   sources["current_ma"]=rejected.at("source");break;
  }
 }
 return sources;
}
}
json normalize_power(const json&w,unsigned period_ms){
 json r={{"schema",1},{"current_ma",nullptr},{"voltage_v",nullptr},{"temperature_c",nullptr},{"level",nullptr},{"status",nullptr},{"plugged",nullptr},{"charge_uah",nullptr},{"energy_nwh",nullptr},{"power_mw",nullptr},{"sources",json::object()},{"reason","来源不支持或不可读"},{"simulated",false},{"sample_period_ns","1000000000"},{"max_interval_ns","2000000000"},{"max_pair_skew_ns","250000000"}};
 r["sample_period_ns"]=dec(period_ms*1000000ULL);r["max_interval_ns"]=dec(std::max(2000000000ULL,period_ms*2000000ULL));
 if(!w.is_object())return r;
 const auto entries=w.value("sysfs",json::object());auto props=properties(w.value("battery_dump",std::string()));
 bool service=w.value("battery_dump_status",1)==0&&w.value("battery_dump",std::string()).find("Current Battery Service state:")!=std::string::npos;
 bool simulated=w.value("battery_dump",std::string()).find("UPDATES STOPPED")!=std::string::npos;r["simulated"]=simulated;
 const auto set=[&](const char*key,std::optional<int64_t> value,double scale,double minimum,double maximum,const std::string&source){if(!value)return;double v=*value*scale;if(!std::isfinite(v)||v<minimum||v>maximum)return;r[key]=v;r["sources"][key]=source;};
 const auto sys=[&](const char*key)->std::optional<int64_t>{if(!entries.contains(key)||entries[key].value("status",1)!=0)return {};return integer(entries[key].value("raw",std::string()));};
 auto battery_type=entries.value("type",json::object());bool standard=battery_type.value("status",1)==0&&clean(battery_type.value("raw",std::string()))=="Battery";
 if(standard){
  if(auto counter=sys("charge_counter");counter&&*counter>=0)r["sysfs_charge_counter_raw"]=std::to_string(*counter);
  set("temperature_c",sys("temp"),.1,-100,200,"sysfs_battery_temp_deciC_v1");set("level",sys("capacity"),1,0,100,"sysfs_battery_capacity_v1");
  set("voltage_v",sys("voltage_now"),.000001,.1,30,"sysfs_battery_voltage_uV_v1");

  for(const char*key:{"charge_now","energy_now"})if(auto value=sys(key);value&&*value>=0){auto output=std::string(key)=="charge_now"?"charge_uah":"energy_nwh";if(std::string(key)=="charge_now"||*value<=INT64_MAX/1000){r[output]=std::to_string(std::string(key)=="charge_now"?*value:*value*1000);r["sources"][output]=std::string("sysfs_battery_")+key+"_remaining_v1";}}
 }
 if(service){
  if(r["temperature_c"].is_null())set("temperature_c",integer(props["temperature"]),.1,-100,200,"battery_service_deciC_v1");
  if(r["level"].is_null())set("level",integer(props["level"]),1,0,100,"battery_service_percent_v1");
  if(r["voltage_v"].is_null())set("voltage_v",integer(props["voltage"]),.001,.1,30,"battery_service_mV_v1");
  r["raw_status"]=props["status"];
  static const std::map<std::string,std::string> statuses={{"1","Unknown"},{"2","Charging"},{"3","Discharging"},{"4","Not charging"},{"5","Full"}};
  if(auto it=statuses.find(props["status"]);it!=statuses.end())r["status"]=it->second;
  bool known=true,plugged=false;for(auto key:{"AC powered","USB powered","Wireless powered"}){auto v=props[key];known&=v=="true"||v=="false";plugged|=v=="true";}
  if(props.contains("Dock powered")){auto v=props["Dock powered"];known&=v=="true"||v=="false";plugged|=v=="true";}
  if(known)r["plugged"]=plugged;
  if(auto q=integer(props["Charge counter"]);r["charge_uah"].is_null()&&q&&*q>=0){r["charge_uah"]=std::to_string(*q);r["sources"]["charge_uah"]="battery_service_remaining_uAh_v1";}
 }
 // Newer Android can expose the Health HAL current via cmd battery. Empty or
 // unsupported responses are never interpreted as zero. This is optional.
 const bool discharging=r["plugged"]==false||r["status"]=="Discharging"||(standard&&entries.contains("status")&&entries["status"].value("status",1)==0&&clean(entries["status"].value("raw",""))=="Discharging");
 r["discharging"]=discharging;
 auto candidate=[&](std::optional<int64_t> raw,const char* source){
  if(!raw||!r["current_ma"].is_null())return;
  set("current_ma",raw,-.001,-100000,100000,source);
  if(!finite(r,"current_ma"))return;
  if(r.contains("rejected_currents")){r.erase("current_unit_suspect");r.erase("unit_warning");r["reason"]="";}
  if(!discharging)return;
  double value=r["current_ma"].get<double>();
  if(value!=0&&std::abs(value)<5)r["unit_warning"]=true;
  if(value<0||(value>0&&value<1)){
   const char* reason=value<0?"current_direction_conflict":"current_unit_suspect";
   r["reason"]=std::string(source)+(value<0?" 电流方向与放电状态冲突 (":" 放电电流原始量级疑似非微安 (")+reason+")";
   r["rejected_currents"].push_back({{"source",source},{"raw",std::to_string(*raw)},{"reason",reason}});
   if(value>0)r["current_unit_suspect"]=true;
   r["current_ma"]=nullptr;r["sources"].erase("current_ma");
  }
 };
 if(standard)candidate(sys("current_now"),"sysfs_battery_current_uA_charge_positive_v1");
 if(w.value("current_command_status",1)==0)candidate(integer(w.value("current_command",std::string())),"battery_service_current_uA_charge_positive_v1");
 auto api=w.value("api",json::object());
 if(api.is_object()&&api.value("contract",std::string())=="perfcat-battery-api-v1"){
  auto prop=[&](const char*name)->std::optional<int64_t>{return api.contains(name)&&api[name].is_string()?integer(api[name].get<std::string>()):std::optional<int64_t>{};};
  candidate(prop("current_ua"),"BatteryManager_CURRENT_NOW_uA_v1");
  if(auto q=prop("charge_uah");q&&*q>=0){r["charge_uah"]=std::to_string(*q);r["sources"]["charge_uah"]="BatteryManager_remaining_uAh_v1";}
  if(auto e=prop("energy_nwh");e&&*e>=0){r["energy_nwh"]=std::to_string(*e);r["sources"]["energy_nwh"]="BatteryManager_remaining_nWh_v1";}
  r["api_contract"]=api["contract"];
 }
 auto span=number(w,"read_end_ns")-std::min(number(w,"read_end_ns"),number(w,"read_begin_ns"));
 auto vsrc=r["sources"].value("voltage_v",std::string()),isrc=r["sources"].value("current_ma",std::string());
 // Prefer the actual electrical read windows, excluding unrelated shell/API work.
 if(finite(r,"current_ma")&&vsrc.starts_with("sysfs_")&&isrc.starts_with("sysfs_")){
  auto lo=std::min(number(entries.at("current_now"),"mono_begin_ns"),number(entries.at("voltage_now"),"mono_begin_ns"));
  auto hi=std::max(number(entries.at("current_now"),"mono_end_ns"),number(entries.at("voltage_now"),"mono_end_ns"));
  if(lo&&hi>=lo)span=hi-lo;
 }
 r["pair_skew_ns"]=dec(span);r["time_matched"]=span<=250000000ULL&&!vsrc.starts_with("battery_service_");
 r["voltage_freshness"]=vsrc.starts_with("battery_service_")?"system_cache_age_unknown":"read_window";
 if(finite(r,"current_ma")&&finite(r,"voltage_v")&&r["time_matched"]==true)r["power_mw"]=r["current_ma"].get<double>()*r["voltage_v"].get<double>();
 if(simulated){for(auto key:{"current_ma","voltage_v","power_mw","temperature_c","level","charge_uah","energy_nwh"})r[key]=nullptr;r["plugged"]=nullptr;r["reason"]="系统电池状态为 UPDATES STOPPED，已排除模拟读数";}
 // A successful standard counter reports remaining charge/energy. Hardware
 // resolution is not promised: zero delta is marked resolution limited.
 r["counter_semantics"]="remaining";r["counter_resolution_basis"]="declared_unit_quantum_hardware_resolution_unverified";
 r["charge_counter_qualified"]=r["sources"].value("charge_uah",std::string()).starts_with("BatteryManager_")||r["sources"].value("charge_uah",std::string()).starts_with("sysfs_battery_charge_now");
 r["energy_counter_qualified"]=r["sources"].contains("energy_nwh");
 r["epoch"]=electrical_sources(r).dump();return r;
}
bool qualified_power_counter(const json& observation,const std::string& id){
 const bool charge=id=="battery_charge";
 const char* counter=charge?"charge_uah":"energy_nwh";
 return observation.value(charge?"charge_counter_qualified":"energy_counter_qualified",false)
     && observation.value("counter_semantics","")=="remaining"
     && observation.contains(counter)&&observation.at(counter).is_string();
}
bool power_source_available(const json& observation,const std::string& id){
 if(id=="battery_charge"||id=="battery_energy")
  return observation.value("plugged",json(nullptr)).is_boolean() &&
      (qualified_power_counter(observation,id)||finite(observation,id=="battery_charge"?"current_ma":"power_mw"));
 return finite(observation,id=="battery_voltage"?"voltage_v":id=="battery_current"?"current_ma":"power_mw");
}
json normalize_thermal(const json&w){
 json details=json::array();auto text=w.value("thermal_dump",std::string());
 if(w.value("thermal_dump_status",1)!=0)return details;
 // Cached temperatures are the last callback values and may be hours old.
 // Only the explicit synchronous HAL response is a new temperature observation.
 auto begin=text.find("Current temperatures from HAL:");std::string block;
 if(begin!=std::string::npos){auto end=text.find("Current cooling devices from HAL:",begin);auto thresholds=text.find("Temperature static thresholds from HAL:",begin);end=std::min(end,thresholds);block=text.substr(begin,end==std::string::npos?std::string::npos:end-begin);}
 std::regex rx(R"(Temperature\{mValue=([-+0-9.eE]+), mType=(-?[0-9]+), mName=([^,}\r\n]+), mStatus=([0-9]+)\})");
 for(std::sregex_iterator it(block.begin(),block.end(),rx),last;it!=last&&details.size()<64;++it){
  try{double value=std::stod((*it)[1]);int type=std::stoi((*it)[2]);auto name=(*it)[3].str();if(!std::isfinite(value)||name.size()>128)continue;
   const bool bcl=type>=6&&type<=8;
   if((!bcl&&(value< -100||value>250))||(type==6&&value<0)||(type==8&&(value<0||value>100)))continue;
   const char* unit=type==6?"mV":type==7?"mA":type==8?"%":"°C";
   const auto label=type==0?"CPU":type==1?"GPU":type==2?"电池":type==3?"机身":type==6?"BCL 电压":type==7?"BCL 电流":type==8?"BCL 电量":"未分类热传感器";
   details.push_back({{"id","thermal."+std::to_string(type)+"."+name},{"label",std::string(label)+" · "+name},{"value",value},{"unit",unit},{"health","valid"},{"source","thermalservice_current_HAL_v2"},{"freshness","synchronous_HAL_query"},{"sensor_name",name},{"sensor_type",type},{"physical_kind","HAL_reported_may_be_virtual"},{"thermal_status",std::stoi((*it)[4])}});
  }catch(const std::exception&){}
 }
 std::smatch status;if(std::regex_search(text,status,std::regex("Thermal Status: ([0-6])")))details.push_back({{"id","thermal.status"},{"label","热限制等级"},{"value",status[1].str()},{"unit",""},{"health","valid"},{"source","thermalservice_status_v1"}});
 return details;
}
void PowerAccumulator::check_units(json& o){
 auto epoch=o.value("epoch","");
 if(o.contains("sources")&&o["sources"].is_object()&&o.value("clock_valid",false)&&!o.value("simulated",false)){
  auto sources=electrical_sources(o);auto suffix=sources.dump(),legacy=o["sources"].dump();
  // Preserve the boot/generation/clock prefix, including for older recordings
  // whose epoch included level/temperature or omitted a rejected current source.
  auto prefix=epoch;
  if(epoch.ends_with(legacy))prefix.resize(epoch.size()-legacy.size());
  else if(epoch.ends_with(suffix))prefix.resize(epoch.size()-suffix.size());
  else prefix.clear();
  if(epoch==prefix+legacy||epoch==prefix+suffix){
   epoch=prefix+suffix;o["epoch"]=epoch;
   if(o.contains("rejected_currents"))for(const auto& rejected:o.at("rejected_currents")){
    if(rejected.at("reason")!="current_unit_suspect")continue;
    sources["current_ma"]=rejected.at("source");auto rejected_epoch=prefix+sources.dump();
    unit_evidence_.try_emplace(rejected_epoch,json{{"reason","放电电流原始量级疑似非微安 (current_unit_suspect)"},{"unit_check_source",rejected.at("source")},{"unit_check_raw",rejected.at("raw")}});
    current_based_.erase(rejected_epoch);
   }
  }
 }
 auto evidence=unit_evidence_.find(epoch);
 bool discharge=o.value("discharging",false)||o.value("plugged",json(nullptr))==false||o.value("status",json(nullptr))=="Discharging";
 if(evidence==unit_evidence_.end()&&o.value("clock_valid",false)&&!o.value("simulated",false)){
  json diagnostic=json::object();
  if(o.value("current_unit_suspect",false)){
   for(const auto key:{"reason","unit_check_counter","counter_discharge_ma","counter_interval_ns","counter_mean_current_ma"})
    if(o.contains(key))diagnostic[key]=o.at(key);
   diagnostic["current_unit_suspect"]=true;
  }else if(discharge&&finite(o,"current_ma")&&o["current_ma"].get<double>()>=0){
   double current=o["current_ma"];auto now=number(o,"mono_ns");
   if(current>0&&current<1)diagnostic["reason"]="放电电流原始量级疑似非微安 (current_unit_suspect)";
   bool continuous=previous_.is_object()&&previous_.value("epoch","")==epoch&&finite(previous_,"current_ma")&&now>number(previous_,"mono_ns");
   if(!continuous)anchors_.clear();
   for(const char* counter:{"charge_uah","sysfs_charge_counter_raw"}){
    auto anchor=anchors_.find(counter);
    if(anchor!=anchors_.end()){
     auto dt=now-number(previous_,"mono_ns");
     anchor->second.current_area+=(previous_["current_ma"].get<double>()+current)*0.5L*dt;
    }
    if(!o.contains(counter)||!o[counter].is_string())continue;
    auto value=integer(o[counter].get<std::string>());if(!value||*value<0){anchors_.erase(counter);continue;}
    if(anchor!=anchors_.end()){
     auto& prior=anchor->second;if(prior.charge==*value)continue;
     auto span=now-prior.mono;
     if(prior.charge>*value&&span){
      double average=static_cast<double>(prior.current_area/span);
      double discharge_ma=(prior.charge-*value)*3.6e9/span;
      if(current>0&&current<5&&average>0&&average<5&&discharge_ma>50&&discharge_ma>=200*average&&discharge_ma<=5000*average){
       diagnostic={{"reason","电流量级与电量计数器不符 (current_unit_suspect)"},{"unit_check_counter",counter},{"counter_discharge_ma",discharge_ma},{"counter_interval_ns",dec(span)},{"counter_mean_current_ma",average}};
       break;
      }
     }
    }
    anchors_.insert_or_assign(counter,CounterAnchor{now,*value,0});
   }
  }else anchors_.clear();
  if(!diagnostic.empty()){
   evidence=unit_evidence_.emplace(epoch,std::move(diagnostic)).first;
   current_based_.erase(epoch);anchors_.clear();
  }
 }
 if(evidence!=unit_evidence_.end()){
  if(finite(o,"current_ma"))o["rejected_current_ma"]=o["current_ma"];
  o.update(evidence->second);o["unit_warning"]=true;o["current_unit_suspect"]=true;
  o["current_ma"]=nullptr;o["power_mw"]=nullptr;
 }
}
void PowerAccumulator::begin_measurement(uint64_t from){
 ranges_={{from,UINT64_MAX}};independent_.clear();current_based_.clear();excluded_=0;
 if(previous_.is_object()){auto baseline=std::move(previous_);previous_=nullptr;accumulate(baseline);}
}
void PowerAccumulator::observe(json& o){
 if(!o.is_object()||!o.value("clock_valid",false)){reset();return;}
 check_units(o);
 if(o.is_object()&&(o.value("plugged",json(nullptr))==false||o.value("status",json(nullptr))=="Discharging")&&finite(o,"current_ma")&&o["current_ma"].get<double>()<0){
  o["current_ma"]=nullptr;o["power_mw"]=nullptr;
 }
 accumulate(o);
}
void PowerAccumulator::accumulate(const json& o){
 const auto epoch=o.value("epoch","");
 period_ns_=number(o,"sample_period_ns",period_ns_);
 auto host=number(o,"host_ns");
 if(report::contains(ranges_,host)){
  for(auto [id,key]:{std::pair{"battery_current","current_ma"},{"battery_voltage","voltage_v"},{"battery_power","power_mw"}}){
   if(!finite(o,key))continue;
   auto& t=std::string_view(id)=="battery_voltage"?independent_[id]:current_based_[epoch][id];double value=o[key];t.minimum=std::min(value,t.minimum.value_or(value));t.maximum=std::max(value,t.maximum.value_or(value));
  }
 }
 if(previous_.is_null()){previous_=o;return;}auto old=std::move(previous_);previous_=o;
 auto a=number(old,"host_ns"),b=number(o,"host_ns"),ma=number(old,"mono_ns"),mb=number(o,"mono_ns"),ba=number(old,"boot_ns"),bb=number(o,"boot_ns");
 if(b<=a||mb<=ma||bb<=ba||mb-ma>number(o,"max_interval_ns",2000000000ULL)||b-a>number(o,"max_interval_ns",2000000000ULL)+500000000ULL||old.value("epoch","")!=o.value("epoch","")||std::llabs(static_cast<int64_t>(bb-ba)-static_cast<int64_t>(mb-ma))>50000000LL)return;
 auto overlaps=report::intersection(ranges_,report::Ranges{{a,b}});uint64_t covered=report::duration(overlaps);if(!covered)return;
 bool unplugged=old.value("plugged",json(nullptr))==false&&o.value("plugged",json(nullptr))==false;
 if(old.value("plugged",json(nullptr))==true&&o.value("plugged",json(nullptr))==true)excluded_+=covered;
 auto integrate=[&](const char*key)->std::optional<long double>{if(!finite(old,key)||!finite(o,key))return {};long double area=0,x=old[key].get<double>(),y=o[key].get<double>();
  for(auto range:overlaps){long double t0=static_cast<long double>(range.begin-a)/(b-a),t1=static_cast<long double>(range.end-a)/(b-a);area+=(x+(y-x)*t0+x+(y-x)*t1)/2*(mb-ma)*(t1-t0);}return area;};
 auto accumulate=[&](const char*id,long double amount,const std::string&method,bool resolution=false){auto&t=(std::string_view(id)=="battery_voltage"||method=="remaining_counter_delta_v1")?independent_[id]:current_based_[epoch][id];t.sum+=amount;t.host_ns+=covered;t.device_ns+=static_cast<long double>(mb-ma)*covered/(b-a);++t.count;t.methods.insert(method);t.sources.insert(o.value("sources",json::object()).dump());t.resolution_limited|=resolution;};
 for(auto[id,key]:std::vector<std::pair<const char*,const char*>>{{"battery_current","current_ma"},{"battery_voltage","voltage_v"},{"battery_power","power_mw"}})if(auto sum=integrate(key))accumulate(id,*sum,"trapezoid_device_time_v1");
 if(!unplugged||old.value("simulated",false)||o.value("simulated",false))return;
 for(auto[id,key,counter,divisor]:std::vector<std::tuple<const char*,const char*,const char*,long double>>{{"battery_charge","current_ma","charge_uah",1000.L},{"battery_energy","power_mw","energy_nwh",1000000.L}}){
  bool used=false;
  if(qualified_power_counter(old,id)&&qualified_power_counter(o,id)){
   if(covered!=b-a)continue;
   auto before=integer(old[counter].get<std::string>()),after=integer(o[counter].get<std::string>());
   if(before&&after&&*before>=*after){long double delta=static_cast<long double>(*before-*after)/divisor;long double limit=(std::string(id)=="battery_charge"?100000.L:3000000.L)*(mb-ma)/3600e9L;
    if(delta<=limit){accumulate(id,delta,"remaining_counter_delta_v1",*before==*after);used=true;}
   }
   // A reset/jump never falls back across the same suspect interval.
   if(!used)continue;
  }
  // A charging-direction endpoint with no external supply is contradictory.
  // Consumption requires two qualified discharge endpoints.
  if(!used&&finite(old,key)&&finite(o,key)&&old[key].get<double>()>=0&&o[key].get<double>()>=0)
   if(auto sum=integrate(key))accumulate(id,*sum/3600e9L,"trapezoid_device_time_v1");
 }
}
json PowerAccumulator::finish(uint64_t from,uint64_t to,const std::set<std::string>&selected)const{
 auto duration=to>from?report::duration(report::intersection(ranges_,report::Ranges{{from,to}})):0;json result=json::object();
 for(const auto&id:selected){if(!power_metric(id))continue;auto it=independent_.find(id);Total t=it==independent_.end()?Total{}:it->second;
  for(const auto& [epoch,metrics]:current_based_){
   auto found=metrics.find(id);if(found==metrics.end())continue;
   const auto& part=found->second;t.sum+=part.sum;t.device_ns+=part.device_ns;t.host_ns+=part.host_ns;t.count+=part.count;
   if(part.minimum)t.minimum=std::min(t.minimum.value_or(*part.minimum),*part.minimum);
   if(part.maximum)t.maximum=std::max(t.maximum.value_or(*part.maximum),*part.maximum);
   t.methods.insert(part.methods.begin(),part.methods.end());t.sources.insert(part.sources.begin(),part.sources.end());
  }
  bool cumulative=id=="battery_charge"||id=="battery_energy";
  auto applicable=cumulative?duration-std::min(duration,excluded_):duration,effective=std::min(applicable,t.host_ns);auto unit=id=="battery_current"?"mA":id=="battery_voltage"?"V":id=="battery_power"?"mW":id=="battery_charge"?"mAh":"mWh";
  json total=t.count?json(static_cast<double>(t.sum)):json(nullptr);json mean=t.device_ns>0?json(static_cast<double>(t.sum/t.device_ns)):json(nullptr);
  if(cumulative)mean=nullptr;
  result[id]={{"mean",mean},{"min",t.minimum?json(*t.minimum):json(nullptr)},{"max",t.maximum?json(*t.maximum):json(nullptr)},{"count",t.count},{"unit",unit},{"aggregation","battery_device_time_v1"},{"algorithm_version","battery-energy-v1"},{"coverage",applicable?json(100.0*effective/applicable):json(nullptr)},{"effective_time_ns",dec(effective)},{"effective_device_time_ns",dec(static_cast<uint64_t>(t.device_ns))},{"applicable_time_ns",dec(applicable)},{"selected_time_ns",dec(duration)},{"unknown_time_ns",dec(applicable-effective)},{"supply_excluded_time_ns",dec(cumulative?std::min(duration,excluded_):0)},{"complete",applicable>0&&effective==applicable},{"scope","whole_device_battery"},{"methods",t.methods},{"sources",t.sources},{"sampling_period_ns",dec(period_ns_)},{"coverage_policy","battery_interval_union_v1"},{"resolution_limited",t.resolution_limited},{"reason",applicable==0?"所选区间均有外部供电，不适用":t.count?"有效区间统计；非 App 独占耗电":"尚无合格连续区间"}};
  if(cumulative){result[id]["observed_total"]=total;result[id]["total"]=total;result[id]["mean_power_mw"]=id=="battery_energy"&&t.device_ns>0?json(static_cast<double>(t.sum*3600e9L/t.device_ns)):json(nullptr);result[id]["mean_current_ma"]=id=="battery_charge"&&t.device_ns>0?json(static_cast<double>(t.sum*3600e9L/t.device_ns)):json(nullptr);result[id]["display_basis"]="有效区间累计";}
 }
 return result;
}
}
