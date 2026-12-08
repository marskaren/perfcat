void Coordinator::sample(json raw,uint64_t received) {
 if((stop_barrier_&&!draining_)||rebinding_||(lifecycle_!="starting"&&lifecycle_!="recording"&&!draining_)||helper_hello_.is_null())return;
 auto now=received;
 check_deadlines(host_now_ns());if(stop_barrier_&&!draining_)return;
 // Admit late-arriving metrics within an already-promoted helper group BEFORE selected_ filtering.
 admit_pending_resource_metrics(raw,now);if(stop_barrier_&&!draining_)return;
 const auto& fields=raw.at("fields");
 if(raw.value("clock_discontinuity",false)){previous_.reset();previous_network_=nullptr;previous_network_ns_=0;if(power_live_)power_live_->reset();}
 auto source_tag=[&](const std::string&id){return id=="app_cpu"||id=="app_cpu_normalized"?"1":id=="system_cpu"?"2":id=="app_rss"?"3":id=="battery"?battery_context_tag(fields):power_metric(id)?"14":id=="thermal"?"15":id=="cpu_frequency"?"9":id=="system_network"?"10":id=="app_pss"?"11":"";};
 auto stamp=[&](json&value,const std::string&tag){const auto&f=fields.contains(tag)?fields[tag]:raw;value["observation_host_lower_ns"]=f.value("source_host_lower_ns",raw.value("source_host_lower_ns",dec(now)));value["observation_host_upper_ns"]=f.value("source_host_upper_ns",raw.value("source_host_upper_ns",dec(now)));value["device_timestamp_ns"]=f.value("boot_ns",raw["boot_ns"]);};
 json facts={{"device_valid",true},{"transport","connected"},{"source","helper_identity"}};
 if(fields.contains("5")){
   auto status=fields["5"].value("status",1);facts["process_alive"]=!fields["5"].value("clock_valid",true)?json(nullptr):status==0?json(number(fields["5"],"value")==number(target_,"process_start_ticks")):(status==2||status==4)?json(false):json(nullptr);
  }else for(auto tag:{"1","3","11"})if(fields.contains(tag)&&fields[tag].value("status",1)==0&&fields[tag].value("clock_valid",true))facts["process_alive"]=true;
   auto fact_at=std::min(now,number(raw,"source_host_upper_ns",now));facts=condition_evidence(std::move(facts),target_,fact_at);observe_target(facts,fact_at,false);raw["condition_evidence"]=facts;
 // A battery/network-only batch does not observe process identity. Omit that
 // fact instead of replacing independently verified process state with null.
 const bool cpu_report=fields.contains("1")||fields.contains("2")||fields.contains("4");
 auto reading=cpu_reading(raw,helper_hello_);
 CpuResult cpu;
 uint64_t interval_start=cpu_report&&previous_?number(session_,"last_cpu_source_upper_ns",now):number(raw,"source_host_lower_ns",now),total_delta=0;
 uint64_t awake_delta=0;
 if(cpu_report&&previous_){
  cpu=cpu_delta(*previous_,reading);
  if(cpu.hotplug_reset){session_["hotplug_resets"]=number(session_,"hotplug_resets")+1;raw["hotplug_resets"]=session_["hotplug_resets"];}
   if(cpu.system)for(size_t i=0;i<8;i++)total_delta+=reading.total[i]-previous_->total[i];
   if(cpu.app)awake_delta=reading.mono_ns-previous_->mono_ns;
 }else cpu.reason="等待第二次累计读数建立CPU基线";
 if(cpu_report)previous_=reading;
 raw["clock_ticks"]=helper_hello_["clock_ticks"];
 json values=json::object();
 bool observed=false;std::string observed_metric;
 auto add=[&](const std::string&id,std::optional<double>value,const std::string&unit,const std::string&reason,const std::string&source,double weight=0){
  if(!selected_.contains(id))return;
  values[id]={{"value",value?json(*value):json(nullptr)},{"unit",unit},{"health",value?"valid":"waiting"},
   {"reason",value?"":reason},{"source",source},{"device_timestamp_ns",raw["boot_ns"]}};
  if(weight>0)values[id]["aggregation_weight"]=weight;
  if(value){observed=true;if(observed_metric.empty())observed_metric=id;}
 };
 if(cpu_report){
  add("app_cpu",cpu.app,"%",cpu.reason,"proc_ticks_v1",static_cast<double>(awake_delta));
  add("app_cpu_normalized",cpu.normalized,"%",cpu.reason,"proc_ticks_v1",static_cast<double>(total_delta));
  add("system_cpu",cpu.system,"%",cpu.reason,"proc_ticks_v1",static_cast<double>(total_delta));
  for(auto id:{"app_cpu","app_cpu_normalized","system_cpu"})if(values.contains(id)){values[id]["interval_start_host_ns"]=dec(interval_start);values[id]["interval_end_host_ns"]=raw.value("source_host_lower_ns",dec(now));}
 }
 std::optional<double>rss;
 if(fields.contains("3")&&fields["3"].value("status",1)==0&&fields["3"].value("clock_valid",true))rss=number(fields["3"],"value")/1048576.0;
 if(fields.contains("3"))add("app_rss",rss,"MiB","无法读取主进程RSS","proc_status_rss_v1");
#include "coordinator_optional.inc"
 for(auto [id,tag]:std::vector<std::pair<std::string,std::string>>{{"app_cpu","1"},{"app_cpu_normalized","1"},{"app_rss","3"},{"app_pss","11"}})if(values.contains(id)&&!values[id]["value"].is_number()){
  auto status=fields.contains(tag)?fields[tag].value("status",1):1;
  if(raw["condition_evidence"].value("process_alive",json(nullptr))==false){values[id]["health"]="not_applicable";values[id]["reason"]="已核验的主进程实例不存在，等待同版本应用恢复";}
  else if(status!=0){values[id]["health"]=status==1?"permission_denied":status==2?"unknown":"failed";values[id]["reason"]=status==1?"读取权限不足":status==2?"来源文件缺失，进程状态待核验":"来源读取或身份校验失败";}
 }
 for(auto it=values.begin();it!=values.end();++it){
  auto&id=it.key();auto&v=it.value();stamp(v,source_tag(id));
  if(id=="app_cpu"||id=="app_cpu_normalized"||id=="system_cpu"){
   auto&last=session_["last_metric_source_upper_ns"];if(!last.is_object())last=json::object();
   auto&low=session_["last_metric_source_lower_ns"];if(!low.is_object())low=json::object();
   auto previous_lower=number(low,id.c_str(),number(v,"observation_host_lower_ns")),previous_upper=number(last,id.c_str(),previous_lower);
   if(previous_upper<previous_lower)previous_lower=previous_upper;
   auto current_lower=number(v,"observation_host_lower_ns"),current_upper=number(v,"observation_host_upper_ns");
   v["aggregation_start_host_ns"]=dec(previous_lower+(previous_upper-previous_lower)/2);v["aggregation_end_host_ns"]=dec(current_lower+(current_upper-current_lower)/2);
   v["range_estimation"]="interval_average_time_overlap";low[id]=v["observation_host_lower_ns"];
   v["interval_start_host_ns"]=last.value(id,v["observation_host_lower_ns"]);v["interval_end_host_ns"]=v["observation_host_lower_ns"];last[id]=v["observation_host_upper_ns"];
  }
 }
 const bool recovered=health_.observe(values,now,number(raw,"wire_sequence"),generation_,host_now_ns(),waiting_since_);
 for(auto&value:values)if(value.contains("details"))for(auto&detail:value["details"]){
  for(auto key:{"sampling_period_ns","fresh_observation","health_valid_until_host_ns"})if(value.contains(key))detail[key]=value[key];
   if(value.value("health","")!="valid"&&detail.value("health","")!="not_applicable"){detail["health"]=value["health"];detail["value"]=nullptr;detail["reason"]=value.value("reason","");}
 }
 observed=false;for(auto it=values.begin();it!=values.end();++it)if(it.value().value("health","")=="valid")observed=true;
 if(lifecycle_=="starting")for(auto it=values.begin();it!=values.end();++it){
  if(it.value().value("baseline_ready",false)&&it.value().value("fresh_observation",false))ready_metrics_.insert(it.key());
  else if(it.value().value("health","")!="valid"&&it.value().value("health","")!="not_applicable")ready_metrics_.erase(it.key());
 }
 auto source_lower=number(raw,"source_host_lower_ns",now),source_upper=number(raw,"source_host_upper_ns",now);
 const bool pre_barrier=first_committed_&&start_actual_&&source_upper<start_actual_;
 raw["capture_phase"]=stop_barrier_?"stop_drain":(first_committed_&&!pre_barrier)?"measurement":"preparation";
 if(stop_barrier_)raw["stop_cutoff_host_ns"]=dec(stop_at_);
 json row={{"sequence",dec(++sequence_)},{"device_timestamp_ns",raw["boot_ns"]},{"host_timestamp_ns",dec(source_lower+(source_upper-source_lower)/2)},{"host_received_ns",dec(now)},
   {"interval_start_host_ns",dec(interval_start)},{"interval_end_host_ns",dec(source_lower)},{"metrics",values},{"raw",raw},{"source","android_helper_v2"}};
 session_["sample_count"]=sequence_;session_["last_sample_host_ns"]=dec(now);session_["last_sample_source_upper_ns"]=dec(source_upper);if(cpu_report)session_["last_cpu_source_upper_ns"]=dec(source_upper);if(!first_committed_||raw.value("capture_phase","")!="preparation")for(auto it=values.begin();it!=values.end();++it)metrics_[it.key()]=it.value();
 const auto committed_lifecycle=lifecycle_;session_["integrity"]=integrity_;
 try{storage_.append(row,nullptr,&session_);}catch(const std::exception&e){storage_failed(e,now);return;}
 refresh_capabilities_from_batch(values,now,false);
 if(observed||(lifecycle_=="starting"&&startup_ready())){
  for(auto it=values.begin();it!=values.end();++it)if(it.value().value("health","")=="valid")ready_metrics_.insert(it.key());
  last_observation_=now;last_valid_until_=health_.boundary();
  begin_measurement(now);
  if(waiting_since_&&recovered){waiting_since_=0;recovery_first_=0;notice("observations_recovered","同一指标连续两个实际周期的新观测已确认恢复");}
 }else if(waiting_since_&&!values.empty())recovery_first_=0;
 bool qualified_source=observed;
 // External supply makes cumulative consumption inapplicable, while a valid
 // underlying battery observation can still prove that this source recovered.
 if(raw.contains("power_observation")){
  const auto&p=raw["power_observation"];
  if(p.value("clock_valid",false)&&p.value("plugged",json(nullptr))==true)for(auto id:{"battery_charge","battery_energy"})if(values.contains(id)&&values[id].value("health","")=="not_applicable"&&values[id].value("fresh_observation",false)){
   qualified_source|=power_source_available(p,id);
  }
 }
 if(qualified_source)source_recovered(raw.value("_source",std::string("helper")),now);
 session_["integrity"]=integrity_;if(committed_lifecycle!=lifecycle_&&!persist_session(now))return;emit();
}
