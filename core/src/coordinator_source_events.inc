void Coordinator::source_failure(const std::string&source,const std::string&code,const std::string&reason,uint64_t now,bool terminal){
 std::set<std::string> affected;for(auto&id:selected_)if(source_group(id)==source)affected.insert(id);
 health_events(health_.invalidate_metrics(affected,now,reason),now);
 for(auto&id:affected)ready_metrics_.erase(id);
 if(source=="frame")frame_ready_=false;
 integrity_="with_gaps";notice(code,reason);for(auto&cap:capabilities_)if(affected.contains(cap.at("id"))){cap["state"]="transient_error";cap["reason"]=reason;}
 if(session_.is_object())session_["source_status"][source]={{"state",terminal?"failed":"degraded"},{"reason",reason},{"host_time_ns",dec(now)}};
 if(terminal&&start_operation_.is_object()&&now>=number(start_operation_,"deadline_host_ns",UINT64_MAX)){
  bool admitted=false;for(const auto&id:affected)admitted|=session_.value("metric_first_observation_host_ns",json::object()).contains(id);
  if(!admitted)session_["source_status"][source]["startup_terminal"]=true;
 }
 if(session_.is_object()&&session_.value("integrity","")!=integrity_){
  session_["integrity"]=integrity_;if(!persist_session(now))return;
 }
 if(stop_barrier_)return;
 if(global_source_failure(code)){
  if(operation_active())fail_start("failed",reason,now);else stop("component_mismatch",now);return;
 }
 if(lifecycle_=="starting"){
  bool strict=session_.value("startup_policy","selected_sources_ready_v1")=="selected_sources_ready_v1";
  bool another=false;for(auto&id:selected_)if(source_group(id)!=source&&session_.value("source_status",json::object()).value(source_group(id),json::object()).value("state","")!="failed")another=true;
  another|=!preparing_sources_.empty();
  if(strict||(terminal&&!another)){if(operation_active())fail_start("failed",reason,now);else stop("startup_failed",now);}
 }else if(lifecycle_=="recording"&&health_.all_unobservable(now)&&!waiting_since_)waiting_since_=now;
}
void Coordinator::source_recovered(const std::string&source,uint64_t now){
 if(stop_barrier_||session_.is_null()||!session_.contains("source_status")||!session_["source_status"].contains(source))return;
 auto&status=session_["source_status"][source];const auto state=status.value("state","");
 if((state!="failed"&&state!="degraded")||status.value("startup_terminal",false))return;
 // Only a newly committed, qualified observation resolves the current failure.
 // Keep the failure evidence and the session's gap history after recovery.
 auto failure=status;
 status={{"state","recovered"},{"reason",""},{"host_time_ns",dec(now)},{"attempt",dec(source=="frame"?frame_attempt_:source_attempts_[source])},{"last_failure",std::move(failure)}};
 if(start_task_)start_task_->costs->event(source,"recovery","observed",now);
}
void Coordinator::helper_event(const Input&e,uint64_t now){
 try{if(prepare_event(e,now))return;}catch(const std::exception&error){fail_start("failed",error.what(),now);return;}
 if(e.kind=="attachment_status"){if(!session_.is_null()&&e.owner==session_.value("id",""))notice(e.data.value("code","attachment"),e.data.value("reason","附件已更新"));return;}
 if(e.generation!=generation_)return;
 if(e.owner.starts_with("probe_")){
  if(!probe_command_)return;
  if(e.kind=="helper_hello")probe_hello_=e.data;
  else if(e.kind=="helper_sample")probe_result(e.data);
  else if(e.kind=="helper_error"){capabilities_=caps_unavailable(e.data.value("message","能力读取失败"));for(auto&cap:capabilities_)if(!frame_metric(cap.at("id").get<std::string>()))cap["state"]="transient_error";notice(e.data.value("code","probe_failed"),e.data.value("message",""));}
  else if(e.kind=="helper_finished"){probe_.reset();probe_helper_done_=true;finish_probe();}return;
 }
 if(session_.is_null()||e.owner!=session_.value("id",""))return;
 const auto source=e.data.value("_source",e.kind.starts_with("frame_")?"frame":"helper");
 auto attempt=number(e.data,"_attempt");
 if(attempt&&attempt!=(source=="frame"?frame_attempt_:source_attempts_[source]))return;
 if((e.kind=="helper_sample"||e.kind=="frame_sample")&&!stop_barrier_&&start_operation_.is_object()&&session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")&&e.received_ns>=number(start_operation_,"deadline_host_ns",UINT64_MAX)){
  bool admitted=false;for(const auto&id:selected_)if(source_group(id)==source)admitted|=session_.value("metric_first_observation_host_ns",json::object()).contains(id);
  if(!admitted){
   if(start_task_)start_task_->costs->add(source,"late_unadmitted_samples_rejected");
   if(operation_active())fail_start("timed_out","准备超过15秒，迟到样本不能开始测量",now);
   else{if(source=="frame"){if(frame_task_)frame_task_->cancelled=true;if(frames_)frames_->stop();}else if(auto it=resources_.find(source);it!=resources_.end()){it->second.task->cancelled=true;it->second.run->stop();}source_failure(source,"source_startup_timeout","来源未在本次启动预算内就绪",std::max(now,e.received_ns),true);}
   return;
  }
 }
 if(lifecycle_=="ended"&&e.kind!="frame_finished"&&e.kind!="helper_finished")return;
 struct DrainScope{bool&flag;bool old;~DrainScope(){flag=old;}} scope{draining_,draining_};
 if(stop_barrier_&&(e.kind=="frame_classification"||e.kind=="frame_sample"||e.kind=="helper_sample"||e.kind=="helper_hello")){
  if(lifecycle_!="stopping"||(!draining_&&!stop_sources_.contains(source)))return;draining_=true;
 }
 if(e.kind=="frame_classification"){frame_classification(e.data,e.received_ns);return;}
 if(e.kind=="frame_classification_error"){notice("frametimeline_failed",e.data.value("message","系统分类采集失败"));return;}
 if(e.kind=="frame_sample"){frame_sample(e.data,e.received_ns);return;}
 if(e.kind=="frame_error"){
  auto code=e.data.value("code","frame_failed");
  if(code=="selected_surface_lost"&&target_.contains("frame_selection")){target_["frame_selection"]["lost"]=true;session_["target"]=target_;persist_session(now);}
  if(e.data.contains("diagnostic"))session_["last_frame_diagnostic"]=e.data["diagnostic"];
  if(!frame_transport_failure(code))tool_jank_.reset();
  source_failure(source,code,e.data.value("message","帧源失败"),now,false);return;
 }
 if(e.kind=="helper_hello"){if(!stop_barrier_||draining_)helper_hello_=e.data;return;}
 if(e.kind=="helper_sample"){sample(e.data,e.received_ns);return;}
 if(e.kind=="helper_error"){source_failure(source,e.data.value("code","capture_failed"),e.data.value("message","资源源失败"),now,false);return;}
 if(e.kind=="frame_finished"||e.kind=="helper_finished"){
  if(stop_barrier_&&lifecycle_=="stopping"){session_["stop_drain"]["producers"][source]=e.data;stop_sources_.erase(source);}
  auto cleanup_key=source+(attempt?"_a"+dec(attempt):"");
  cleanup_result(cleanup_key,e.generation,e.data.value("cleanup","unconfirmed"));
  if(source=="frame"){frames_.reset();frame_task_.reset();}else resources_.erase(source);
  if(cleanup_=="unconfirmed")rebind_not_before_=now+10000000000ULL;
  if(stop_barrier_){if(stop_sources_.empty()&&resources_.empty()&&!frames_)finish();}
  else source_failure(source,"source_finished","采集来源已退出，等待重新核验",now,true);
  emit();
 }
}
