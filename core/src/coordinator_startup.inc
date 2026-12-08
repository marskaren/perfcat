bool Coordinator::startup_metric_ready(const std::string&id)const{
 if(id=="slow_frames"&&session_.is_object()&&(session_.value("update_expectation","unknown")=="on_demand"||!session_.contains("target_fps")||!session_["target_fps"].is_number()||session_["target_fps"].get<double>()<=0))
  return frame_ready_&&selected_.size()>1&&session_.value("startup_policy","")=="available_sources_ready_v2";
 if(frame_metric(id)&&id!="system_jank"){
  if(!frame_ready_)return false;
  if(tool_jank_metric(id)&&session_.value("update_expectation","unknown")!="on_demand")return ready_metrics_.contains(id);
  return true;
 }
 return ready_metrics_.contains(id);
}
bool Coordinator::startup_ready()const{
 const auto ready=[&](const auto&id){return startup_metric_ready(id)&&!(id=="slow_frames"&&metrics_.contains(id)&&metrics_.at(id).value("health","")=="not_applicable");};
 const bool strict=session_.is_null()||session_.value("startup_policy","selected_sources_ready_v1")=="selected_sources_ready_v1";
 return !selected_.empty()&&(strict?std::all_of(selected_.begin(),selected_.end(),ready):std::any_of(selected_.begin(),selected_.end(),ready));
}
json Coordinator::startup_status(uint64_t now)const{
 json ready=json::array(),pending=json::array();
 for(const auto&id:selected_)(startup_metric_ready(id)?ready:pending).push_back(id);
 auto elapsed=session_.contains("preparation_duration_ns")?number(session_,"preparation_duration_ns"):(now>=start_request_?now-start_request_:0);
 auto phase=session_.value("startup_phase",first_committed_?"ready":"target_check");
 return {{"phase",phase},{"elapsed_ms",elapsed/1000000ULL},{"ready_metrics",ready},{"pending_metrics",pending}};
}
void Coordinator::begin_measurement(uint64_t now,bool grace_expired){
 if(stop_barrier_)return;
 if(!grace_expired&&operation_active()&&host_now_ns()>=number(start_operation_,"deadline_host_ns",UINT64_MAX)){fail_start("timed_out","准备超过15秒，已停止本次启动",host_now_ns());return;}
 for(auto&cap:capabilities_){auto id=cap.at("id").get<std::string>();if(selected_.contains(id)&&metrics_.contains(id)&&metrics_[id].value("health","")=="valid"&&metrics_[id].value("fresh_observation",false)){
  cap["available"]=true;cap["state"]="supported";cap["checked_host_ns"]=dec(std::min(now,number(metrics_[id],"observation_host_upper_ns",now)));cap["identity"]=capability_identity(target_,id);
 }}
 for(auto&[name,source]:resources_)for(auto&id:source.metrics)if(startup_metric_ready(id)&&source.task->deadline_ns.exchange(0))source.task->costs->event(name,"first_observation","committed",now);
 if(frame_task_&&frame_ready_)frame_task_->deadline_ns=0;
 for(const auto& id:selected_)if(startup_metric_ready(id)&&!session_["metric_first_observation_host_ns"].contains(id))session_["metric_first_observation_host_ns"][id]=dec(now);
 if(stop_barrier_||first_committed_||lifecycle_!="starting"||!startup_ready())return;
 if(session_.value("startup_policy","")=="available_sources_ready_v2"){
  bool pending_fast=false;
  for(const auto& cap:capabilities_){auto id=cap.at("id").get<std::string>();
   const bool fast=(frame_metric(id)&&id!="system_jank")||id=="app_rss"||id=="app_cpu"||id=="app_cpu_normalized"||id=="system_cpu"||id=="cpu_frequency"||id=="system_network";
   if(fast&&selected_.contains(id)&&cap.value("state","")=="supported"&&!startup_metric_ready(id))pending_fast=true;
  }
  if(pending_fast){
   if(!baseline_grace_until_){
    const auto period_ms=session_.value("sample_period_ms",1000U);
    // A differential source needs a second observation before its baseline is ready.
    const auto grace_ms=period_ms<=1000?1500ULL:period_ms+750ULL;
    baseline_grace_until_=std::min<uint64_t>(now+grace_ms*1000000ULL,start_request_+15000000000ULL);
   }
   if(now<baseline_grace_until_)return;
  }
 }
 baseline_grace_until_=0;
 // Warm-up stays in raw storage. Only this shared readiness barrier starts the
 // measurement clock; keep source anchors and classifier history across it.
 start_actual_=now;first_committed_=true;
 if(operation_active()){
  start_operation_["status"]="started";start_operation_["phase"]="ready";start_operation_["completed_host_ns"]=dec(now);
  start_task_->deadline_ns=0;start_task_->costs->event("start","measurement","started",now);
  storage_.save_operation(instance_,start_operation_.at("start_operation_id"),operation_snapshot(now));
 }
 if(power_live_)power_live_->begin_measurement(now);else power_live_.emplace(now,UINT64_MAX);
 session_["actual_start_host_ns"]=dec(now);session_["first_valid_window_host_ns"]=dec(now);
 session_["measurement_started"]=true;session_["startup_phase"]="ready";
 session_["preparation_duration_ns"]=dec(now>=start_request_?now-start_request_:0);
 session_["preparation_sample_count"]=sequence_;
 lifecycle_="recording";session_["lifecycle"]=lifecycle_;integrity_=session_.value("unavailable_metrics",json::array()).empty()&&std::all_of(selected_.begin(),selected_.end(),[&](const auto&id){return startup_metric_ready(id);})?"complete":"with_gaps";
 if(selected_.contains("tool_jank")||selected_.contains("tool_big_jank")){
  tool_jank_live_.emplace(now,UINT64_MAX);tool_big_jank_live_.emplace(now,UINT64_MAX);
 }
 for(auto it=metrics_.begin();it!=metrics_.end();++it){
  auto&metric=it.value();if(metric.value("health","")=="unsupported"||metric.value("health","")=="not_applicable")continue;metric["value"]=nullptr;metric["reason"]="准备完成，等待正式采集窗口";metric.erase("details");
  if(tool_jank_metric(it.key())){metric.update((it.key()=="tool_big_jank"?tool_big_jank_live_:tool_jank_live_)->finish());metric["display_status"]="window_accumulating";}
 }
 ++revision_;
}
