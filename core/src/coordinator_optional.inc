// Called within sample(), after the standard resource values are prepared.
auto valid_field=[&](const std::string&tag){return fields.contains(tag)&&fields[tag].value("status",1)==0&&fields[tag].value("clock_valid",true);};
auto detail_value=[&](const std::string&id,const std::string&label,json value,const std::string&unit,const std::string&tag,const std::string&reason=""){
 json detail={{"id",id},{"label",label},{"value",value},{"unit",unit},{"health",value.is_null()?"unknown":"valid"},{"reason",reason}};stamp(detail,tag);return detail;
};
auto group=[&](const std::string&id,json details,bool valid,uint64_t ttl){
 if(!selected_.contains(id))return;
 // Missing components close cached observations, including disappearing interfaces.
 if(metrics_.contains(id)&&metrics_[id].contains("details"))for(const auto&old:metrics_[id]["details"]){
  auto key=old.value("id","");if(key.empty())continue;bool found=false;for(const auto&d:details)found|=d.value("id","")==key;
  if(!found){auto d=old;d["value"]=nullptr;d["health"]="unknown";d["reason"]="当前批次未取得此分项";stamp(d,source_tag(id));details.push_back(std::move(d));}
 }
 values[id]={{"value",nullptr},{"details",std::move(details)},{"unit",""},{"health",valid?"valid":"failed"},
  {"reason",valid?"分项指标见明细":"当前读数不可用"},{"source","android_helper_v2"},{"device_timestamp_ns",raw["boot_ns"]}};
 if(valid){observed=true;if(observed_metric.empty())observed_metric=id;last_valid_until_=std::max(last_valid_until_,now+ttl);}
};
if(selected_.contains("battery")&&(fields.contains("6")||fields.contains("7")||fields.contains("8"))){
 json details=json::array();
 details.push_back(detail_value("battery.level","电量",valid_field("6")?json(number(fields["6"],"value")):json(nullptr),"%","6"));
 details.push_back(detail_value("battery.temperature","电池温度",valid_field("7")?json(std::stoll(fields["7"]["value"].get<std::string>())/10.0):json(nullptr),"°C","7"));
 details.push_back(detail_value("battery.status","充电状态",valid_field("8")?fields["8"]["value"]:json(nullptr),"","8"));
 group("battery",details,valid_field("6")||valid_field("7")||valid_field("8"),15000000000ULL);
}
if(selected_.contains("cpu_frequency")&&fields.contains("9")){
 json details=json::array();bool valid=false;
 if(valid_field("9"))for(auto&core:fields["9"]["cores"]){
  bool good=frequency_core_valid(core);valid|=good;auto core_id=std::to_string(core["cpu"].get<uint32_t>());
  auto d=detail_value("cpu_frequency.cpu"+core_id,"CPU "+core_id,good?json(number(core,"khz")/1000.0):json(nullptr),"MHz","9");d["online"]=core["online"];d["status"]=core["status"];
  if(core["online"]==0){d["health"]="not_applicable";d["reason"]="核心已离线";}details.push_back(std::move(d));
 }
 group("cpu_frequency",details,valid,3000000000ULL);
}
if(selected_.contains("system_network")&&fields.contains("10")){
 json details=json::array();bool valid=valid_field("10");auto ns=number(fields["10"],"mono_ns",number(raw,"mono_ns")),boot=number(fields["10"],"boot_ns",number(raw,"boot_ns"));
 bool differential=!previous_network_.is_null()&&awake_interval(previous_network_boot_ns_,previous_network_ns_,boot,ns);bool has_rate=false;
 auto lower=number(fields["10"],"source_host_lower_ns",number(raw,"source_host_lower_ns",now));
 auto network_start=!previous_network_.is_null()?number(session_,"last_network_source_upper_ns",lower):lower;
 auto previous_lower=number(session_,"last_network_source_lower_ns",network_start);
 auto upper=number(fields["10"],"source_host_upper_ns",number(raw,"source_host_upper_ns",lower));
 auto aggregation_begin=previous_lower+(network_start-std::min(previous_lower,network_start))/2;
 auto aggregation_end=lower+(upper-lower)/2;
 if(valid)for(auto&iface:fields["10"]["interfaces"]){
  auto name=iface["name"].get<std::string>();std::optional<double>rx,tx;
  if(differential)for(auto&old:previous_network_)if(old["name"]==name){double dt=(ns-previous_network_ns_)/1e9;if(number(iface,"rx_bytes")>=number(old,"rx_bytes"))rx=(number(iface,"rx_bytes")-number(old,"rx_bytes"))/dt;if(number(iface,"tx_bytes")>=number(old,"tx_bytes"))tx=(number(iface,"tx_bytes")-number(old,"tx_bytes"))/dt;}
  has_rate=has_rate||rx.has_value()||tx.has_value();
  for(auto [direction,label,rate]:std::vector<std::tuple<std::string,std::string,std::optional<double>>>{{"rx"," 接收",rx},{"tx"," 发送",tx}}){
   auto d=detail_value("system_network."+name+"."+direction,name+label,rate?json(*rate):json(nullptr),"B/s","10",rate?"":"等待连续读数；休眠或计数器重置后重建基线");
   d["counter_bytes"]=iface[direction+"_bytes"];d["interface_class"]=iface["class"];d["interval_start_host_ns"]=dec(network_start);d["interval_end_host_ns"]=dec(lower);d["aggregation_start_host_ns"]=dec(aggregation_begin);d["aggregation_end_host_ns"]=dec(aggregation_end);d["range_estimation"]="interval_average_time_overlap";details.push_back(std::move(d));
  }
 }
 if(valid){previous_network_=fields["10"]["interfaces"];previous_network_ns_=ns;previous_network_boot_ns_=boot;session_["last_network_source_upper_ns"]=fields["10"].value("source_host_upper_ns",raw.value("source_host_upper_ns",dec(now)));}else{previous_network_=nullptr;previous_network_ns_=0;}
 group("system_network",details,valid&&has_rate,3000000000ULL);
 if(valid&&!has_rate){values["system_network"]["health"]="waiting";values["system_network"]["reason"]="等待连续清醒区间的第二次网络读数；休眠或计数器重置后重建基线";}
 values["system_network"]["interval_start_host_ns"]=dec(network_start);values["system_network"]["interval_end_host_ns"]=dec(lower);
 if(valid)session_["last_network_source_lower_ns"]=dec(lower);
}
if(selected_.contains("app_pss")&&fields.contains("11")){
 std::optional<double>pss;if(valid_field("11"))pss=number(fields["11"],"value")/1048576.0;
 auto source=fields.contains("13")&&fields["13"].value("status",1)==0&&number(fields["13"],"value")==1?"dumpsys_meminfo_pss_v1":"proc_smaps_rollup_v1";
 add("app_pss",pss,"MiB","无法读取主进程PSS",source);if(pss)last_valid_until_=std::max<uint64_t>(last_valid_until_,now+15000000000ULL);
}
#include "coordinator_power.inc"
