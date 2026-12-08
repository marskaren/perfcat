#include "perfcat/comparison.hpp"
#include "perfcat/power.hpp"
#include "perfcat/observations.hpp"
#include "perfcat/frame_metrics.hpp"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace perfcat {
namespace {
const json absent;
const json& item(const json& object,const std::string& key){if(!object.is_object())return absent;auto at=object.find(key);return at==object.end()?absent:*at;}
json value(const json& input){return input.is_object()&&input.contains("value")?input.at("value"):input;}
bool known(const json& input){auto v=value(input);if(v.is_null())return false;if(v.is_string()){auto s=v.get<std::string>();auto first=s.find_first_not_of(" \t\r\n"),last=s.find_last_not_of(" \t\r\n");if(first==std::string::npos)return false;s=s.substr(first,last-first+1);std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return c<128?static_cast<char>(std::tolower(c)):static_cast<char>(c);});return s!="unknown"&&s!="未知"&&s!="unavailable"&&s!="not_available";}return v.is_primitive();}
std::optional<double> scalar(const json& input){auto v=value(input);if(!v.is_number())return {};auto x=v.get<double>();return std::isfinite(x)?std::optional<double>(x):std::nullopt;}
bool yes(const json& j,const char* key){return item(j,key)==true;}
bool no(const json& j,const char* key){return item(j,key)==false;}
struct Definition{std::string semantics,scope;bool frame=false,sensor=false,ratio=true,render_affected=true;};
Definition definition(const std::string& id){
 static const std::map<std::string,Definition> definitions={
  {"fps",{"presented_frames_per_second","main_surface",true}},
  {"frame_interval",{"closed_presented_interval","main_surface",true}},
  {"slow_frames",{"eligible_budget_slow_interval","main_surface",true}},
  {"long_frames",{"closed_interval_over_100ms","main_surface",true}},
  {"tool_jank",{"presented_interval_spike_jank_v1","main_surface",true}},
  {"tool_big_jank",{"presented_interval_spike_big_jank_v1","main_surface",true}},
  {"system_jank",{"platform_classified_frame","main_surface",true}},
  {"app_cpu",{"process_cpu_single_core_equivalent","main_process"}},
  {"app_cpu_normalized",{"process_cpu_total_capacity_share","main_process"}},
  {"system_cpu",{"system_busy_total_capacity_share","whole_device"}},
  {"app_rss",{"resident_set_size","main_process"}},
  {"app_pss",{"proportional_set_size","main_process"}},
  {"uid_rx",{"uid_received_bytes","target_uid"}},
  {"uid_tx",{"uid_transmitted_bytes","target_uid"}},
  {"uid_network",{"uid_network_bytes","target_uid"}},
  {"system_rx",{"device_received_bytes","whole_device"}},
  {"system_tx",{"device_transmitted_bytes","whole_device"}},
  {"gpu",{"gpu_engine_busy_share","gpu_engine"}},
  {"gpu_clock",{"gpu_clock_frequency","gpu_engine"}},
  {"temperature",{"sensor_temperature","sensor",false,true,false,false}},
  {"thermal",{"sensor_temperature","sensor",false,true,false,false}},
  {"battery_temperature",{"battery_temperature","sensor",false,true,false,false}},
  {"battery_current",{"battery_net_current","whole_device_battery",false,false,false}},
  {"battery_voltage",{"battery_voltage","whole_device_battery",false,false,false}},
  {"battery_power",{"battery_net_power","whole_device_battery",false,false,false}},
  {"battery_charge",{"unplugged_battery_charge","whole_device_battery",false,false,false}},
  {"battery_energy",{"unplugged_battery_energy","whole_device_battery",false,false,false}},
  {"current",{"battery_net_current","sensor",false,true,false}},
  {"voltage",{"battery_voltage","sensor",false,true,true}}
 };auto at=definitions.find(id);return at==definitions.end()?Definition{}:at->second;
}
json condition(const json& record,const std::string& name){
 auto declared=item(item(record,"comparison_conditions"),name);if(!declared.is_null())return value(declared);
 const auto& target=item(record,"target");
 if(name=="device_identity")return item(target,"serial");
 if(name=="system_build")return item(target,"build_fingerprint");
 if(name=="app_version")return item(target,"version_code");
 if(name=="target_fps"||name=="update_expectation"){auto analysis=item(item(record,"analysis_config"),name);return analysis.is_null()?item(record,name):analysis;}
 return item(target,name);
}
json metric_fact(const json& record,const json& metric,const std::string& id,const std::string& field){
 auto direct=item(metric,field);if(!direct.is_null())return value(direct);
 auto configured=item(item(item(record,"metric_definitions"),id),field);if(!configured.is_null())return value(configured);
 auto source=item(item(record,"capture_sources"),id);
 if(field=="source")return source.is_string()?source:value(item(source,field));
 if(field=="algorithm_version"){auto algorithm=item(source,field);return algorithm.is_null()?item(record,field):value(algorithm);}
 return value(item(source,field));
}
bool matching_proof(const json& a,const json& b,const std::string& key){const auto& x=item(a,key);const auto& y=item(b,key);return yes(x,"verified")&&yes(y,"verified")&&known(item(x,"version"))&&x==y;}
json interval(const json& result){auto i=item(result,"interval");if(!i.is_null())return i;i=item(item(result,"summary"),"interval");if(!i.is_null())return i;i=item(item(result,"record"),"_report_interval");if(!i.is_null())return i;return {{"from_ms",0},{"to_ms",item(item(result,"summary"),"duration_ms")}};}
std::optional<double> duration(const json& result){return scalar(item(item(result,"summary"),"duration_ms"));}
std::optional<double> effective_seconds(const json& metric){auto quality=item(metric,"quality");auto ns=item(quality,"effective_time_ns");if(ns.is_null())ns=item(metric,"effective_time_ns");try{json q={{"n",ns}};auto n=number(q,"n");return n?std::optional<double>(static_cast<double>(n)/1e9):std::nullopt;}catch(...){return {};}}
std::string count_key(const std::string& id){return tool_jank_metric(id)?"event_count":id=="slow_frames"?"slow_count":id=="long_frames"?"long_count":id=="system_jank"?"jank_count":"total";}
std::set<std::string> selected_set(const json& record){std::set<std::string> selected;auto items=item(record,"selected_metrics");if(items.is_array())for(auto& id:items)if(id.is_string())selected.insert(id.get<std::string>());return selected;}
std::optional<double> statistic(const json& m,const std::string& id,const std::string& stat){
 if(tool_jank_metric(id)&&(stat=="per_10min"||stat=="event_rate_per_10min"))return scalar(item(m,"event_rate_per_10min"));
 if(stat=="total"||stat=="per_10min"){auto total=scalar(item(m,count_key(id)));if(stat=="total")return total;auto seconds=effective_seconds(m);return total&&seconds?std::optional<double>(*total / *seconds * 600.0):std::nullopt;}
 return scalar(item(m,stat));
}
std::optional<double> exact_conversion(const std::string& from,const std::string& to){
 // Versioned exact scale conversions only. No RSS/PSS, semantic, temperature,
 // or source conversion can be introduced by a matching numeric formula.
 static const std::map<std::string,std::pair<std::string,double>> units={
  {"B",{"bytes",1}},{"bytes",{"bytes",1}},{"KiB",{"bytes",1024}},{"MiB",{"bytes",1048576}},
  {"ns",{"time",1}},{"us",{"time",1000}},{"ms",{"time",1000000}},{"s",{"time",1000000000}}
 };auto f=units.find(from),t=units.find(to);if(f==units.end()||t==units.end()||f->second.first!=t->second.first)return {};return f->second.second/t->second.second;
}
struct Verdict{int severity=0;std::vector<std::string>reasons;void add(int level,const std::string& reason){severity=std::max(severity,level);if(std::find(reasons.begin(),reasons.end(),reason)==reasons.end())reasons.push_back(reason);}};
void compare_fact(Verdict& verdict,const json& a,const json& b,int severity,const std::string& label){if(!known(a)||!known(b))verdict.add(severity,label+"未知");else if(value(a)!=value(b))verdict.add(severity,label+"不同");}
void quality(Verdict& verdict,const json& metric,const std::string& side,bool frame){
 auto q=item(metric,"quality");auto coverage=scalar(item(q,"coverage"));if(!coverage)coverage=scalar(item(metric,"coverage"));
 if(!coverage||*coverage<99.0||*coverage>100.000001)verdict.add(1,side+"适用覆盖不足99%或未知");
 if(item(q,"unknown_loss")!=false)verdict.add(1,side+"未知丢失尚未排除");
 if(item(q,"clock_mapping_valid")!=true)verdict.add(1,side+(frame?"时钟映射失败或未知":"时间覆盖证据不完整"));
 auto n=scalar(item(q,"valid_sample_count"));if(!n)n=scalar(item(metric,"count"));if(n&&*n<=0)verdict.add(2,side+"没有有效结果");
}
}

