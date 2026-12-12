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
 json missing=json::array();
 for(auto key:{"hardware_serial","boot_id","package","version_code","pid","process_start_ticks","uid","helper_sha256"}){
  if(!identity.contains(key)||!identity[key].is_string()||identity[key].get<std::string>().empty())missing.push_back(key);
 }
 if(identity.contains("frame_selection")){
  const auto&sel=identity.at("frame_selection");
  if(!sel.is_object()||!sel.contains("layer_name")||!sel["layer_name"].is_string()||sel["layer_name"].get<std::string>().empty())missing.push_back("frame_selection");
 }
 if(!missing.empty())return {{"hit",false},{"reason","identity_incomplete"},{"missing_fields",missing}};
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
size_t Coordinator::total_prep_buffer_bytes()const{
 size_t total=0;for(const auto&[g,src]:preparing_sources_)total+=src.buffer_bytes;return total;
}
bool Coordinator::pending_system_jank()const{
 if(stop_barrier_||session_.is_null()||selected_.contains("system_jank")||!start_operation_.is_object())return false;
 if(session_.value("start_operation_id","")!=start_operation_.value("start_operation_id",""))return false;
 const auto&req=start_operation_.value("requested_metrics",json::array());
 if(std::find(req.begin(),req.end(),"system_jank")==req.end())return false;
 for(const auto&cap:capabilities_)if(cap.at("id")=="system_jank")return cap.value("state","")=="checking";
 return false;
}
void Coordinator::record_operation_deployment(const std::string&group,uint64_t attempt,const std::string&deployment,bool expect_ft,const std::set<std::string>&metrics,uint64_t now){
 if(!start_operation_.is_object())return;
 const auto op=start_operation_.at("start_operation_id").get<std::string>();
 if(!start_operation_.contains("deployments")||!start_operation_["deployments"].is_object())start_operation_["deployments"]=json::object();
 const auto dep_key=dec(generation_)+"/"+group+"_a"+dec(attempt);
 if(start_operation_["sources"].contains(group)&&start_operation_["sources"][group].is_object()&&start_operation_["sources"][group].contains("deployment")){
  const auto prev_dep=start_operation_["sources"][group].value("deployment","");
  if(!prev_dep.empty()&&prev_dep!=deployment){
   bool already_tracked=false;
   for(const auto&[k,v]:start_operation_["deployments"].items())if(v.is_object()&&v.value("deployment","")==prev_dep){already_tracked=true;break;}
   if(!already_tracked){auto prev=start_operation_["sources"][group];prev["group"]=group;start_operation_["deployments"]["prev_"+prev_dep]=std::move(prev);}
  }
 }
 json entry={{"deployment",deployment},{"core_instance_id",instance_},{"start_operation_id",op},{"serial",target_.at("serial")},{"boot_id",target_.value("boot_id","")},{"hardware_serial",target_.value("hardware_serial","")},{"generation",dec(generation_)},{"group",group},{"attempt",dec(attempt)},{"task_key",dep_key},{"probe_cleanup","pending"},{"expect_frametimeline",expect_ft},{"metrics",metrics}};
 start_operation_["deployments"][dep_key]=entry;
 if(!start_operation_["sources"].contains(group)||!start_operation_["sources"][group].is_object())start_operation_["sources"][group]={{"state","supported"},{"metrics",metrics}};
 start_operation_["sources"][group].update(entry);
 // Refresh aggregate cleanup immediately so a new attempt never leaves a stale "confirmed".
 if(start_operation_.value("cleanup","")!="unconfirmed")start_operation_["cleanup"]="pending";
 // Persist owned deployment before remote work; throwing aborts remote launch.
 storage_.save_operation(instance_,op,operation_snapshot(now));
}
void Coordinator::settle_operation_deployment_cleanup(const std::string&group,uint64_t generation,uint64_t attempt,const std::string&deployment,const std::string&result){
 if(!start_operation_.is_object())return;
 bool changed=false;
 const auto dep_key=dec(generation)+"/"+group+"_a"+dec(attempt);
 if(start_operation_.contains("deployments")&&start_operation_["deployments"].is_object()){
  if(start_operation_["deployments"].contains(dep_key)){start_operation_["deployments"][dep_key]["probe_cleanup"]=result;changed=true;}
  else if(!deployment.empty()){
   for(auto&[k,v]:start_operation_["deployments"].items())if(v.is_object()&&v.value("deployment","")==deployment){v["probe_cleanup"]=result;changed=true;}
  }
 }
 if(start_operation_.contains("sources")&&start_operation_["sources"].contains(group)&&start_operation_["sources"][group].is_object()){
  auto&src=start_operation_["sources"][group];
  if(deployment.empty()||src.value("deployment","")==deployment){src["probe_cleanup"]=result;changed=true;}
 }
 if(changed){
  bool clean=true,any_unconfirmed=false;
  auto check_map=[&](const json&m){
   if(!m.is_object())return;
   for(const auto&st:m){
    if(!st.is_object())continue;
    auto s=st.value("probe_cleanup","not_required");
    if(s=="unconfirmed"){clean=false;any_unconfirmed=true;}
    else if(s!="confirmed"&&s!="not_required"){clean=false;}
   }
  };
  if(start_operation_.contains("sources"))check_map(start_operation_["sources"]);
  if(start_operation_.contains("deployments"))check_map(start_operation_["deployments"]);
  start_operation_["cleanup"]=clean?"confirmed":(any_unconfirmed?"unconfirmed":"pending");
  // If the associated session was already sealed while this preparing source was
  // still awaiting cleanup, synchronize the sealed record BEFORE finalizing operations.
  if(result=="confirmed"&&session_.is_object()&&lifecycle_=="ended"&&
     session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")){
   const std::string rec_id=session_.value("id","");
   const std::string tk=attempt?dep_key:(dec(generation)+"/"+group);
   try{
    if(auto updated=storage_.confirm_record_cleanup_if_applicable(rec_id,tk,clean)){
     session_=*updated;cleanup_=updated->at("cleanup");cleanup_tasks_[tk]="confirmed";
    }
   }catch(const std::exception&e){notice("cleanup_receipt_failed",e.what());}
  }
  persist_operation();
 }
}
void Coordinator::admit_pending_system_jank(uint64_t now){
 if(!pending_system_jank())return;
 for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"){
  cap["available"]=true;cap["state"]="supported";cap["source"]=frametimeline_source;cap["period_ms"]=500;
  cap["support_level"]="experimental";cap["reason"]="系统分类已与目标主图层呈现帧关联；实验支持，覆盖率与扰动待验收";
  cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
 }
 if(start_operation_.is_object()&&start_operation_["sources"].contains("frame"))start_operation_["sources"]["frame"]["state"]="supported";
 selected_.insert("system_jank");
 session_["capture_sources"]["system_jank"]={{"source",frametimeline_source},{"sampling_period_ns",dec(HealthTracker::period_ns("system_jank",session_.value("sample_period_ms",1000)))},{"algorithm_version",frame_analysis_algorithm},{"frame_population","presented_surfaceflinger_layer"}};
 session_["capture_metrics"]=selected_;
 health_.ensure(selected_,now);
 json pending=json::array();
 for(const auto&id:session_.value("pending_metrics",json::array()))if(id!="system_jank")pending.push_back(id);
 session_["pending_metrics"]=std::move(pending);
 pending_system_jank_started_ns_=0;
 if(start_task_)start_task_->costs->event("frame","system_jank","admitted",now);
 persist_session(now);
 persist_operation();
}
void Coordinator::resolve_pending_system_jank_unavailable(const std::string&reason,bool transient,uint64_t now){
 if(!pending_system_jank())return;
 for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"){
  cap["available"]=false;cap["state"]=transient?"transient_error":"unsupported";cap["reason"]=reason;
  cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
 }
 json pending=json::array();
 for(const auto&id:session_.value("pending_metrics",json::array()))if(id!="system_jank")pending.push_back(id);
 session_["pending_metrics"]=std::move(pending);
 if(!session_.contains("unavailable_metrics")||!session_["unavailable_metrics"].is_array())session_["unavailable_metrics"]=json::array();
 if(std::none_of(session_["unavailable_metrics"].begin(),session_["unavailable_metrics"].end(),[](const json&u){return u.value("id","")=="system_jank";}))
  session_["unavailable_metrics"].push_back({{"id","system_jank"},{"name","系统Jank（需平台分类来源）"},{"unit","次"},{"reason",reason}});
 metrics_["system_jank"]={{"value",nullptr},{"unit","次"},{"health","unsupported"},{"reason",reason},{"source",""}};
 pending_system_jank_started_ns_=0;
 pending_system_jank_timestamps_.clear();
 deferred_system_jank_.clear();
 pending_classifications_.clear();
 if(frames_)frames_->disable_system_jank();
 if(start_operation_.is_object()&&start_operation_["sources"].contains("frame")&&start_operation_["sources"]["frame"].value("state","")=="checking")
  start_operation_["sources"]["frame"]["state"]=selected_.contains("fps")?"supported":(transient?"transient_error":"unsupported");
 persist_session(now);persist_operation();emit();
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
 for(auto&id:p["selected_metrics"]){auto metric_id=id.get<std::string>();if(std::none_of(capabilities_.begin(),capabilities_.end(),[&](const json&v){return v.at("id")==metric_id;}))throw Error("unknown_metric","未知采集指标: "+metric_id);requested.insert(metric_id);}
 if(requested.empty())throw Error("no_metrics","请选择至少一项采集指标");
 auto mode=p.value("startup_mode",std::string("available"));if(mode!="available"&&mode!="strict")throw Error("invalid_startup_mode","启动模式无效");
 if(p.contains("expected_target"))capture_policy::require_target(p.at("expected_target"),target_);
 validate_capture_conditions(p);
 attachment_config(p);validate_statistics_thresholds(p.value("statistics_thresholds",json::object()));
 if(requested.contains("slow_frames")&&(mode=="strict"||requested.size()==1)&&(p.value("target_fps",json(nullptr)).is_null()||p.value("update_expectation","unknown")=="on_demand"))
  throw Error("slow_not_applicable","采集工具慢帧需要目标帧率，且画面更新预期不能为按需更新");
 auto now=host_now_ns();start_command_=c;start_task_=new_task("start",now+15000000000ULL);
 promoted_prep_owners_.clear();pending_system_jank_timestamps_.clear();deferred_system_jank_.clear();session_classified_jank_timestamps_.clear();pending_system_jank_started_ns_=0;source_attempts_.clear();promoted_checking_deadline_handled_=false;battery_api_unavailable_=false;pending_power_reasons_.clear();
 start_operation_={{"start_operation_id",op},{"core_instance_id",instance_},{"target_generation",dec(generation_)},{"status","accepted"},{"phase","target_check"},{"accepted_host_ns",dec(now)},{"deadline_host_ns",dec(now+15000000000ULL)},{"session_id",nullptr},{"record_id",nullptr},{"data_path",nullptr},{"requested_metrics",requested},{"startup_mode",mode},{"sources",json::object()},{"deployments",json::object()},{"cancelled",false}};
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
 for(auto&[group,source]:preparing_sources_){source.deadline_handled=true;source.stop();}
 // A terminal operation owns no continuing capability check. Keep completed
 // evidence, but release only its unfinished metrics for a later retry.
 for(auto&source:start_operation_["sources"])if(source.value("state","")=="checking"){
  source["state"]=status=="cancelled"?"unknown":"transient_error";source["reason"]=reason;
  for(auto&id:source.at("metrics"))for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
   cap["state"]=source["state"];cap["available"]=false;cap["reason"]=reason;cap.erase("checked_host_ns");cap.erase("identity");
  }
 }
 start_operation_["status"]=status;start_operation_["reason"]=reason;start_operation_["completed_host_ns"]=dec(now);start_operation_["cancelled"]=status=="cancelled";
 bool any_deployed=start_operation_.contains("deployments")&&start_operation_["deployments"].is_object()&&!start_operation_["deployments"].empty();
 if(!any_deployed&&start_operation_.contains("sources")&&start_operation_["sources"].is_object()){
  for(const auto&st:start_operation_["sources"])if(st.is_object()&&st.contains("deployment")){any_deployed=true;break;}
 }
 if(!any_deployed)start_operation_["cleanup"]="not_required";
 if(start_task_)start_task_->costs->event("start",status,"terminal",now);
 persist_operation();
 if(session_.is_object()&&session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&active(lifecycle_))stop(status=="cancelled"?"user_cancel_start":status=="timed_out"?"startup_timeout":"startup_failed",now);
 notice(status=="cancelled"?"start_cancelled":"startup_failed",reason);revision_++;emit();
}
void Coordinator::prepare_start_tick(uint64_t now){
 const uint64_t deadline=start_operation_.is_object()?number(start_operation_,"deadline_host_ns",UINT64_MAX):UINT64_MAX;
 if(operation_active()&&now>=deadline){fail_start("timed_out","准备超过15秒，已停止本次启动",now);return;}
 if(pending_system_jank()&&now>=deadline){
  resolve_pending_system_jank_unavailable("来源未在本次启动预算内就绪",true,now);
 }
 // After measurement started (status=="started"), any still-unpromoted preparing
 // source or promoted group's still-checking metrics remain strictly bounded by
 // the original 15s operation deadline, and transition ONCE (never busy-loop).
 if(!operation_active()&&start_operation_.is_object()&&start_operation_.value("status","")=="started"&&now>=deadline){
  bool changed=false;
  const bool same_active_session=session_.is_object()&&session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&!stop_barrier_;
  for(auto&[group,src]:preparing_sources_){
   if(src.deadline_handled)continue;
   src.deadline_handled=true;changed=true;
   src.stop();
   start_operation_["sources"][group]["state"]="transient_error";
   start_operation_["sources"][group]["error_code"]="source_startup_timeout";
   start_operation_["sources"][group]["reason"]="来源未在本次启动预算内就绪";
   for(const auto&id:src.metrics)for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
    cap["state"]="transient_error";cap["available"]=false;cap["reason"]="来源未在本次启动预算内就绪";cap.erase("checked_host_ns");cap.erase("identity");
   }
   if(same_active_session){
    session_["source_status"][group]={{"state","failed"},{"reason","来源未在本次启动预算内就绪"},{"host_time_ns",dec(now)},{"startup_terminal",true}};
   }
  }
  if(!promoted_checking_deadline_handled_){
   bool any_promoted_checking=false;
   for(const auto&id_json:start_operation_.value("requested_metrics",json::array())){
    const auto id=id_json.get<std::string>();
    const auto grp=source_group(id);
    if(preparing_sources_.contains(grp)||id=="system_jank")continue;
    for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
     cap["state"]="transient_error";cap["available"]=false;cap["reason"]="来源未在本次启动预算内就绪";cap.erase("checked_host_ns");cap.erase("identity");
     pending_power_reasons_.erase(id);
     any_promoted_checking=true;
    }
   }
   promoted_checking_deadline_handled_=true;
   if(any_promoted_checking){
    changed=true;
    for(auto&[grp,st]:start_operation_["sources"].items()){
     if(preparing_sources_.contains(grp)||!st.is_object()||st.value("state","")!="checking")continue;
     bool grp_avail=false;
     for(const auto&id:st.value("metrics",json::array()))for(const auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("available",false))grp_avail=true;
     st["state"]=grp_avail?"supported":"transient_error";
    }
   }
  }
  if(changed){
   if(same_active_session){
    json pending=json::array(),unavail=session_.value("unavailable_metrics",json::array());
    for(const auto&id:start_operation_.value("requested_metrics",json::array()))for(const auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
     if(cap.value("state","")=="checking")pending.push_back(id);
     else if(std::none_of(unavail.begin(),unavail.end(),[&](const json&u){return u.value("id","")==id.get<std::string>();}))
      unavail.push_back({{"id",id},{"name",cap.value("name",id.get<std::string>())},{"unit",cap.value("unit","")},{"reason",cap.value("reason","来源未在本次启动预算内就绪")}});
    }
    session_["pending_metrics"]=std::move(pending);session_["unavailable_metrics"]=std::move(unavail);
    persist_session(now);
   }
   persist_operation();emit();
  }
 }
 if(!operation_active())return;
 if(start_operation_.value("phase","")!="target_check"&&start_operation_.value("phase","")!="waiting_previous_check")return;
 if(start_target_pending_||probe_command_||pending_.size()>=4)return;
 start_operation_["phase"]="target_check";start_operation_["status"]="preparing";
 auto previous=target_;auto task=start_task_;auto helper=helper_path_;
 const auto expected=start_command_.at("payload").value("expected_target",json(nullptr));
 task->costs->event("target","identity","begin");
 async(start_command_,"start_target",[adb=adb_.scoped(task),previous,helper,expected]{auto result=adb.recheck_target(previous);
  if(!expected.is_null())capture_policy::require_target(expected,result);
  adb.check();result["helper_sha256"]=adb.component_hash(helper);adb.stage("identity","ready");return result;});start_target_pending_=true;
}
void Coordinator::prepare_start_sources(){
 if(!operation_active())return;
 start_operation_["phase"]="capability_check";auto now=host_now_ns();
 const auto op=start_operation_.at("start_operation_id").get<std::string>();
 const unsigned period_ms=(start_command_.is_object()&&start_command_.contains("payload"))?start_command_.at("payload").value("sample_period_ms",1000U):1000U;
 std::map<std::string,std::set<std::string>>groups;
 for(auto&id:start_operation_.at("requested_metrics"))groups[source_group(id)].insert(id);
 for(auto&[group,ids]:groups){
  bool cached=true;json evidence=json::object();for(auto&id:ids){auto cap=std::find_if(capabilities_.begin(),capabilities_.end(),[&](const json&v){return v.at("id")==id;});
   evidence[id]=!target_identity_verified_?json{{"hit",false},{"reason","identity_unverified"}}:capability_cache_evidence(cap==capabilities_.end()?nullptr:&*cap,capability_identity(target_,id),now);cached&=evidence[id].at("hit").get<bool>();
  }
  start_operation_["sources"][group]={{"state",cached?"supported":"checking"},{"metrics",ids},{"cache_hit",cached},{"cache_evidence",evidence}};
  if(cached){start_task_->costs->add(group,"capability_cache_hits");continue;}
  std::set<std::string> active_ids=ids;
  if(group=="frame"&&active_ids.contains("system_jank")&&number(target_,"sdk",31)<31){
   for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"){
    cap["available"]=false;cap["state"]="unsupported";cap["source"]=frametimeline_source;cap["reason"]="FrameTimeline 需要 Android 12/API31 及以上";
    cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
   }
   active_ids.erase("system_jank");
   if(active_ids.empty()){start_operation_["sources"][group]["state"]="unsupported";continue;}
  }
  for(auto&cap:capabilities_)if(active_ids.contains(cap.at("id"))){cap["state"]="checking";cap["available"]=false;cap["reason"]="正在检查本次所需来源";}
  auto task=start_task_->child(group,number(start_operation_,"deadline_host_ns"));
  const auto attempt=++source_attempts_[group];
  const auto deployment="prep_"+unique_id();
  const bool expect_ft=(group=="frame"&&active_ids.contains("system_jank"));
  // Persist full owned deployment record before launching any remote collector.
  record_operation_deployment(group,attempt,deployment,expect_ft,ids,now);
  auto&source=preparing_sources_[group];
  source.metrics=ids;source.task=task;source.deployment=deployment;source.attempt=attempt;source.started_ns=now;
  task->costs->event(group,"capability","begin");
  auto owner="start_prep/"+op+"/"+group;
  auto cb_seq=std::make_shared<std::atomic<uint64_t>>(0);
  auto callback=[this,owner,g=generation_,group,attempt,cb_seq](std::string kind,json data){
   data["_source"]=group;data["_attempt"]=dec(attempt);data["_source_seq"]=dec(cb_seq->fetch_add(1)+1);
   enqueue(owner,std::move(kind),g,std::move(data));
  };
  if(group=="frame"){
   // Single-lifecycle formal FrameRun: poll #1/#2 verify continuity and promote seamlessly.
   source.frame_run=std::make_unique<FrameRun>(adb_.scoped(task),helper_path_,target_,generation_,deployment,std::move(callback),expect_ft,true);
  }else{
   // Single-lifecycle formal HelperRun (probe=false) with 150ms early differential baseline.
   const bool has_diff=(group=="helper")&&(ids.contains("app_cpu")||ids.contains("app_cpu_normalized")||ids.contains("system_cpu")||ids.contains("system_network"));
   source.probe=std::make_unique<HelperRun>(adb_.scoped(task),helper_path_,target_,deployment,std::vector<std::string>(ids.begin(),ids.end()),std::move(callback),false,period_ms,has_diff?150U:0U);
  }
 }
 advance_start();emit();
}
bool Coordinator::buffer_prep_event(const std::string&group,PreparingSource&source,std::string kind,json data,uint64_t received_ns,uint64_t source_seq,uint64_t now){
 const size_t approx=data.dump().size()+kind.size()+64;
 auto evict_candidates=[&](PreparingSource&target_src){
  for(auto it=target_src.buffer.begin();it!=target_src.buffer.end();){
   if(it->kind=="frame_candidates"){target_src.buffer_bytes-=it->approx_bytes;it=target_src.buffer.erase(it);}
   else ++it;
  }
 };
 if(kind=="frame_candidates"){
  evict_candidates(source);
  if(source.buffer.size()+1>prep_max_events_per_source||source.buffer_bytes+approx>prep_max_bytes_per_source||total_prep_buffer_bytes()+approx>prep_max_total_bytes)
   return true; // Diagnostic candidate snapshot already applied to frame_capability_.
  source.buffer.push_back({std::move(kind),std::move(data),received_ns,source_seq,approx});
  source.buffer_bytes+=approx;return true;
 }
 if(source.buffer.size()+1>prep_max_events_per_source||source.buffer_bytes+approx>prep_max_bytes_per_source||total_prep_buffer_bytes()+approx>prep_max_total_bytes){
  evict_candidates(source);
  if(total_prep_buffer_bytes()+approx>prep_max_total_bytes){
   for(auto&[other_g,other_src]:preparing_sources_)if(other_g!=group)evict_candidates(other_src);
  }
 }
 if(source.buffer.size()+1>prep_max_events_per_source||source.buffer_bytes+approx>prep_max_bytes_per_source||total_prep_buffer_bytes()+approx>prep_max_total_bytes){
  source.buffer_overflowed=true;source.stop();
  const std::string msg="准备期事件缓冲超出上限，无法保证连续性完整";
  start_operation_["preparation_gap"]=true;
  start_operation_["sources"][group]["error_code"]="preparation_buffer_overflow";
  start_operation_["sources"][group]["reason"]=msg;
  start_operation_["sources"][group]["state"]="transient_error";
  for(const auto&id:source.metrics)for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
   cap["state"]="transient_error";cap["available"]=false;cap["reason"]=msg;cap.erase("checked_host_ns");cap.erase("identity");
  }
  const bool same_active_session=session_.is_object()&&start_operation_.is_object()&&
   session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&
   active(lifecycle_)&&!stop_barrier_;
  if(same_active_session){
   integrity_="with_gaps";
   session_["integrity"]=integrity_;
   session_["source_status"][group]={{"state","failed"},{"code","preparation_buffer_overflow"},{"reason",msg},{"host_time_ns",dec(now)}};
   persist_session(now);
  }
  notice("preparation_buffer_overflow",msg);
  advance_start();persist_operation();emit();
  return false;
 }
 source.buffer.push_back({std::move(kind),std::move(data),received_ns,source_seq,approx});
 source.buffer_bytes+=approx;
 return true;
}
Coordinator::FieldEvalResult Coordinator::evaluate_resource_fields(const std::set<std::string>&ids,const json&raw,uint64_t now){
 FieldEvalResult res;
 if(!raw.contains("fields")||!raw["fields"].is_object())return res;
 if(raw.value("clock_mapping_valid",true)==false){
  for(const auto&id:ids)for(const auto&cap:capabilities_)if(cap.at("id")==id){
   if(cap.value("state","")=="checking")res.any_checking=true;
   else res.any_supported|=cap.value("available",false);
  }
  return res;
 }
 const auto&fields=raw.at("fields");
 auto present=[&](const std::string&tag){return fields.contains(tag)&&fields[tag].value("clock_valid",true);};
 auto valid=[&](const std::string&tag){return fields.contains(tag)&&fields[tag].value("status",1)==0&&fields[tag].value("clock_valid",true);};
 const bool has_power=present("14");
 const bool api_pending=raw.value("battery_api_pending",false)&&!battery_api_unavailable_;
 json power=has_power?normalize_power(valid("14")?fields.at("14").value("observation",json::object()):json::object()):json::object();
 for(const auto&id:ids){
  auto cap=std::find_if(capabilities_.begin(),capabilities_.end(),[&](const json&v){return v.at("id")==id;});
  if(cap==capabilities_.end())continue;
  if(cap->value("state","")!="checking"){res.any_supported|=cap->value("available",false);continue;}
  bool evaluated=false,avail=false;std::string src,reason="来源不可用";unsigned pms=1000;
  if(id=="app_cpu"){if(present("1")){evaluated=true;avail=valid("1");src="proc_ticks_v1";}}
  else if(id=="system_cpu"){if(present("2")&&present("4")){evaluated=true;avail=valid("2")&&valid("4");src="proc_ticks_v1";}}
  else if(id=="app_cpu_normalized"){if(present("1")&&present("2")&&present("4")){evaluated=true;avail=valid("1")&&valid("2")&&valid("4");src="proc_ticks_v1";}}
  else if(id=="app_rss"){if(present("3")){evaluated=true;avail=valid("3");src="proc_status_rss_v1";}}
  else if(id=="cpu_frequency"){if(present("9")){evaluated=true;avail=frequency_available(fields);src="cpufreq_sysfs_v1";}}
  else if(id=="system_network"){if(present("10")){evaluated=true;avail=valid("10");src="proc_net_dev_per_interface_v1";}}
  else if(id=="app_pss"){if(present("11")){evaluated=true;avail=valid("11");src=(fields.contains("13")&&number(fields["13"],"value")==1)?"dumpsys_meminfo_pss_v1":"proc_smaps_rollup_v1";pms=5000;}}
  else if(id=="thermal"){if(present("15")){evaluated=true;avail=valid("15")&&!normalize_thermal(fields.at("15").value("observation",json::object())).empty();src="thermalservice_current_HAL_v2";pms=5000;reason=avail?"传感器由系统标注，可能包含虚拟温控值":"没有可读的当前 HAL 温度或系统热状态";}}
  else if(power_metric(id)){
   if(has_power){
    avail=valid("14")&&power_source_available(power,id);src="battery_device_v1";
    reason=avail?"整机电池侧；外部供电时排除累计耗电":power.value("reason","来源不可用");
    if(!avail&&id=="battery_charge"&&power.value("charge_uah",json(nullptr)).is_string()&&!power.value("charge_counter_qualified",false))
     reason="剩余电荷来源未通过累计资格检查，且缺少可用的积分条件";
    if(!avail&&api_pending){
     // Wait for async BatteryManager API attach (or explicit helper_api_status unavailable)
     // before declaring a missing power metric unsupported.
     pending_power_reasons_[id]=reason;
     res.any_checking=true;
     continue;
    }
    pending_power_reasons_.erase(id);
    evaluated=true;
   }
  }else if(id=="battery"){
   auto btag=std::string(battery_context_tag(fields));
   if(present("6")||present("7")||present("8")){evaluated=true;avail=valid("6")||valid("7")||valid("8");src="battery_sysfs_v1";pms=5000;}
   else if(present(btag)){evaluated=true;auto bc=(btag=="14")?power:normalize_power(valid(btag)?fields.at(btag).value("observation",json::object()):json::object());avail=valid(btag)&&(bc["temperature_c"].is_number()||bc["level"].is_number());src="battery_sources_v2";pms=5000;reason=avail?"":bc.value("reason","来源不可用");}
  }
  if(!evaluated){res.any_checking=true;continue;}
  (*cap)["available"]=avail;(*cap)["state"]=avail?"supported":"unsupported";(*cap)["source"]=avail?src:"";
  (*cap)["period_ms"]=pms;(*cap)["reason"]=avail?(power_metric(id)||id=="thermal"?reason:""):reason;
  (*cap)["checked_host_ns"]=dec(now);(*cap)["identity"]=capability_identity(target_,id);
  if(avail){res.newly_supported.insert(id);res.any_supported=true;}
  else res.newly_unsupported.insert(id);
 }
 return res;
}
void Coordinator::evaluate_prep_helper_sample(const std::string&group,const json&raw,uint64_t now){
 auto it=preparing_sources_.find(group);if(it==preparing_sources_.end()||!raw.contains("fields")||!raw["fields"].is_object())return;
 const auto res=evaluate_resource_fields(it->second.metrics,raw,now);
 // Keep source state "checking" while any metric in the same helper group is still
 // awaiting its separate worker packet (strict mode waits for all; available mode
 // may start from already-supported metrics and admit remaining ones in sample()).
 if(!res.any_checking){
  start_operation_["sources"][group]["state"]=res.any_supported?"supported":"unsupported";
  if(start_task_)start_task_->costs->event(group,"capability",res.any_supported?"supported":"unsupported",now);
 }else{
  start_operation_["sources"][group]["state"]="checking";
 }
}
void Coordinator::admit_pending_resource_metrics(const json&raw,uint64_t now){
 if(stop_barrier_||session_.is_null()||!start_operation_.is_object())return;
 if(session_.value("start_operation_id","")!=start_operation_.value("start_operation_id",""))return;
 const auto group=raw.value("_source",std::string("helper"));
 std::set<std::string> group_ids,checking_ids;
 for(const auto&id_json:start_operation_.value("requested_metrics",json::array())){
  const auto id=id_json.get<std::string>();
  if(source_group(id)!=group)continue;
  group_ids.insert(id);
  for(const auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking")checking_ids.insert(id);
 }
 if(checking_ids.empty())return;
 const uint64_t deadline=number(start_operation_,"deadline_host_ns",UINT64_MAX);
 if(now>=deadline){
  for(const auto&id:checking_ids)for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
   cap["state"]="transient_error";cap["available"]=false;cap["reason"]="来源未在本次启动预算内就绪";cap.erase("checked_host_ns");cap.erase("identity");
   pending_power_reasons_.erase(id);
  }
  json pending=json::array(),unavail=session_.value("unavailable_metrics",json::array());
  for(const auto&id_json:start_operation_.value("requested_metrics",json::array())){
   const auto id=id_json.get<std::string>();
   for(const auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
    if(cap.value("state","")=="checking")pending.push_back(id);
    else if(std::none_of(unavail.begin(),unavail.end(),[&](const json&u){return u.value("id","")==id;}))
     unavail.push_back({{"id",id},{"name",cap.value("name",id)},{"unit",cap.value("unit","")},{"reason",cap.value("reason","来源未在本次启动预算内就绪")}});
   }
  }
  session_["pending_metrics"]=std::move(pending);session_["unavailable_metrics"]=std::move(unavail);
  bool grp_avail=false;for(const auto&id:group_ids)for(const auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("available",false))grp_avail=true;
  if(start_operation_["sources"].contains(group)&&start_operation_["sources"][group].is_object())
   start_operation_["sources"][group]["state"]=grp_avail?"supported":"transient_error";
  persist_session(now);persist_operation();
  return;
 }
 const auto res=evaluate_resource_fields(group_ids,raw,now);
 if(res.newly_supported.empty()&&res.newly_unsupported.empty())return;
 for(const auto&id:res.newly_supported){
  if(selected_.insert(id).second){
   if(auto rit=resources_.find(group);rit!=resources_.end())rit->second.metrics.insert(id);
   for(const auto&cap:capabilities_)if(cap.at("id")==id){
    session_["capture_sources"][id]={{"source",cap.value("source","")},{"sampling_period_ns",dec(HealthTracker::period_ns(id,session_.value("sample_period_ms",1000)))},{"algorithm_version",power_metric(id)?"battery-energy-v1":"perfcat-statistics-v1"},{"frame_population",nullptr}};
    if(power_metric(id))session_["capture_sources"][id]["measurement_scope"]="whole_device_battery";
   }
  }
 }
 session_["capture_metrics"]=selected_;
 health_.ensure(selected_,now);
 json pending=json::array(),unavail=session_.value("unavailable_metrics",json::array());
 for(const auto&id_json:start_operation_.value("requested_metrics",json::array())){
  const auto id=id_json.get<std::string>();
  for(const auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
   if(cap.value("state","")=="checking")pending.push_back(id);
   else{
    if(std::none_of(unavail.begin(),unavail.end(),[&](const json&u){return u.value("id","")==id;}))
     unavail.push_back({{"id",id},{"name",cap.value("name",id)},{"unit",cap.value("unit","")},{"reason",cap.value("reason","来源不可用")}});
    if(res.newly_unsupported.contains(id))metrics_[id]={{"value",nullptr},{"unit",cap.value("unit","")},{"health","unsupported"},{"reason",cap.value("reason","来源不可用")},{"source",""}};
   }
  }
 }
 session_["pending_metrics"]=std::move(pending);session_["unavailable_metrics"]=std::move(unavail);
 if(start_operation_["sources"].contains(group)&&start_operation_["sources"][group].is_object()){
  start_operation_["sources"][group]["state"]=res.any_checking?"checking":(res.any_supported?"supported":"unsupported");
  if(!res.any_checking&&start_task_)start_task_->costs->event(group,"capability",res.any_supported?"supported":"unsupported",now);
 }
 // Persist capture_metrics/capture_sources BEFORE sample() appends the newly admitted metric row.
 persist_session(now);
 persist_operation();
}
void Coordinator::finalize_pending_power_api_unavailable(const std::string&fallback_reason,uint64_t now){
 battery_api_unavailable_=true;
 if(pending_power_reasons_.empty())return;
 bool changed=false;
 for(const auto&[id,reason]:pending_power_reasons_){
  for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
   cap["available"]=false;cap["state"]="unsupported";cap["source"]="";
   cap["reason"]=reason.empty()?fallback_reason:reason;
   cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
   changed=true;
  }
 }
 pending_power_reasons_.clear();
 if(!changed)return;
 if(start_operation_.is_object()&&start_operation_.contains("sources")&&start_operation_["sources"].contains("battery")&&start_operation_["sources"]["battery"].is_object()){
  bool any_chk=false,any_avail=false;
  for(const auto&id_json:start_operation_["sources"]["battery"].value("metrics",json::array())){
   for(const auto&cap:capabilities_)if(cap.at("id")==id_json){
    if(cap.value("state","")=="checking")any_chk=true;
    else any_avail|=cap.value("available",false);
   }
  }
  start_operation_["sources"]["battery"]["state"]=any_chk?"checking":(any_avail?"supported":"unsupported");
 }
 const bool same_active_session=session_.is_object()&&start_operation_.is_object()&&
  session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&
  active(lifecycle_)&&!stop_barrier_;
 if(same_active_session){
  json pending=json::array(),unavail=session_.value("unavailable_metrics",json::array());
  for(const auto&id_json:start_operation_.value("requested_metrics",json::array())){
   const auto id=id_json.get<std::string>();
   for(const auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
    if(cap.value("state","")=="checking")pending.push_back(id);
    else{
     if(std::none_of(unavail.begin(),unavail.end(),[&](const json&u){return u.value("id","")==id;}))
      unavail.push_back({{"id",id},{"name",cap.value("name",id)},{"unit",cap.value("unit","")},{"reason",cap.value("reason",fallback_reason)}});
     if(power_metric(id))metrics_[id]={{"value",nullptr},{"unit",cap.value("unit","")},{"health","unsupported"},{"reason",cap.value("reason",fallback_reason)},{"source",""}};
    }
   }
  }
  session_["pending_metrics"]=std::move(pending);session_["unavailable_metrics"]=std::move(unavail);
  persist_session(now);
 }
 advance_start();persist_operation();emit();
}
void Coordinator::promote_preparing_source(const std::string&group,uint64_t now){
 if(stop_barrier_||session_.is_null())return;
 auto found=preparing_sources_.find(group);if(found==preparing_sources_.end())return;
 PreparingSource src=std::move(found->second);preparing_sources_.erase(found);
 const auto sid=session_.at("id").get<std::string>();
 const auto op=start_operation_.is_object()?start_operation_.value("start_operation_id",""):"";
 if(!op.empty())promoted_prep_owners_["start_prep/"+op+"/"+group]=sid;
 const auto attempt=src.attempt?src.attempt:++source_attempts_[group];
 const auto key=group+"_a"+dec(attempt);
 const auto dep_key=dec(generation_)+"/"+key;
 const bool expect_ft=(group=="frame"&&(selected_.contains("system_jank")||src.metrics.contains("system_jank")));
 cleanup_deployments_[dep_key]=src.deployment;
 cleanup_expect_ft_[dep_key]=expect_ft;
 cleanup_result(key,generation_,"pending");
 if(group=="frame"){
  pending_classifications_.clear();frame_attempt_=attempt;frame_task_=src.task;frame_ready_=false;last_frame_ns_=0;frame_segment_++;tool_jank_.reset();
  frames_=std::move(src.frame_run);
  if(first_committed_&&frames_)frames_->notify_measurement_started(start_actual_);
  if(src.metrics.contains("system_jank")&&!selected_.contains("system_jank")){
   if(pending_system_jank()){
    pending_system_jank_timestamps_=std::move(src.classified_frame_timestamps);
    pending_system_jank_started_ns_=src.started_ns?src.started_ns:now;
   }else if(frames_)frames_->disable_system_jank();
  }
 }else{
  std::set<std::string> active_ids;
  for(const auto&id:src.metrics)if(selected_.contains(id))active_ids.insert(id);
  if(group=="helper"){previous_.reset();previous_network_=nullptr;previous_network_ns_=0;}
  if(group=="battery"&&power_live_)power_live_->reset();
  if(src.probe){
   ResourceRun res;res.metrics=std::move(active_ids);res.task=src.task;res.deployment=src.deployment;res.attempt=attempt;res.run=std::move(src.probe);
   resources_.emplace(group,std::move(res));
  }
 }
 // Replay buffered preparation events in strict FIFO order exactly once.
 // Keep original event observation timestamps, while flooring the formal
 // measurement barrier commit time at promotion/admission time so alphabetical
 // promotion cannot backdate actual_start_host_ns before the last ready source.
 struct ReplayFloorScope{uint64_t&floor;uint64_t prev;ReplayFloorScope(uint64_t&f,uint64_t v):floor(f),prev(f){floor=std::max(floor,v);}~ReplayFloorScope(){floor=prev;}};
 ReplayFloorScope replay_scope(replay_barrier_floor_ns_,std::max(now,host_now_ns()));
 for(auto&ev:src.buffer){
  if(stop_barrier_||session_.is_null())break;
  if(ev.kind=="frame_candidates")continue;
  helper_event({sid,std::move(ev.kind),generation_,std::move(ev.data),ev.received_ns},ev.received_ns);
 }
}
bool Coordinator::prepare_event(const Input&e,uint64_t now){
 const bool is_prep=e.owner.starts_with("start_prep/");
 const bool is_legacy_probe=e.owner.starts_with("start_probe/");
 if(!is_prep&&!is_legacy_probe)return false;
 const size_t prefix_len=is_prep?11:12;
 const auto separator=e.owner.rfind('/');if(separator==std::string::npos||separator<=prefix_len)return true;
 const auto group=e.owner.substr(separator+1);const auto op=e.owner.substr(prefix_len,separator-prefix_len);
 if(!start_operation_.is_object()||op!=start_operation_.value("start_operation_id","")||e.generation!=generation_)return true;
 auto found=preparing_sources_.find(group);
 if(found==preparing_sources_.end()){
  // Non-success terminal cleanup receipt after preparing_sources_ was already cleared.
  if(e.kind=="helper_finished"||e.kind=="frame_finished"||e.kind=="cleanup_receipt"){
   settle_operation_deployment_cleanup(group,e.generation,number(e.data,"_attempt"),e.data.value("deployment",""),e.data.value("cleanup","unconfirmed"));
   emit();
  }
  return true;
 }
 auto&source=found->second;
 const auto attempt=number(e.data,"_attempt");
 if(attempt&&source.attempt&&attempt!=source.attempt)return true;
 const auto seq=number(e.data,"_source_seq");
 if(seq&&seq<=source.last_source_seq)return true;
 if(seq)source.last_source_seq=seq;
 const bool started_handoff=start_operation_.value("status","")=="started"&&session_.is_object()&&session_.value("start_operation_id","")==op&&!stop_barrier_&&lifecycle_!="ended";
 const bool can_admit=operation_active()||started_handoff;
 // Non-success terminal state: drop all non-cleanup events; settle cleanup receipts only.
 if(!can_admit){
  if(e.kind=="helper_finished"||e.kind=="frame_finished"||e.kind=="cleanup_receipt"){
   const auto cleanup=e.data.value("cleanup","unconfirmed");
   prepare_cleanup(group,cleanup);
   settle_operation_deployment_cleanup(group,e.generation,source.attempt,source.deployment,cleanup);
   source.probe.reset();source.frame_run.reset();
   preparing_sources_.erase(found);persist_operation();emit();
  }
  return true;
 }
 if(e.kind=="helper_finished"||e.kind=="frame_finished"||e.kind=="cleanup_receipt"){
  auto raw=source.result;
  const auto cleanup=e.data.value("cleanup","unconfirmed");
  prepare_cleanup(group,cleanup);
  settle_operation_deployment_cleanup(group,e.generation,source.attempt,source.deployment,cleanup);
  source.probe.reset();source.frame_run.reset();
  if(raw.is_object()){
   auto before=capabilities_;probe_result(raw);auto caps=capabilities_;capabilities_=before;
   source_prepared(group,caps);
  }else{
   const bool had_error=start_operation_["sources"][group].contains("error_code");
   bool any_supported=false;
   for(const auto&id:source.metrics)for(auto&cap:capabilities_)if(cap.at("id")==id){
    if(cap.value("state","")=="checking"){
     cap["available"]=false;cap["state"]=had_error?"transient_error":"unsupported";
     cap["reason"]=start_operation_["sources"][group].value("reason","来源在准备期间提前退出");
     cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
    }
    any_supported|=cap.value("available",false);
   }
   start_operation_["sources"][group]["state"]=any_supported?"supported":(had_error?"transient_error":"unsupported");
  }
  preparing_sources_.erase(found);advance_start();persist_operation();emit();
  return true;
 }
 const uint64_t deadline=number(start_operation_,"deadline_host_ns",UINT64_MAX);
 if(now>=deadline||e.received_ns>=deadline){
  if(operation_active()){fail_start("timed_out","准备超过15秒，已停止本次启动",now);return true;}
  prepare_start_tick(std::max(now,e.received_ns));return true;
 }
 if(e.kind=="frame_basic_ready"){
  auto caps=frame_capabilities(capabilities_,e.data);
  for(size_t i=0;i<caps.size();++i){
   const auto id=caps[i].at("id").get<std::string>();
   if(id=="system_jank"||!source.metrics.contains(id))continue;
   auto&cap=capabilities_[i]=caps[i];cap["state"]="supported";cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
  }
  source.basic_frame_verified=true;start_operation_["sources"]["frame"]["basic_verified"]=true;
  advance_start();persist_operation();emit();return true;
 }
 if(e.kind=="helper_api_status"){
  if(!e.data.value("available",false))finalize_pending_power_api_unavailable(e.data.value("reason","可选电池组件不可用"),now);
  return true;
 }
 if(e.kind=="helper_hello"){
  buffer_prep_event(group,source,e.kind,e.data,e.received_ns,seq,now);
  return true;
 }
 if(e.kind=="helper_sample"){
  if(is_legacy_probe){source.result=e.data;return true;}
  if(!buffer_prep_event(group,source,e.kind,e.data,e.received_ns,seq,now))return true;
  evaluate_prep_helper_sample(group,e.data,now);
  advance_start();persist_operation();emit();
  return true;
 }
 if(e.kind=="frame_candidates"){
  if(!frame_capability_.is_object())frame_capability_=json::object();
  for(auto key:{"candidates","selection","layer_name","layer_id","layer_adapter","layer_fallback_reason","reason"})if(e.data.contains(key))frame_capability_[key]=e.data[key];
  buffer_prep_event(group,source,e.kind,e.data,e.received_ns,seq,now);
  emit();return true;
 }
 if(e.kind=="frame_sample"){
  if(!buffer_prep_event(group,source,e.kind,e.data,e.received_ns,seq,now))return true;
  if(!frame_capability_.is_object())frame_capability_=json::object();
  for(auto key:{"layer_name","layer_id","layer_adapter","layer_fallback_reason"})if(e.data.contains(key))frame_capability_[key]=e.data[key];
  const bool verified=!e.data.value("gap",false)&&!e.data.value("context_baseline",false)&&e.data.contains("window")&&!e.data["window"].is_null()&&frame_conditions_observed(e.data.value("condition_evidence",json::object()));
  if(verified&&!source.basic_frame_verified){
   source.basic_frame_verified=true;
   start_operation_["sources"]["frame"]["basic_verified"]=true;
   const auto fsrc=e.data.value("source",std::string("surfaceflinger_latency_experimental_v1"));
   frame_capability_["available"]=true;frame_capability_["source"]=fsrc;
   for(const auto&id:source.metrics){
    if(id=="system_jank")continue;
    for(auto&cap:capabilities_)if(cap.at("id")==id){
     cap["available"]=true;cap["state"]="supported";cap["source"]=fsrc;cap["period_ms"]=500;
     cap["support_level"]="experimental";cap["reason"]="已验证目标图层和连续呈现帧";
     cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
    }
   }
   if(!source.metrics.contains("system_jank")){
    start_operation_["sources"]["frame"]["state"]="supported";
    if(start_task_)start_task_->costs->event("frame","capability","supported",now);
   }
  }
  if(source.metrics.contains("system_jank")&&verified&&e.data.contains("jank_annotations")&&e.data["jank_annotations"].is_object()){
   for(const auto&[ts,item]:e.data["jank_annotations"].items())if(item.is_object()&&item.value("jank",json(nullptr)).is_boolean()&&source.classified_frame_timestamps.size()<2)source.classified_frame_timestamps.insert(ts);
   if(source.classified_frame_timestamps.size()>=2){
    for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"){
     cap["available"]=true;cap["state"]="supported";cap["source"]=frametimeline_source;cap["period_ms"]=500;
     cap["support_level"]="experimental";cap["reason"]="系统分类已与目标主图层呈现帧关联；实验支持，覆盖率与扰动待验收";
     cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
    }
    if(source.basic_frame_verified||source.metrics.size()==1)start_operation_["sources"]["frame"]["state"]="supported";
   }
  }
  advance_start();persist_operation();emit();
  return true;
 }
 if(e.kind=="frame_classification"){
  if(!buffer_prep_event(group,source,e.kind,e.data,e.received_ns,seq,now))return true;
  if(source.metrics.contains("system_jank")&&e.data.contains("jank_annotations")&&e.data["jank_annotations"].is_object()){
   for(const auto&[ts,item]:e.data["jank_annotations"].items())if(item.is_object()&&item.value("jank",json(nullptr)).is_boolean()&&source.classified_frame_timestamps.size()<2)source.classified_frame_timestamps.insert(ts);
   if(source.classified_frame_timestamps.size()>=2){
    for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"){
     cap["available"]=true;cap["state"]="supported";cap["source"]=frametimeline_source;cap["period_ms"]=500;
     cap["support_level"]="experimental";cap["reason"]="系统分类已与目标主图层呈现帧关联；实验支持，覆盖率与扰动待验收";
     cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
    }
    if(source.basic_frame_verified||source.metrics.size()==1)start_operation_["sources"]["frame"]["state"]="supported";
    advance_start();persist_operation();emit();
   }
  }
  return true;
 }
 if(e.kind=="frame_classification_error"){
  if(source.metrics.contains("system_jank")){
   const auto msg=e.data.value("message",std::string("FrameTimeline 系统分类不可用"));
   for(auto&cap:capabilities_)if(cap.at("id")=="system_jank"&&cap.value("state","")=="checking"){
    cap["available"]=false;cap["state"]="unsupported";cap["reason"]=msg;cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,"system_jank");
   }
   if(source.metrics.size()==1){source.stop();start_operation_["sources"]["frame"]["state"]="unsupported";}
   else if(source.basic_frame_verified)start_operation_["sources"]["frame"]["state"]="supported";
   advance_start();persist_operation();emit();
  }
  return true;
 }
 if(e.kind=="helper_error"||e.kind=="frame_error"){
  const auto code=e.data.value("code",group=="frame"?"frame_failed":"probe_failed");
  const auto msg=e.data.value("message","来源检查失败");
  start_operation_["sources"][group]["reason"]=msg;start_operation_["sources"][group]["error_code"]=code;
  if(group=="frame"){
   if(!frame_capability_.is_object())frame_capability_=json::object();
   frame_capability_["available"]=false;frame_capability_["error_code"]=code;frame_capability_["reason"]=msg;
   for(auto key:{"candidates","selection","reason_code","diagnostic"})if(e.data.contains(key))frame_capability_[key]=e.data[key];
   if(code=="selected_surface_lost"&&target_.contains("frame_selection"))target_["frame_selection"]["lost"]=true;
  }
  if(global_source_failure(code)){
   if(operation_active()){
    fail_start("failed",msg,now);
   }else if(started_handoff){
    // Preserve start_operation_.status=="started" while stopping the associated session.
    source.stop();
    notice(code,msg);
    persist_operation();
    stop("component_mismatch",now);
   }
   return true;
  }
  if(is_prep){
   const bool target_err=(code=="frame_target"||code=="selected_surface_lost");
   source.stop();
   for(const auto&id:source.metrics)for(auto&cap:capabilities_)if(cap.at("id")==id&&cap.value("state","")=="checking"){
    cap["available"]=false;cap["state"]=target_err?"unsupported":"transient_error";cap["reason"]=msg;
    cap["checked_host_ns"]=dec(now);cap["identity"]=capability_identity(target_,id);
   }
   start_operation_["sources"][group]["state"]=target_err?"unsupported":"transient_error";
   advance_start();persist_operation();emit();
  }
  return true;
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
 for(auto&id:start_operation_["requested_metrics"])for(auto&cap:capabilities_)if(cap.at("id")==id){if(cap.value("available",false)){any=true;available.insert(id);}else if(cap.value("state","")=="checking")checking=true;else unsupported=true;}
 bool strict=start_operation_.value("startup_mode","")=="strict";
 if(strict&&unsupported){fail_start("failed","严格模式要求全部所选来源可用",host_now_ns());return;}
 if(!any&&!checking){fail_start("failed","所选来源均不可用",host_now_ns());return;}
 if(!any||(strict&&checking))return;
 const auto now=host_now_ns();
 if(start_operation_["session_id"].is_null()){try{create_session(start_command_);}catch(const std::exception&e){fail_start("failed",e.what(),now);}}
 else if(!stop_barrier_&&session_.is_object()){
  for(auto&id:available)if(selected_.insert(id).second){for(auto&cap:capabilities_)if(cap.at("id")==id){
   session_["capture_sources"][id]={{"source",cap.value("source","")},{"sampling_period_ns",dec(HealthTracker::period_ns(id,session_.value("sample_period_ms",1000)))},{"algorithm_version",power_metric(id)?"battery-energy-v1":tool_jank_metric(id)?"perfcat_presented_jank_v1_epoch2":frame_metric(id)?frame_analysis_algorithm:"perfcat-statistics-v1"},{"frame_population",frame_metric(id)?json("presented_surfaceflinger_layer"):json(nullptr)}};
   if(power_metric(id))session_["capture_sources"][id]["measurement_scope"]="whole_device_battery";
   if(tool_jank_metric(id))session_["metric_definitions"][id]=tool_jank_definition();
  }}
  session_["capture_metrics"]=selected_;health_.ensure(selected_,now);
  session_["pending_metrics"]=json::array();session_["unavailable_metrics"]=json::array();
  for(auto&id:start_operation_["requested_metrics"])for(auto&cap:capabilities_)if(cap.at("id")==id&&!cap.value("available",false)){
   if(cap.value("state","")=="checking")session_["pending_metrics"].push_back(id);
   else session_["unavailable_metrics"].push_back({{"id",id},{"name",cap.value("name",id.get<std::string>())},{"unit",cap.value("unit","")},{"reason",cap.value("reason","来源不可用")}});
  }
  // Persist capture_sources / capture_metrics BEFORE promoting and replaying buffered data.
  if(persist_session(now)){
   std::vector<std::string> to_promote;
   for(const auto&[group,src]:preparing_sources_){
    for(const auto&id:src.metrics)if(selected_.contains(id)){to_promote.push_back(group);break;}
   }
   for(const auto&group:to_promote)promote_preparing_source(group,now);
   if(!stop_barrier_&&frames_&&selected_.contains("system_jank")){cleanup_expect_ft_[dec(generation_)+"/frame_a"+dec(frame_attempt_)]=true;frames_->enable_system_jank();}
   if(!stop_barrier_)launch_collectors();
  }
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
  const auto op_id=start_operation_.at("start_operation_id").get<std::string>();
  const bool expect_ft=start_operation_["sources"][source].value("expect_frametimeline",false);
  const auto task_key=dec(generation_)+"/"+source+(found->second.attempt?"_a"+dec(found->second.attempt):"");
  const std::string rec_id=(session_.is_object()&&session_.value("start_operation_id","")==op_id)?session_.value("id",""):std::string();
  enqueue_cleanup_retry({rec_id.empty()?("operation/"+op_id):rec_id,source,target_.at("serial"),deployment,generation_,host_now_ns()+10000000000ULL,instance_,expect_ft,op_id,task_key,target_.value("boot_id",""),target_.value("hardware_serial","")});
 }
 persist_operation();
}
