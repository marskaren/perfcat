// Shares the raw observation and Core accumulator with history/HTML/Excel.
const std::string context_tag=battery_context_tag(fields);
json shared_context;
if(fields.contains("14")){
 const auto&f=fields.at("14");auto p=normalize_power(valid_field("14")?f.value("observation",json::object()):json::object(),session_.value("sample_period_ms",1000));
 auto lower=number(f,"source_host_lower_ns",number(raw,"source_host_lower_ns",now)),upper=number(f,"source_host_upper_ns",number(raw,"source_host_upper_ns",now));
 p["host_ns"]=dec(lower+(upper-lower)/2);p["mono_ns"]=f.value("mono_ns",raw.value("mono_ns","0"));p["boot_ns"]=f.value("boot_ns",raw.value("boot_ns","0"));p["clock_valid"]=valid_field("14")&&!raw.value("clock_discontinuity",false);
 p["epoch"]=target_.value("boot_id","")+"/"+dec(generation_)+"/"+raw.value("clock_segment",std::string("0"))+"/"+p.value("epoch","");
 if(std::any_of(selected_.begin(),selected_.end(),power_metric)){
  if(!power_live_)power_live_.emplace(first_committed_?start_actual_:UINT64_MAX,UINT64_MAX);
  power_live_->observe(p);raw["power_observation"]=p;
 }
 if(context_tag=="14")shared_context=p;
 for(auto [id,key,unit]:std::vector<std::tuple<std::string,std::string,std::string>>{{"battery_current","current_ma","mA"},{"battery_voltage","voltage_v","V"},{"battery_power","power_mw","mW"}}){
  std::optional<double> v;if(p[key].is_number()&&p["clock_valid"]==true)v=p[key].get<double>();add(id,v,unit,p.value("reason","来源不可用"),p["sources"].value(key,"battery_device_v1"));
  if(values.contains(id)){values[id]["scope"]="whole_device_battery";values[id]["plugged"]=p["plugged"];if(id!="battery_voltage"&&p.value("current_unit_suspect",false))values[id]["current_unit_suspect"]=true;}
 }
 auto cumulative=power_live_?power_live_->finish(start_actual_,number(p,"host_ns"),selected_):json::object();
 for(auto id:{"battery_charge","battery_energy"})if(selected_.contains(id)){
  bool available=p["clock_valid"]==true&&power_source_available(p,id);
  auto unit=std::string(id)=="battery_charge"?"mAh":"mWh";
  std::optional<double> total;
  if(cumulative.contains(id)&&cumulative[id]["observed_total"].is_number())total=cumulative[id]["observed_total"].get<double>();
  add(id,total,unit,"等待无外部供电的连续区间","battery_energy_v1");
  if(lifecycle_=="starting"&&available){values[id]["baseline_ready"]=true;}
  if(cumulative.contains(id)){auto health=values[id]["health"];values[id].update(cumulative[id]);values[id]["health"]=health;values[id]["value"]=cumulative[id]["observed_total"];}
  values[id]["scope"]="whole_device_battery";values[id]["display_basis"]="有效区间累计";
  if(p["plugged"]==true){values[id]["value"]=nullptr;values[id]["health"]="not_applicable";values[id]["reason"]="当前有外部供电，暂停累计耗电";if(lifecycle_=="starting"&&available)ready_metrics_.insert(id);}
  else if(first_committed_&&values[id]["value"].is_null()){values[id]["health"]="waiting";values[id]["reason"]="等待无外部供电的连续区间";}
 }
}
if(selected_.contains("battery")&&context_tag!="6"){
  auto p=context_tag=="14"?std::move(shared_context):normalize_power(valid_field(context_tag)?fields.at(context_tag).value("observation",json::object()):json::object());
  json details=json::array();
  for(auto[key,id,label,unit]:std::vector<std::tuple<std::string,std::string,std::string,std::string>>{{"level","battery.level","电量","%"},{"temperature_c","battery.temperature","电池温度","°C"},{"status","battery.status","充电状态",""}}){auto d=detail_value(id,label,p[key],unit,context_tag);d["source"]=p["sources"].value(key,"battery_service_v1");details.push_back(d);}
  details.push_back(detail_value("battery.plugged","外部供电",p["plugged"].is_boolean()?json(p["plugged"].get<bool>()?"有":"无"):json(nullptr),"",context_tag));
  bool valid=valid_field(context_tag)&&(p["level"].is_number()||p["temperature_c"].is_number());group("battery",details,valid,15000000000ULL);
 }
if(selected_.contains("thermal")&&fields.contains("15")){
 auto details=normalize_thermal(valid_field("15")?fields.at("15").value("observation",json::object()):json::object());bool valid=!details.empty();
 for(auto&d:details)stamp(d,"15");group("thermal",details,valid,15000000000ULL);
}