json applicability_summary(const std::string& id,const json& intervals,uint64_t from,uint64_t to){
 if(to<=from||!intervals.is_array())throw Error("invalid_applicability","适用性分析需要正区间和证据分段数组");
 auto d=definition(id);bool frame=d.frame;bool process=d.scope=="main_process";bool uid=d.scope=="target_uid";
 std::vector<json> spans;for(auto& span:intervals){auto lo=number(span,"start_ns"),hi=number(span,"end_ns");if(hi<=lo)throw Error("invalid_applicability","适用分段必须具有正时长");if(hi>from&&lo<to)spans.push_back(span);}
 std::sort(spans.begin(),spans.end(),[](auto&a,auto&b){return number(a,"start_ns")<number(b,"start_ns");});
 uint64_t effective=0,excluded=0,missing=0,unknown=0,cursor=from;bool mapping_unknown=false,mapping_failed=false,loss=false;json exclusions=json::array();
 for(auto& span:spans){auto lo=std::max(from,number(span,"start_ns")),hi=std::min(to,number(span,"end_ns"));if(lo<cursor)throw Error("overlapping_applicability","适用状态证据分段重叠，不能重复计时");unknown+=lo-cursor;cursor=hi;auto length=hi-lo;
  auto evidence=item(span,"evidence");std::string reason;
  if((frame||process)&&no(span,"process_alive")&&condition_proven(span,"process_alive"))reason="已确认主进程退出";
  else if(frame&&no(span,"screen_on")&&condition_proven(span,"screen_on"))reason="已确认屏幕关闭";
  else if(frame&&no(span,"foreground")&&condition_proven(span,"foreground"))reason="已确认目标后台";
  if(tool_jank_metric(id)&&span.value("update_expectation","")=="on_demand")reason="已声明场景为按需更新";
  if(!reason.empty()){excluded+=length;exclusions.push_back({{"start_ns",dec(lo)},{"end_ns",dec(hi)},{"reason",reason},{"evidence",evidence}});continue;}
  const bool legacy_frame_state=!span.contains("owner_verified")&&yes(span,"foreground")&&yes(span,"screen_on")&&yes(span,"process_alive");
  bool object_known=frame?(frame_conditions_observed(span)||legacy_frame_state):process?yes(span,"process_alive"):uid?yes(span,"uid_verified"):yes(span,"device_valid");
  bool clock=frame?yes(span,"clock_mapping_valid"):!no(span,"clock_mapping_valid");if(frame&&!known(item(span,"clock_mapping_valid")))mapping_unknown=true;if(no(span,"clock_mapping_valid"))mapping_failed=true;
  if(yes(span,"unknown_loss")||item(span,"source_complete")!=true)loss=true;
  if(object_known&&yes(span,"source_valid")&&yes(span,"source_complete")&&clock)effective+=length;
  else if(object_known&&no(span,"source_valid"))missing+=length;
  else unknown+=length;
 }
 unknown+=to-cursor;auto applicable=to-from-excluded;
 return {{"total_time_ns",dec(to-from)},{"applicable_time_ns",dec(applicable)},{"effective_time_ns",dec(effective)},{"not_applicable_time_ns",dec(excluded)},{"missing_time_ns",dec(missing)},{"unknown_time_ns",dec(unknown)},{"coverage",applicable?json(100.0*effective/applicable):json(nullptr)},{"unknown_loss",loss||unknown>0},{"clock_mapping_valid",mapping_failed?json(false):mapping_unknown?json(nullptr):json(true)},{"exclusions",exclusions},{"policy_version","applicability-v1.3"}};
}

