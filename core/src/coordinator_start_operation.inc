namespace {
std::string source_group(const std::string&id){
 if(frame_metric(id))return "frame";
 if(id=="battery"||power_metric(id))return "battery";
 if(id=="app_pss")return "pss";
 if(id=="thermal")return "thermal";
 return "helper";
}
json capability_identity(const json&target,const std::string&metric){
 json result=json::object();
 for(auto key:{"hardware_serial","boot_id","package","version_code","pid","process_start_ticks","uid","helper_sha256"})if(target.contains(key))result[key]=target[key];
 if(frame_metric(metric)&&target.contains("build_fingerprint"))result["build_fingerprint"]=target["build_fingerprint"];
 if(frame_metric(metric)&&target.contains("frame_selection"))result["frame_selection"]=target["frame_selection"];
 return result;
}
json capability_cache_evidence(const json*cap,const json&identity,uint64_t now){
 if(!cap)return {{"hit",false},{"reason","missing_capability"}};
 const auto state=cap->value("state","unknown");
 if(state!="supported")return {{"hit",false},{"reason","state_not_supported"},{"state",state}};
 const auto previous=cap->value("identity",json(nullptr));
 if(previous!=identity){
  json changed=json::array();std::set<std::string>keys;
  for(auto it=identity.begin();it!=identity.end();++it)keys.insert(it.key());
  if(previous.is_object())for(auto it=previous.begin();it!=previous.end();++it)keys.insert(it.key());
  for(const auto&key:keys)if(!previous.is_object()||!previous.contains(key)||!identity.contains(key)||previous[key]!=identity[key])changed.push_back(key);
  return {{"hit",false},{"reason",previous.is_object()?"identity_changed":"identity_missing"},{"changed_fields",changed}};
 }
 const auto checked=number(*cap,"checked_host_ns");
 if(!checked||checked>now)return {{"hit",false},{"reason","evidence_time_invalid"}};
 if(now-checked>=60000000000ULL)return {{"hit",false},{"reason","expired"}};
 return {{"hit",true},{"reason","fresh_supported"}};
}
bool global_source_failure(const std::string&code){return code=="helper_version"||code=="helper_protocol"||code=="component_mismatch"||code=="helper_hash"||code=="target_changed";}
}
bool Coordinator::operation_active()const{
 auto status=start_operation_.is_object()?start_operation_.value("status",""):"";
 return status=="accepted"||status=="preparing"||status=="cancelling";
}
json Coordinator::operation_snapshot(uint64_t now)const{
 if(start_operation_.is_null())return nullptr;auto result=start_operation_;
 auto end=number(result,"completed_host_ns",now),begin=number(result,"accepted_host_ns",end);
 result["elapsed_ms"]=(end>=begin?end-begin:0)/1000000ULL;
 if(start_task_)result["costs"]=start_task_->costs->snapshot();
 result["ready_metrics"]=json::array();result["pending_metrics"]=json::array();
 for(auto&id:result.value("requested_metrics",json::array())){
  bool ready=session_.is_object()&&session_.value("start_operation_id","")==result.value("start_operation_id","")&&startup_metric_ready(id);
  result[ready?"ready_metrics":"pending_metrics"].push_back(id);
 }
 return result;
}
void Coordinator::start(const json&c){
 auto op=c.at("start_operation_id").get<std::string>();
 if(start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op){response(c,operation_snapshot(host_now_ns()));return;}
 if(auto prior=storage_.operation(instance_,op)){response(c,*prior);return;}
 require_revision(c);
 if(active(lifecycle_)||operation_active()||!resources_.empty()||frames_||start_target_pending_||!preparing_sources_.empty()||target_.is_null()||!wireless_jobs_.empty())throw Error("busy","当前准备或采集任务尚未结束");
 if(recovery_pending_)throw Error("recovery_required","请先处理待恢复记录");
 if(maintenance_blocking())throw Error("maintenance_busy","请等待当前维护完成");
 const auto&p=c.at("payload");
 if(!p.contains("selected_metrics")||!p["selected_metrics"].is_array())throw Error("no_metrics","请选择采集指标");
 std::set<std::string>requested;
 for(auto&id:p["selected_metrics"]){auto name=id.get<std::string>();if(std::none_of(capabilities_.begin(),capabilities_.end(),[&](const json&v){return v.at("id")==name;}))throw Error("unknown_metric","未知采集指标: "+name);requested.insert(name);}
 if(requested.empty())throw Error("no_metrics","请选择至少一项采集指标");
 auto mode=p.value("startup_mode",std::string("available"));if(mode!="available"&&mode!="strict")throw Error("invalid_startup_mode","启动模式无效");
 validate_capture_conditions(p);
 attachment_config(p);validate_statistics_thresholds(p.value("statistics_thresholds",json::object()));
 if(requested.contains("slow_frames")&&(mode=="strict"||requested.size()==1)&&(p.value("target_fps",json(nullptr)).is_null()||p.value("update_expectation","unknown")=="on_demand"))
  throw Error("slow_not_applicable","采集工具慢帧需要目标帧率，且画面更新预期不能为按需更新");
 auto now=host_now_ns();start_command_=c;start_task_=std::make_shared<CollectionTask>();start_task_->source="start";start_task_->deadline_ns=now+15000000000ULL;
 start_operation_={{"start_operation_id",op},{"target_generation",dec(generation_)},{"status","accepted"},{"phase","target_check"},{"accepted_host_ns",dec(now)},{"deadline_host_ns",dec(now+15000000000ULL)},{"session_id",nullptr},{"requested_metrics",requested},{"startup_mode",mode},{"sources",json::object()},{"cancelled",false}};
 try{storage_.save_operation(instance_,op,start_operation_);}catch(...){start_operation_=nullptr;start_task_.reset();throw;}start_task_->costs->event("start","accepted","accepted",now);revision_++;
 cancel_final_summary();
 // An explicit all-capability check can be interrupted before the new scoped
 // preparation starts. Never launch duplicate probes against the same target.
 if(probe_command_){if(probe_task_)probe_task_->cancelled=true;if(probe_)probe_->stop();start_operation_["phase"]="waiting_previous_check";}
 response(c,operation_snapshot(now));emit();prepare_start_tick(now);
}
void Coordinator::fail_start(const std::string&status,const std::string&reason,uint64_t now){
 if(!operation_active())return;
 if(start_task_)start_task_->cancelled=true;
 for(auto&[name,source]:preparing_sources_){if(source.task)source.task->cancelled=true;if(source.probe)source.probe->stop();}
 // A terminal operation owns no continuing capability check. Keep completed
 // evidence, but release only its unfinished metrics for a later retry.
 for(auto&source:start_operation_["sources"])if(source.value("state","")=="checking"){
  source["state"]=status=="cancelled"?"unknown":"transient_error";source["reason"]=reason;
  for(auto&id:source.at("metrics"))for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
   cap["state"]=source["state"];cap["available"]=false;cap["reason"]=reason;cap.erase("checked_host_ns");cap.erase("identity");
  }
 }
 start_operation_["status"]=status;start_operation_["reason"]=reason;start_operation_["completed_host_ns"]=dec(now);start_operation_["cancelled"]=status=="cancelled";
 if(start_task_)start_task_->costs->event("start",status,"terminal",now);
 persist_operation();
 if(session_.is_object()&&session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&active(lifecycle_))stop(status=="cancelled"?"user_cancel_start":status=="timed_out"?"startup_timeout":"startup_failed",now);
 notice(status=="cancelled"?"start_cancelled":"startup_failed",reason);revision_++;emit();
}
void Coordinator::prepare_start_tick(uint64_t now){
 if(operation_active()&&now>=number(start_operation_,"deadline_host_ns")){fail_start("timed_out","准备超过15秒，已停止本次启动",now);return;}
 if(!operation_active())return;
 if(start_operation_.value("phase","")!="target_check"&&start_operation_.value("phase","")!="waiting_previous_check")return;
 if(start_target_pending_||probe_command_||pending_.size()>=4)return;
 start_operation_["phase"]="target_check";start_operation_["status"]="preparing";
 auto previous=target_;auto task=start_task_;auto helper=helper_path_;
 task->costs->event("target","identity","begin");
 async(start_command_,"start_target",[adb=adb_.scoped(task),previous,helper]{auto result=adb.recheck_target(previous);adb.check();result["helper_sha256"]=adb.component_hash(helper);adb.stage("identity","ready");return result;});start_target_pending_=true;
}
void Coordinator::prepare_start_sources(){
 if(!operation_active())return;
 start_operation_["phase"]="capability_check";auto now=host_now_ns();
 std::map<std::string,std::set<std::string>>groups;
 for(auto&id:start_operation_.at("requested_metrics"))groups[source_group(id)].insert(id);
 for(auto&[name,ids]:groups){
  bool cached=true;json evidence=json::object();for(auto&id:ids){auto cap=std::find_if(capabilities_.begin(),capabilities_.end(),[&](const json&v){return v.at("id")==id;});
   evidence[id]=capability_cache_evidence(cap==capabilities_.end()?nullptr:&*cap,capability_identity(target_,id),now);cached&=evidence[id].at("hit").get<bool>();
  }
  start_operation_["sources"][name]={{"state",cached?"supported":"checking"},{"metrics",ids},{"cache_hit",cached},{"cache_evidence",evidence}};
  if(cached){start_task_->costs->add(name,"capability_cache_hits");continue;}
  for(auto&cap:capabilities_)if(ids.contains(cap.at("id"))){cap["state"]="checking";cap["available"]=false;cap["reason"]="正在检查本次所需来源";}
  auto task=start_task_->child(name,number(start_operation_,"deadline_host_ns"));auto op=start_operation_.at("start_operation_id").get<std::string>();auto deployment="prepare_"+unique_id();
  start_operation_["sources"][name].update({{"deployment",deployment},{"serial",target_.at("serial")},{"generation",dec(generation_)},{"probe_cleanup","pending"}});
  // Persist owned paths before remote work so a restarted Core can retry only
  // these tasks after their leases have expired, including sessionless starts.
  storage_.save_operation(instance_,op,operation_snapshot(now));
  auto&source=preparing_sources_[name];source.metrics=ids;source.task=task;source.deployment=deployment;
  task->costs->event(name,"capability","begin");
  if(name=="frame"){
   std::function<void(json)> basic_ready;
   if(ids.size()>1&&ids.contains("system_jank")&&start_operation_.value("startup_mode","")=="available")
    basic_ready=[this,owner="start_probe/"+op+"/frame",g=generation_](json basic){enqueue(owner,"frame_basic_ready",g,std::move(basic));};
   async(start_command_,"start_frame_probe",[adb=adb_.scoped(task),helper=helper_path_,target=target_,g=generation_,system=ids.contains("system_jank"),deployment,basic_ready]{return probe_frames(adb,helper,target,g,system,deployment,basic_ready);});
  }else{
   auto owner="start_probe/"+op+"/"+name;
   source.probe=std::make_unique<HelperRun>(adb_.scoped(task),helper_path_,target_,deployment,std::vector<std::string>(ids.begin(),ids.end()),[this,owner,g=generation_](std::string kind,json data){enqueue(owner,std::move(kind),g,std::move(data));},true);
  }
 }
 advance_start();emit();
}
bool Coordinator::prepare_event(const Input&e,uint64_t now){
 if(!e.owner.starts_with("start_probe/"))return false;
 const auto separator=e.owner.rfind('/');auto name=e.owner.substr(separator+1);auto op=e.owner.substr(12,separator-12);
 if(!start_operation_.is_object()||op!=start_operation_.value("start_operation_id","")||e.generation!=generation_)return true;
 auto found=preparing_sources_.find(name);if(found==preparing_sources_.end())return true;
 if(e.kind=="frame_basic_ready"){
  if((!start_operation_.at("session_id").is_null()&&stop_barrier_)||(!operation_active()&&start_operation_.value("status","")!="started")||now>=number(start_operation_,"deadline_host_ns"))return true;
  auto caps=frame_capabilities(capabilities_,e.data);
  for(size_t i=0;i<caps.size();++i){
   const auto id=caps[i].at("id").get<std::string>();
   if(id=="system_jank"||!found->second.metrics.contains(id))continue;
   auto&cap=capabilities_[i]=caps[i];cap["state"]="supported";cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
  }
  start_operation_["sources"]["frame"]["basic_verified"]=true;
  advance_start();persist_operation();emit();return true;
 }
 if(e.kind=="helper_sample")found->second.result=e.data;
 else if(e.kind=="helper_error"){
  auto code=e.data.value("code","probe_failed");start_operation_["sources"][name]["reason"]=e.data.value("message","来源检查失败");start_operation_["sources"][name]["error_code"]=code;
  if(global_source_failure(code))fail_start("failed",e.data.value("message","采集组件不兼容"),now);
 }
 else if(e.kind=="helper_finished"){
  auto raw=found->second.result;prepare_cleanup(name,e.data.value("cleanup","unconfirmed"));found->second.probe.reset();
  if(operation_active()||start_operation_.value("status","")=="started"){
   auto before=capabilities_;if(raw.is_object())probe_result(raw);auto caps=raw.is_object()?capabilities_:caps_unavailable("来源检查失败");capabilities_=before;
   source_prepared(name,caps);
  }
  preparing_sources_.erase(name);advance_start();persist_operation();emit();
 }
 return true;
}
void Coordinator::source_prepared(const std::string&source,const json&caps){
 if(!start_operation_.is_object()||(!operation_active()&&start_operation_.value("status","")!="started"))return;
 auto&state=start_operation_["sources"][source];bool any=false;
 const bool expired=host_now_ns()>=number(start_operation_,"deadline_host_ns",UINT64_MAX);
 if(expired){state["error_code"]="source_startup_timeout";state["reason"]="来源检查超过本次启动预算";}
 for(auto&id:state.at("metrics"))for(auto&cap:capabilities_)if(cap.at("id")==id){
  if(source=="frame"&&state.value("basic_verified",false)&&id!="system_jank"&&cap.value("available",false)){any=true;continue;}
  auto found=std::find_if(caps.begin(),caps.end(),[&](const json&v){return v.at("id")==id;});if(found==caps.end())continue;
   cap=*found;if(expired){cap["available"]=false;cap["reason"]=state["reason"];}cap["state"]=cap.value("available",false)?"supported":state.contains("error_code")?"transient_error":"unsupported";cap["checked_host_ns"]=dec(host_now_ns());cap["identity"]=capability_identity(target_,id.get<std::string>());any|=cap.value("available",false);
 }
 state["state"]=any?"supported":state.contains("error_code")?"transient_error":"unsupported";
 start_task_->costs->event(source,"capability",state.at("state").get<std::string>());
}
void Coordinator::advance_start(){
 if(!start_operation_.is_object()||(!operation_active()&&start_operation_.value("status","")!="started"))return;
 bool checking=false;for(auto&source:start_operation_["sources"])checking|=source.value("state","")=="checking";
 bool any=false,unsupported=false;std::set<std::string>available;
 for(auto&id:start_operation_["requested_metrics"])for(auto&cap:capabilities_)if(cap.at("id")==id){if(cap.value("available",false)){any=true;available.insert(id);}else if(cap.value("state","")!="checking")unsupported=true;}
 bool strict=start_operation_.value("startup_mode","")=="strict";
 if(strict&&unsupported){fail_start("failed","严格模式要求全部所选来源可用",host_now_ns());return;}
 if(!any&&!checking){fail_start("failed","所选来源均不可用",host_now_ns());return;}
 if(!any||(strict&&checking))return;
 if(start_operation_["session_id"].is_null()){try{create_session(start_command_);}catch(const std::exception&e){fail_start("failed",e.what(),host_now_ns());}}
 else if(!stop_barrier_){
  for(auto&id:available)if(selected_.insert(id).second){for(auto&cap:capabilities_)if(cap.at("id")==id){
   session_["capture_sources"][id]={{"source",cap.value("source","")},{"sampling_period_ns",dec(HealthTracker::period_ns(id,session_.value("sample_period_ms",1000)))},{"algorithm_version",power_metric(id)?"battery-energy-v1":tool_jank_metric(id)?"perfcat_presented_jank_v1_epoch2":frame_metric(id)?frame_analysis_algorithm:"perfcat-statistics-v1"},{"frame_population",frame_metric(id)?json("presented_surfaceflinger_layer"):json(nullptr)}};
   if(power_metric(id))session_["capture_sources"][id]["measurement_scope"]="whole_device_battery";
   if(tool_jank_metric(id))session_["metric_definitions"][id]=tool_jank_definition();
  }}
  session_["capture_metrics"]=selected_;health_.ensure(selected_,host_now_ns());
  session_["pending_metrics"]=json::array();session_["unavailable_metrics"]=json::array();
  for(auto&id:start_operation_["requested_metrics"])for(auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
   if(cap.value("state","")=="checking")session_["pending_metrics"].push_back(id);
   else session_["unavailable_metrics"].push_back({{"id",id},{"name",cap.value("name",id.get<std::string>())},{"unit",cap.value("unit","")},{"reason",cap.value("reason","来源不可用")}});
  }
  if(persist_session(host_now_ns())){if(frames_&&selected_.contains("system_jank"))frames_->enable_system_jank();launch_collectors();}
 }
}

void Coordinator::persist_operation(){
 if(!start_operation_.is_object())return;
 try{storage_.save_operation(instance_,start_operation_.at("start_operation_id"),operation_snapshot(host_now_ns()));}
 catch(const std::exception&e){notice("operation_commit_failed",e.what());}
}
void Coordinator::prepare_cleanup(const std::string&source,const std::string&result){
 start_operation_["sources"][source]["probe_cleanup"]=result;
 auto found=preparing_sources_.find(source);
 if(result=="unconfirmed"&&found!=preparing_sources_.end()){
  const auto&deployment=found->second.deployment;
  if(std::none_of(cleanup_retries_.begin(),cleanup_retries_.end(),[&](const auto&t){return t.deployment==deployment;}))
    cleanup_retries_.push_back({"operation/"+start_operation_.at("start_operation_id").get<std::string>(),source,target_.at("serial"),deployment,generation_,host_now_ns()+10000000000ULL,instance_});
 }
 persist_operation();
}
