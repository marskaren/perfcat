bool Coordinator::persist_session(uint64_t now){try{storage_.update(session_);return true;}catch(const std::exception&e){storage_failed(e,now);return false;}}
void Coordinator::storage_failed(const std::exception&e,uint64_t now){
 persistence_="failed";integrity_="with_gaps";notice("save_failed",e.what());
 if(!session_.is_null()){session_["persistence"]="failed";session_["integrity"]=integrity_;session_["stop_reason"]="storage_failed";}
 if(!stop_barrier_)stop("storage_failed",now);
}
void Coordinator::cleanup_result(const std::string&source,uint64_t generation,const std::string&result){
 cleanup_tasks_[dec(generation)+"/"+source]=result;
 cleanup_="confirmed";for(const auto&[key,state]:cleanup_tasks_){if(state=="unconfirmed"){cleanup_="unconfirmed";break;}if(state=="pending")cleanup_="pending";}
 if(!session_.is_null())session_["cleanup_tasks"]=cleanup_tasks_;
 if(result=="unconfirmed"&&!session_.is_null()&&!target_.is_null()){
  auto record=session_.at("id").get<std::string>(),deployment=cleanup_deployments_.contains(dec(generation)+"/"+source)?cleanup_deployments_.at(dec(generation)+"/"+source):(source=="frame"?"clock_":"")+record+"_g"+dec(generation);
  if(std::none_of(cleanup_retries_.begin(),cleanup_retries_.end(),[&](const auto&t){return t.deployment==deployment;}))cleanup_retries_.push_back({record,source,target_.at("serial"),deployment,generation,host_now_ns()+10000000000ULL});
 }
}
void Coordinator::retry_cleanup(uint64_t now){
 if(cleanup_retry_busy_||suspended_||pending_.size()>=4||maintenance_busy_)return;
 for(auto&t:cleanup_retries_)if(now>=t.next){t.next=now+10000000000ULL;cleanup_retry_busy_=true;
  async(json::object(),"cleanup_retry",[adb=adb_,t]{bool confirmed=false;std::string error;try{confirmed=adb.cleanup_scope(3000).cleanup_if_inactive(t.serial,t.deployment);}catch(const std::exception&e){error=e.what();}
    return json{{"record",t.record},{"source",t.source},{"generation",dec(t.generation)},{"deployment",t.deployment},{"operation_instance",t.operation_instance},{"confirmed",confirmed},{"error",error}};});break;
 }
}
void Coordinator::accept_cleanup(const json&r,uint64_t now){
 cleanup_retry_busy_=false;if(!r.value("confirmed",false))return;
 const auto id=r.at("record").get<std::string>(),source=r.at("source").get<std::string>(),task=r.at("generation").get<std::string>()+"/"+source;
 try{
  if(id.starts_with("operation/")){
    const auto operation=id.substr(10),owner=r.value("operation_instance",instance_);auto saved=storage_.operation(owner,operation);
    if(saved){(*saved)["sources"][source]["probe_cleanup"]="confirmed";bool clean=true;for(const auto&state:(*saved)["sources"]){auto status=state.value("probe_cleanup","not_required");clean&=status=="confirmed"||status=="not_required";}(*saved)["cleanup"]=clean?"confirmed":"unconfirmed";storage_.save_operation(owner,operation,*saved);}
    if(owner==instance_&&start_operation_.is_object()&&start_operation_.value("start_operation_id","")==operation){start_operation_["sources"][source]["probe_cleanup"]="confirmed";persist_operation();}
  }
  else if(!session_.is_null()&&session_["id"]==id&&lifecycle_!="ended"){cleanup_result(source,number(r,"generation"),"confirmed");session_["cleanup"]=cleanup_;if(!persist_session(now))return;}
  else{auto record=storage_.confirm_cleanup(id,task);if(!session_.is_null()&&session_["id"]==id){session_=record;cleanup_=record.at("cleanup");cleanup_tasks_[task]="confirmed";}}
  std::erase_if(cleanup_retries_,[&](const auto&t){return t.deployment==r.at("deployment").get<std::string>();});emit();
 }catch(const std::exception&e){notice("cleanup_receipt_failed",e.what());}
}
void Coordinator::stop(const std::string&reason,uint64_t now){
 if(target_watch_task_)target_watch_task_->cancelled=true;
 if(power_live_)power_live_->bound_end(now);
 if(!active(lifecycle_)||stop_barrier_)return;
 stop_barrier_=true;stop_at_=now;
 for(auto&[name,source]:preparing_sources_){source.task->cancelled=true;if(source.probe)source.probe->stop();}
 if(operation_active()){start_operation_["status"]=reason=="user_cancel_start"?"cancelled":reason=="startup_timeout"?"timed_out":"failed";start_operation_["completed_host_ns"]=dec(now);start_operation_["reason"]=reason;start_operation_["cancelled"]=reason=="user_cancel_start";}
 if(start_task_)session_["collection_costs"]=start_task_->costs->snapshot();
 if(!first_committed_){session_["measurement_started"]=false;session_["startup_phase"]=reason=="user_cancel_start"||reason=="user_stop"?"cancelled":"failed";session_["preparation_duration_ns"]=dec(now>=start_request_?now-start_request_:0);session_["preparation_sample_count"]=sequence_;session_["actual_start_host_ns"]=dec(now);}
 lifecycle_="stopping";session_["stop_reason"]=persistence_=="failed"?"storage_failed":reason;session_["end_host_ns"]=dec(now);session_["lifecycle"]=lifecycle_;
 session_["stop_policy"]="producer_drain_boundary_v1";
 session_["stop_drain"]={{"cutoff_host_ns",dec(now)},{"frame_budget_ns",dec(frame_stop_budget_ns)},{"clock_mapping_at_request",last_frame_clock_},{"producers",json::object()},{"status","draining"}};
 for(auto&[name,source]:resources_)stop_sources_.insert(name);if(frames_)stop_sources_.insert("frame");
 if(attachments_)attachments_->stop();for(auto&[name,source]:resources_){if(first_committed_&&(reason=="user_stop"||reason=="duration_limit"))source.run->request_stop(now);else{source.task->cancelled=true;source.run->stop();}}
 if(frames_){if(first_committed_&&(reason=="user_stop"||reason=="duration_limit"))frames_->request_stop(now);else frames_->stop();}
 // Drain accepted data even with no live producer (e.g. its completion is queued).
 std::deque<Input>accepted;
 {std::lock_guard lock(queue_mutex_);for(auto it=queue_.begin();it!=queue_.end();){
   if(it->owner==session_.value("id","")&&it->generation==generation_&&it->received_ns<=now&&
    (it->kind=="helper_hello"||it->kind=="helper_sample"||it->kind=="frame_sample")){accepted.push_back(std::move(*it));it=queue_.erase(it);}else ++it;
 }}
 draining_=true;for(auto&e:accepted)helper_event(e,e.received_ns);draining_=false;
 revision_++;persist_session(now);emit();if(stop_sources_.empty()&&resources_.empty()&&!frames_)finish();
}
void Coordinator::finish(){
 if(session_.is_null()||lifecycle_=="ended"||!stop_sources_.empty()||(attachments_&&!attachments_->finished()))return;
 if(start_task_)session_["collection_costs"]=start_task_->costs->snapshot();
 if(attachments_){attachments_.reset();try{std::ifstream input(storage_.record_path(session_)/"attachments"/"manifest.json",std::ios::binary);if(input)session_["attachment_manifest"]=json::parse(input);}catch(const std::exception&e){notice("attachment_manifest_failed",e.what());}}
 frame_tail(stop_at_,true);
 if(session_.contains("stop_drain")){session_["stop_drain"]["status"]="received";session_["stop_drain"]["received_through_host_ns"]=dec(host_now_ns());session_["stop_drain"]["final_sequence"]=dec(sequence_);}
 if(!first_committed_)session_["preparation_sample_count"]=sequence_;
 lifecycle_="saving";session_["lifecycle"]=lifecycle_;
 if(persistence_!="failed")persist_session(host_now_ns());
 if(cleanup_tasks_.empty()&&cleanup_=="pending")cleanup_="not_required";auto reason=session_.value("stop_reason",json("interrupted"));
 settlement_=reason=="user_cancel_start"?"user_cancelled":reason=="startup_timeout"||reason=="startup_failed"?"startup_failed":(reason=="user_stop"||reason=="duration_limit")?"normal":"interrupted";
 if(settlement_=="interrupted")integrity_="with_gaps";
 if(session_["end_host_ns"].is_null())session_["end_host_ns"]=dec(host_now_ns());
 bool failed=persistence_=="failed";
 session_["lifecycle"]="ended";session_["settlement"]=settlement_;session_["persistence"]=failed?"failed":"committed";
 session_["integrity"]=integrity_=="unknown"?"with_gaps":integrity_;session_["cleanup"]=cleanup_;
 try{storage_.seal(session_);persistence_=failed?"failed":"committed";}catch(const std::exception&e){storage_failed(e,host_now_ns());settlement_="interrupted";session_["settlement"]=settlement_;}
 if(persistence_=="failed"){storage_.release_failed_writer(session_);recovery_pending_=true;}
 if(persistence_!="failed"&&(selected_.contains("tool_jank")||selected_.contains("tool_big_jank"))){
  cancel_final_summary();final_summary_record_=session_;
 }
 lifecycle_="ended";revision_++;
 try{auto operation=operation_snapshot(host_now_ns());if(operation.is_null())operation={{"session_id",session_["id"]},{"start_operation_id",session_["start_operation_id"]},{"cancelled",settlement_=="user_cancelled"}};operation["lifecycle"]="ended";operation["persistence"]=persistence_;storage_.save_operation(instance_,session_.at("start_operation_id"),operation);}catch(const std::exception&e){notice("operation_commit_failed",e.what());}
 emit();
}
void Coordinator::cancel_final_summary(){
 if(final_summary_cancel_)final_summary_cancel_->store(true);
 final_summary_record_=nullptr;
}
void Coordinator::refresh_final_summary(){
 if(final_summary_record_.is_null()||pending_.size()>=4)return;
 if(lifecycle_!="ended"||operation_active()||session_.is_null()||session_.value("id","")!=final_summary_record_.value("id","")||shutdown_){cancel_final_summary();return;}
 // Sealing and the ended notification must not wait for a full-history scan.
 // Keep the same frozen record and existing calculation, with cancellation at
 // the storage checkpoints when a new operation or process shutdown takes over.
 auto record=final_summary_record_;auto cancel=std::make_shared<std::atomic_bool>(false);
 async(json{{"record",record}},"final_summary",[this,record,cancel]{
  auto checkpoint=[cancel]{if(cancel->load())throw Error("query_cancelled","最终统计刷新已取消");};
  checkpoint();auto result=storage_.read(record.at("id"),0,0,std::nullopt,&record,checkpoint);checkpoint();
  return result.at("summary").at("metrics");
 });
 final_summary_cancel_=cancel;final_summary_record_=nullptr;
}
void Coordinator::accept_final_summary(const json&record,const json&metrics,uint64_t generation){
 if(generation!=generation_||lifecycle_!="ended"||operation_active()||session_.is_null()||session_.value("id","")!=record.value("id","")||persistence_!="committed"||(final_summary_cancel_&&final_summary_cancel_->load()))return;
 for(auto id:{"tool_jank","tool_big_jank"})if(selected_.contains(id)&&metrics.contains(id))metrics_[id].update(metrics.at(id));
 emit();
}
void Coordinator::inspect_target(const json&current,uint64_t now){
 if(stop_barrier_||lifecycle_!="recording"||suspended_)return;
 observe_target({{"transport","connected"},{"device_valid",true},{"process_alive",current.value("process_alive",json(true))},{"source","adb_target"}},now);
 if(stop_barrier_)return;
 if(current["boot_id"]!=target_["boot_id"]){stop("device_rebooted",now);return;}
 if(current["version_code"]!=target_["version_code"]||current["package"]!=target_["package"]){stop("app_version_changed",now);return;}
 if(current.value("process_alive",json(true))==false)return;
 bool resources=false,frame=false;for(auto&id:selected_){if(frame_metric(id))frame=true;else resources=true;}
 bool changed=current["pid"]!=target_["pid"]||current["process_start_ticks"]!=target_["process_start_ticks"]||current["serial"]!=target_["serial"];
 if(changed){
  rebind_target_=current;rebinding_=true;
  for(auto&[name,source]:resources_)source.run->stop();if(frames_)frames_->stop();
  integrity_="with_gaps";if(!waiting_since_)waiting_since_=now;
  notice("target_rebinding",changed?"应用同版本重新打开，正在建立新采集分段":"设备采集连接恢复，正在建立新分段");
 }
 else if(now>=rebind_not_before_)launch_collectors(true);
}
void Coordinator::resume_collectors(uint64_t now){
 if(!rebinding_||rebind_target_.is_null()||stop_barrier_||suspended_||!resources_.empty()||frames_||now<rebind_not_before_)return;
 check_deadlines(now);if(stop_barrier_)return;
 target_=preserve_frame_selection(target_,rebind_target_);selected_serial_=target_.at("serial");rebind_target_=nullptr;rebinding_=false;generation_++;revision_++;health_.reset(selected_,now,session_.value("sample_period_ms",1000));
 previous_.reset();if(power_live_)power_live_->reset();previous_network_=nullptr;previous_network_ns_=0;helper_hello_=nullptr;ready_metrics_.clear();frame_ready_=false;last_frame_ns_=0;frame_segment_++;tool_jank_.reset();recovery_first_=0;
 if(!session_.contains("segments"))session_["segments"]=json::array();
 session_["segments"].push_back({{"target_generation",dec(generation_)},{"host_time_ns",dec(now)},{"target",target_}});
 session_["target"]=target_;if(!persist_session(now))return;launch_collectors(true);emit();
}