json compare_records(const json& a,const json& b,const json& options){
 const auto& ar=item(a,"record");const auto& br=item(b,"record");const auto& am=item(item(a,"summary"),"metrics");const auto& bm=item(item(b,"summary"),"metrics");
 if(!ar.is_object()||!br.is_object()||!am.is_object()||!bm.is_object())throw Error("comparison_input","比较需要双方已冻结记录和完整原始数据汇总");
 json rows=json::array(),single=json::array();auto selected_a=selected_set(ar),selected_b=selected_set(br);auto ids=selected_a;ids.insert(selected_b.begin(),selected_b.end());
 for(const auto&id:ids){if(!selected_a.contains(id)||!selected_b.contains(id)){single.push_back({{"metric_id",id},{"side",selected_a.contains(id)?"a":"b"},{"reason","另一侧未采集该指标，不生成差异"}});continue;}
  const auto& x=item(am,id);const auto& y=item(bm,id);auto d=definition(id);Verdict v;
  std::string stat=id=="battery_energy"?"mean_power_mw":id=="battery_charge"?"mean_current_ma":tool_jank_metric(id)?"event_rate_per_10min":id=="slow_frames"?"slow_ratio":id=="long_frames"?"long_ratio":id=="system_jank"?"jank_ratio":"mean";auto global=item(options,"statistic");if(global.is_string()&&global!="auto")stat=global.get<std::string>();auto chosen=item(item(options,"statistics"),id);if(chosen.is_string())stat=chosen.get<std::string>();
  static const std::set<std::string> supported{"observed_total","mean_power_mw","mean_current_ma","mean","min","max","p95_ms","p99_ms","slow_ratio","long_ratio","jank_ratio","total","per_10min","event_rate_per_10min","event_ratio","one_percent_low_fps","fps_stddev","fps_variance","fps_median","fps_med_range","fps_interquartile_range","fps_below_threshold_ratio","fps_drop_per_hour","stddev_ms","variance_ms2","delta_event_count","delta_event_rate_per_hour","stutter_time_ratio","small_jank_count"};if(!supported.contains(stat))throw Error("comparison_statistic","不支持的比较统计项");
  auto av=statistic(x,id,stat),bv=statistic(y,id,stat);if(!av||!bv)v.add(2,"任一侧没有该统计项的有效数值");
  auto semantics_a=metric_fact(ar,x,id,"semantics"),semantics_b=metric_fact(br,y,id,"semantics");if(semantics_a.is_null()&&!d.semantics.empty())semantics_a=d.semantics;if(semantics_b.is_null()&&!d.semantics.empty())semantics_b=d.semantics;
  compare_fact(v,semantics_a,semantics_b,2,"指标语义");
  auto scope_a=metric_fact(ar,x,id,"measurement_scope"),scope_b=metric_fact(br,y,id,"measurement_scope");if(scope_a.is_null()&&!d.scope.empty())scope_a=d.scope;if(scope_b.is_null()&&!d.scope.empty())scope_b=d.scope;compare_fact(v,scope_a,scope_b,2,"测量对象范围");
  if(!d.sensor)compare_fact(v,item(item(ar,"target"),"package"),item(item(br,"target"),"package"),2,"App包名");
  std::string unit=item(x,"unit").is_string()?x.at("unit").get<std::string>():"";json conversion=nullptr;
  if(stat=="p95_ms"||stat=="p99_ms")unit="ms";
  else if(known(item(x,"unit"))&&known(item(y,"unit"))&&item(x,"unit")!=item(y,"unit")){
   auto factor=exact_conversion(y.at("unit").get<std::string>(),unit);
   if(factor&&bv){*bv*=*factor;if(!std::isfinite(*bv)){bv.reset();v.add(2,"单位转换超出有限数值范围");}conversion={{"version","exact-unit-scale-v1"},{"b_original_unit",y.at("unit")},{"display_unit",unit},{"b_scale",*factor}};}
   else v.add(2,"单位不兼容或没有版本化精确转换");
  }else compare_fact(v,item(x,"unit"),item(y,"unit"),2,"单位");
  static const std::set<std::string> derived={"one_percent_low_fps","fps_stddev","fps_variance","fps_median","fps_med_range","fps_interquartile_range","fps_below_threshold_ratio","fps_drop_per_hour","stddev_ms","variance_ms2","delta_event_count","delta_event_rate_per_hour","stutter_time_ratio","small_jank_count"};
  if(derived.contains(stat))compare_fact(v,item(x,"statistics_algorithm"),item(y,"statistics_algorithm"),2,"新增统计算法版本");
  if(stat=="fps_med_range")compare_fact(v,item(x,"fps_med_range_definition"),item(y,"fps_med_range_definition"),2,"MedRange定义");
  if(stat=="fps_below_threshold_ratio")compare_fact(v,item(x,"fps_low_threshold"),item(y,"fps_low_threshold"),2,"FPS低值门限");
  if(stat.starts_with("fps_")&&derived.contains(stat))for(auto m:{x,y}){auto coverage=scalar(item(m,"stability_coverage")),n=scalar(item(m,"complete_one_second_buckets"));if(!coverage||*coverage<99||!n||*n<2)v.add(1,"完整1秒桶覆盖不足99%或有效桶少于2个");}
  if(stat=="one_percent_low_fps")for(auto m:{x,y}){auto n=scalar(item(m,"one_percent_low_count"));if(!n||*n<100||item(m,"one_percent_low_small_sample")!=false)v.add(1,"1% Low有效闭合间隔少于100个或小样本证据未知");}
  if(stat=="stutter_time_ratio")for(auto m:{x,y}){auto coverage=scalar(item(m,"stutter_coverage"));if(!coverage||*coverage<99)v.add(1,"卡顿时长可判定覆盖不足99%或未知");}
  if(stat=="fps_med_range"||stat=="fps_below_threshold_ratio"||stat=="stutter_time_ratio")unit="%";else if(stat=="one_percent_low_fps"||stat=="fps_stddev"||stat=="fps_median"||stat=="fps_interquartile_range")unit="FPS";else if(stat=="stddev_ms")unit="ms";else if(stat=="fps_variance")unit="FPS²";else if(stat=="variance_ms2")unit="ms²";else if(stat=="fps_drop_per_hour"||stat=="delta_event_rate_per_hour")unit="次/小时";else if(stat=="small_jank_count"||stat=="delta_event_count")unit="次";
  if(d.frame)compare_fact(v,metric_fact(ar,x,id,"frame_population"),metric_fact(br,y,id,"frame_population"),2,"来源帧群体");
  if(d.sensor)compare_fact(v,metric_fact(ar,x,id,"sensor_identity"),metric_fact(br,y,id,"sensor_identity"),2,"传感器身份");
  auto source_a=metric_fact(ar,x,id,"source"),source_b=metric_fact(br,y,id,"source"),algorithm_a=metric_fact(ar,x,id,"algorithm_version"),algorithm_b=metric_fact(br,y,id,"algorithm_version");
  bool source_equal=known(source_a)&&known(source_b)&&source_a==source_b;
  bool verified_recompute=matching_proof(x,y,"source_equivalence")&&yes(x,"recomputed_from_raw")&&yes(y,"recomputed_from_raw")&&known(algorithm_a)&&algorithm_a==algorithm_b;
  if(!source_equal&&!verified_recompute)v.add(1,"来源实现不同或未知，缺少原始数据重算与语义等价证据");
  if(!known(algorithm_a)||!known(algorithm_b)||algorithm_a!=algorithm_b)v.add(1,"算法版本不同或未知");
  if(d.frame&&(item(ar,"frame_time_contract")!=item(br,"frame_time_contract")||item(ar,"tool_jank_epoch_policy")!=item(br,"tool_jank_epoch_policy")))v.add(2,"帧时间或连续性算法版本不同，须使用同版本独立重分析后比较");
  for(auto field:{"device_identity","system_build","gpu_driver","render_api"})compare_fact(v,condition(ar,field),condition(br,field),1,field);
  if(d.render_affected)for(auto field:{"quality","resolution","target_fps","update_expectation"})compare_fact(v,condition(ar,field),condition(br,field),1,field);
  if(d.semantics.empty())v.add(1,"指标影响关系尚未列入版本化字典");
  auto scene_a=condition(ar,"scene_id"),scene_b=condition(br,"scene_id");bool mapped=matching_proof(ar,br,"scene_equivalence");if(!mapped)compare_fact(v,scene_a,scene_b,1,"场景身份");
  for(auto field:{"operation_path","foreground","network","charging"})compare_fact(v,condition(ar,field),condition(br,field),1,field);
  if(!known(condition(ar,"app_version"))||!known(condition(br,"app_version")))v.add(1,"App版本证据缺失");
  compare_fact(v,metric_fact(ar,x,id,"sampling_period_ns"),metric_fact(br,y,id,"sampling_period_ns"),1,"实际采样周期");
  if(item(ar,"attachment_config")!=item(br,"attachment_config"))v.add(1,"截图或日志采集配置不同，未证明附加扰动等价");
  auto collectors_a=item(ar,"collector_overhead_profile"),collectors_b=item(br,"collector_overhead_profile");
  if(selected_a!=selected_b&&!matching_proof(ar,br,"collector_equivalence"))v.add(1,"额外采集器配置不同，未证明扰动等价");
  else if(!known(collectors_a)||!known(collectors_b)||collectors_a!=collectors_b)v.add(1,"采集器开销配置不同或未知");
  if(power_metric(id)){
   if(item(x,"methods")!=item(y,"methods")||item(x,"sources")!=item(y,"sources"))v.add(1,"电池来源或累计方法不同，仅供观察");
   if(item(x,"supply_excluded_time_ns")!="0"||item(y,"supply_excluded_time_ns")!="0")v.add(1,"含外部供电区间，仅比较已确认放电的有效时间");
  }
  quality(v,x,"A",d.frame);quality(v,y,"B",d.frame);
  if(stat=="p95_ms"||stat=="p99_ms"){auto na=scalar(item(x,"count")),nb=scalar(item(y,"count"));if(!na||!nb||*na<100||*nb<100)v.add(1,"分位数小样本：任一侧有效间隔少于100个或未知");}
  if(tool_jank_metric(id)){
   for(auto metric:{x,y}){auto coverage=scalar(item(metric,"evaluation_coverage"));if(!coverage||*coverage<99)v.add(1,"算法可判定覆盖不足99%或未知");auto n=scalar(item(metric,"eligible_interval_count"));if(!n||*n<100)v.add(1,"工具 Jank 小样本：可判定间隔少于100个或未知");}
   auto definitions_a=item(item(ar,"metric_definitions"),id),definitions_b=item(item(br,"metric_definitions"),id);if(!definitions_a.is_object()||definitions_a!=definitions_b)v.add(2,"工具 Jank 算法与阈值定义不同或缺失");
  }
  if(id=="system_jank"){auto ca=scalar(item(x,"classification_coverage")),cb=scalar(item(y,"classification_coverage"));if(!ca||!cb||*ca<99||*cb<99)v.add(1,"系统Jank分类覆盖不足99%或未知");}
  auto da=duration(a),db=duration(b);bool same_duration=da&&db&&*da>0&&*db>0&&std::abs(*da-*db)<1e-6;bool totals_only=(stat=="total"||stat=="observed_total"||stat=="small_jank_count"||stat=="delta_event_count")&&!same_duration;
  if(totals_only)v.add(1,"区间长度不同或未知，总量只并排列出，不计算差异或优劣");
  if((stat=="max"||stat=="min")&&!same_duration)v.add(1,"不同区间长度的极值受观察机会影响");
  if(stat=="per_10min"&&!tool_jank_metric(id)&&(!effective_seconds(x)||!effective_seconds(y)))v.add(2,"没有有效适用秒数，不能计算每10分钟率");
  json delta=nullptr,relative=nullptr;if(v.severity<2&&av&&bv&&!totals_only){auto change=*bv-*av;if(std::isfinite(change)){delta=change;if(d.ratio&&unit!="°C"&&unit!="℃"&&*av>0){auto ratio=change/ *av*100.0;if(std::isfinite(ratio))relative=ratio;}}else v.add(2,"差值超出有限数值范围，仅并列原始值");}
  if(stat=="per_10min"||stat=="event_rate_per_10min")unit="次/10min";else if(stat=="total"&&!power_metric(id))unit="次";else if(stat=="mean_power_mw")unit="mW";else if(stat=="mean_current_ma")unit="mA";else if(stat.ends_with("ratio"))unit="%";
  std::ostringstream reason;for(size_t i=0;i<v.reasons.size();i++){if(i)reason<<"；";reason<<v.reasons[i];}
  json verdict=nullptr;const auto& threshold=item(item(options,"thresholds"),id);
  if(v.severity==0&&!threshold.is_null()&&!delta.is_null()){
   auto kind=threshold.value("kind",std::string("")),direction=threshold.value("direction",std::string(""));auto maximum=scalar(item(threshold,"max_regression"));
   if(!maximum||*maximum<0||(kind!="absolute"&&kind!="relative")||(direction!="lower_is_better"&&direction!="higher_is_better"))throw Error("comparison_threshold","比较门限必须明确绝对/相对变化、方向和非负最大回退值");
   auto change=scalar(kind=="relative"?relative:delta);if(change){auto regression=direction=="higher_is_better"?-*change:*change;verdict={{"status",regression>*maximum?"failed":"passed"},{"configured_threshold",threshold},{"regression",regression}};}
  }
  rows.push_back({{"metric_id",id},{"name",id},{"statistic",stat},{"unit",unit},{"a",av?json(*av):json(nullptr)},{"b",bv?json(*bv):json(nullptr)},{"delta",delta},{"relative_delta",relative},{"unit_conversion",conversion},{"level",v.severity==2?"incompatible":v.severity==1?"observation":"comparable"},{"reason",reason.str()},{"reasons",v.reasons},{"threshold_result",verdict},{"a_duration_ms",da?json(*da):json(nullptr)},{"b_duration_ms",db?json(*db):json(nullptr)},{"a_total",item(x,count_key(id))},{"b_total",item(y,count_key(id))},{"a_quality",item(x,"quality")},{"b_quality",item(y,"quality")}});
 }
 return {{"a",ar},{"b",br},{"metrics",rows},{"single_sided_metrics",single},{"a_interval",interval(a)},{"b_interval",interval(b)},{"dictionary_version","comparison-v1.2.1"},{"statistical_significance",nullptr},{"attribution",nullptr},{"notice","单次A/B只展示差值及已配置门限；不代表统计显著或自动归因"}};
}
}
