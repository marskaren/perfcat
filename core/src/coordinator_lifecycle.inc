bool Coordinator::persist_session(uint64_t now){try{storage_.update(session_);return true;}catch(const std::exception&e){storage_failed(e,now);return false;}}
void Coordinator::note_storage_failure(const std::exception&e){
 persistence_="failed";integrity_="with_gaps";notice("save_failed",e.what());
 if(!session_.is_null()){session_["persistence"]="failed";session_["integrity"]=integrity_;session_["stop_reason"]="storage_failed";}
}
void Coordinator::storage_failed(const std::exception&e,uint64_t now){
 note_storage_failure(e);
 if(!stop_barrier_)stop("storage_failed",now);
}
void Coordinator::persist_stopping(){
 // Once the stop barrier owns shutdown, failures only mark the recovery record.
 try{storage_.update(session_);}catch(const std::exception&e){note_storage_failure(e);}
}
void Coordinator::enqueue_cleanup_retry(CleanupRetry entry){
 auto it=std::find_if(cleanup_retries_.begin(),cleanup_retries_.end(),[&](const auto&t){return t.deployment==entry.deployment;});
 if(it==cleanup_retries_.end()){cleanup_retries_.push_back(std::move(entry));return;}
 if((it->record.empty()||it->record.starts_with("operation/"))&&!entry.record.empty()&&!entry.record.starts_with("operation/"))it->record=entry.record;
 if(it->operation_id.empty()&&!entry.operation_id.empty())it->operation_id=entry.operation_id;
 if(it->operation_instance.empty()&&!entry.operation_instance.empty())it->operation_instance=entry.operation_instance;
 if(it->task_key.empty()&&!entry.task_key.empty())it->task_key=entry.task_key;
 if(it->boot_id.empty()&&!entry.boot_id.empty())it->boot_id=entry.boot_id;
 if(it->hardware_serial.empty()&&!entry.hardware_serial.empty())it->hardware_serial=entry.hardware_serial;
 it->expect_frametimeline|=entry.expect_frametimeline;
}
void Coordinator::cleanup_result(const std::string&source,uint64_t generation,const std::string&result){
 cleanup_tasks_[dec(generation)+"/"+source]=result;
 cleanup_="confirmed";for(const auto&[key,state]:cleanup_tasks_){if(state=="unconfirmed"){cleanup_="unconfirmed";break;}if(state=="pending")cleanup_="pending";}
 if(!session_.is_null())session_["cleanup_tasks"]=cleanup_tasks_;
 if(result=="unconfirmed"&&!session_.is_null()&&!target_.is_null()){
  const auto task_key=dec(generation)+"/"+source;
  auto record=session_.at("id").get<std::string>(),deployment=cleanup_deployments_.contains(task_key)?cleanup_deployments_.at(task_key):(source=="frame"?"clock_":"")+record+"_g"+dec(generation);
  const bool expect_ft=cleanup_expect_ft_.contains(task_key)&&cleanup_expect_ft_.at(task_key);
  const std::string op_id=session_.value("start_operation_id",std::string());
  enqueue_cleanup_retry({record,source,target_.at("serial"),deployment,generation,host_now_ns()+10000000000ULL,instance_,expect_ft,op_id,task_key,target_.value("boot_id",""),target_.value("hardware_serial","")});
 }
}
void Coordinator::retry_cleanup(uint64_t now){
 if(cleanup_retry_busy_||suspended_||pending_.size()>=4||maintenance_busy_)return;
 for(auto&t:cleanup_retries_)if(now>=t.next){t.next=now+10000000000ULL;cleanup_retry_busy_=true;
  async(json::object(),"cleanup_retry",[adb=adb_,t]{bool confirmed=false;std::string error,outcome="unverified";try{auto state=adb.cleanup_scope(3000).cleanup_if_inactive_outcome(t.serial,t.deployment,t.expect_frametimeline,t.boot_id,t.hardware_serial);confirmed=state==CleanupOutcome::absent||state==CleanupOutcome::removed;outcome=state==CleanupOutcome::absent?"absent":state==CleanupOutcome::removed?"removed":state==CleanupOutcome::in_use?"in_use":"unverified";}catch(const std::exception&e){error=e.what();}
    return json{{"record",t.record},{"source",t.source},{"generation",dec(t.generation)},{"deployment",t.deployment},{"operation_id",t.operation_id},{"operation_instance",t.operation_instance},{"task_key",t.task_key},{"confirmed",confirmed},{"outcome",outcome},{"error",error}};});break;
 }
}
void Coordinator::accept_cleanup(const json&r,uint64_t now){
 cleanup_retry_busy_=false;if(!r.value("confirmed",false))return;
 const auto raw_id=r.at("record").get<std::string>(),source=r.at("source").get<std::string>(),gen_str=r.at("generation").get<std::string>();
 const auto dep=r.at("deployment").get<std::string>();
 const auto task=r.value("task_key",std::string()).empty()?(gen_str+"/"+source):r.value("task_key",std::string());
 std::string op_id=r.value("operation_id",std::string()),rec_id;
 if(raw_id.starts_with("operation/")){if(op_id.empty())op_id=raw_id.substr(10);}
 else rec_id=raw_id;
 if(rec_id.empty()&&r.contains("record_id")&&r["record_id"].is_string())rec_id=r["record_id"].get<std::string>();
 const auto owner=r.value("operation_instance",std::string()).empty()?instance_:r.value("operation_instance",instance_);
 try{
  // Resolve cross-references between operation and record so BOTH sides stay synchronized.
  if(op_id.empty()&&!rec_id.empty()){
   if(!session_.is_null()&&session_.value("id","")==rec_id)op_id=session_.value("start_operation_id",std::string());
   else{try{auto rec=storage_.record(rec_id);op_id=rec.value("start_operation_id",std::string());}catch(const Error&){}}
  }
  bool all_op_confirmed=true;
  std::optional<json> updated_op;
  auto mark_confirmed=[&](json&op_state)->bool{
   if(op_state.contains("sources")&&op_state["sources"].is_object()){
    for(auto&[k,st]:op_state["sources"].items())if(st.is_object()&&((st.contains("deployment")&&st.value("deployment","")==dep)||(k==source&&!st.contains("deployment"))))st["probe_cleanup"]="confirmed";
   }
   if(op_state.contains("deployments")&&op_state["deployments"].is_object()){
    for(auto&[k,v]:op_state["deployments"].items())if(v.is_object()&&v.value("deployment","")==dep)v["probe_cleanup"]="confirmed";
   }
   bool clean=true;
   if(op_state.contains("sources")&&op_state["sources"].is_object())for(const auto&state:op_state["sources"]){auto status=state.value("probe_cleanup","not_required");clean&=status=="confirmed"||status=="not_required";}
   if(op_state.contains("deployments")&&op_state["deployments"].is_object())for(const auto&state:op_state["deployments"]){auto status=state.value("probe_cleanup","not_required");clean&=status=="confirmed"||status=="not_required";}
   op_state["cleanup"]=clean?"confirmed":"unconfirmed";
   return clean;
  };
  if(!op_id.empty()){
   if(auto saved=storage_.operation(owner,op_id)){
    if(rec_id.empty()){
     if(saved->contains("record_id")&&(*saved)["record_id"].is_string())rec_id=(*saved)["record_id"].get<std::string>();
     else if(saved->contains("session_id")&&(*saved)["session_id"].is_string())rec_id=(*saved)["session_id"].get<std::string>();
    }
    all_op_confirmed=mark_confirmed(*saved);
    updated_op=std::move(*saved);
   }else if(owner==instance_&&start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op_id){
    json copy=start_operation_;
    all_op_confirmed=mark_confirmed(copy);
   }
  }
  // Persist the record update BEFORE finalizing operations as "confirmed",
  // so a crash in between leaves operations pending and replayable on restart.
  if(!rec_id.empty()){
   if(!session_.is_null()&&session_.value("id","")==rec_id&&lifecycle_!="ended"){
    const auto slash=task.find('/');
    const auto local_key=slash!=std::string::npos?task.substr(slash+1):source;
    cleanup_result(local_key,number(r,"generation"),"confirmed");
    if(cleanup_=="confirmed"&&!all_op_confirmed)cleanup_="unconfirmed";
    session_["cleanup"]=cleanup_;
    if(!persist_session(now))return;
   }else{
    if(!op_id.empty()){
     if(auto updated=storage_.confirm_record_cleanup_if_applicable(rec_id,task,all_op_confirmed)){
      if(!session_.is_null()&&session_.value("id","")==rec_id){session_=*updated;cleanup_=updated->at("cleanup");cleanup_tasks_[task]="confirmed";}
     }
    }else{
     auto updated=storage_.confirm_cleanup(rec_id,task,all_op_confirmed);
     if(!session_.is_null()&&session_.value("id","")==rec_id){session_=updated;cleanup_=updated.at("cleanup");cleanup_tasks_[task]="confirmed";}
    }
   }
  }
  if(!op_id.empty()){
   if(updated_op)storage_.save_operation(owner,op_id,*updated_op);
   if(owner==instance_&&start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op_id){
    mark_confirmed(start_operation_);
    persist_operation();
   }
  }
  std::erase_if(cleanup_retries_,[&](const auto&t){return t.deployment==dep;});emit();
 }catch(const std::exception&e){notice("cleanup_receipt_failed",e.what());}
}
void Coordinator::stop(const std::string&reason,uint64_t now){
 if(target_watch_task_)target_watch_task_->cancelled=true;
 if(power_live_)power_live_->bound_end(now);
 if(!active(lifecycle_)||stop_barrier_)return;
 stop_barrier_=true;stop_at_=now;cleanup_timeout_sent_=false;
 for(auto&[group,source]:preparing_sources_)source.stop();
 if(operation_active()){start_operation_["status"]=reason=="user_cancel_start"?"cancelled":reason=="startup_timeout"?"timed_out":"failed";start_operation_["completed_host_ns"]=dec(now);start_operation_["reason"]=reason;start_operation_["cancelled"]=reason=="user_cancel_start";persist_operation();}
 if(start_task_)session_["collection_costs"]=start_task_->costs->snapshot();
 if(!first_committed_){session_["measurement_started"]=false;session_["startup_phase"]=reason=="user_cancel_start"||reason=="user_stop"?"cancelled":"failed";session_["preparation_duration_ns"]=dec(now>=start_request_?now-start_request_:0);session_["preparation_sample_count"]=sequence_;session_["actual_start_host_ns"]=dec(now);}
 lifecycle_="stopping";session_["stop_reason"]=persistence_=="failed"?"storage_failed":reason;session_["end_host_ns"]=dec(now);session_["lifecycle"]=lifecycle_;
 session_["stop_policy"]="producer_drain_boundary_v1";
 session_["stop_drain"]={{"cutoff_host_ns",dec(now)},{"frame_budget_ns",dec(frame_stop_budget_ns)},{"clock_mapping_at_request",last_frame_clock_},{"producers",json::object()},{"status","draining"}};
 for(auto&[group,source]:resources_)stop_sources_.insert(group);if(frames_)stop_sources_.insert("frame");
 if(attachments_)attachments_->stop();for(auto&[group,source]:resources_){if(first_committed_&&(reason=="user_stop"||reason=="duration_limit")){if(source.run)source.run->request_stop(now);}else{if(source.task)source.task->cancelled=true;if(source.run)source.run->stop();}}
 if(frames_){if(first_committed_&&(reason=="user_stop"||reason=="duration_limit"))frames_->request_stop(now);else frames_->stop();}
 // Drain accepted data even with no live producer (e.g. its completion is queued).
 std::deque<Input>accepted;
 const auto sid=session_.value("id","");
 {std::lock_guard lock(queue_mutex_);for(auto it=queue_.begin();it!=queue_.end();){
   const auto owner_sid=promoted_prep_owners_.contains(it->owner)?promoted_prep_owners_.at(it->owner):it->owner;
   if(owner_sid==sid&&it->generation==generation_&&it->received_ns<=now&&
    (it->kind=="helper_hello"||it->kind=="helper_sample"||it->kind=="frame_sample"||it->kind=="frame_classification")){accepted.push_back(std::move(*it));it=queue_.erase(it);}else ++it;
 }}
 draining_=true;for(auto&e:accepted)helper_event(e,e.received_ns);draining_=false;
 revision_++;persist_stopping();emit();if(stop_sources_.empty()&&resources_.empty()&&!frames_)finish();
}
void Coordinator::finish(){
 if(session_.is_null()||lifecycle_=="ended"||!stop_sources_.empty()||(attachments_&&!attachments_->finished()))return;
 if(start_task_)session_["collection_costs"]=start_task_->costs->snapshot();
 if(attachments_){attachments_.reset();try{std::ifstream input(storage_.record_path(session_)/"attachments"/"manifest.json",std::ios::binary);if(input)session_["attachment_manifest"]=json::parse(input);}catch(const std::exception&e){notice("attachment_manifest_failed",e.what());}}
 frame_tail(stop_at_,true);
 if(session_.contains("stop_drain")){session_["stop_drain"]["status"]="received";session_["stop_drain"]["received_through_host_ns"]=dec(host_now_ns());session_["stop_drain"]["final_sequence"]=dec(sequence_);}
 if(!first_committed_)session_["preparation_sample_count"]=sequence_;
 lifecycle_="saving";session_["lifecycle"]=lifecycle_;
 if(persistence_!="failed")persist_stopping();
 // Include all deployments belonging to this start_operation (including still-unpromoted
 // preparing sources like PSS) so initial sealing never prematurely marks cleanup="confirmed".
 if(start_operation_.is_object()&&session_.value("start_operation_id","")==start_operation_.value("start_operation_id","")){
  auto absorb=[&](const json&m){
   if(!m.is_object())return;
   for(const auto&[k,v]:m.items()){
    if(!v.is_object()||!v.contains("deployment"))continue;
    const auto st=v.value("probe_cleanup","pending");
    if(st!="pending"&&st!="unconfirmed")continue;
    const auto gen=v.value("generation",dec(generation_));
    const auto grp=v.value("group",k);
    const auto att=v.value("attempt",std::string());
    const auto tk=v.value("task_key",!att.empty()?(gen+"/"+grp+"_a"+att):(gen+"/"+grp));
    if(!cleanup_tasks_.contains(tk)||cleanup_tasks_[tk]=="confirmed")cleanup_tasks_[tk]=st;
   }
  };
  if(start_operation_.contains("deployments"))absorb(start_operation_["deployments"]);
  if(start_operation_.contains("sources"))absorb(start_operation_["sources"]);
  for(const auto&[group,src]:preparing_sources_){
   const auto tk=dec(generation_)+"/"+group+(src.attempt?"_a"+dec(src.attempt):"");
   if(!cleanup_tasks_.contains(tk)||cleanup_tasks_[tk]=="confirmed")cleanup_tasks_[tk]="pending";
  }
  if(!cleanup_tasks_.empty()){
   cleanup_="confirmed";
   for(const auto&[key,state]:cleanup_tasks_){if(state=="unconfirmed"){cleanup_="unconfirmed";break;}if(state=="pending")cleanup_="pending";}
   session_["cleanup_tasks"]=cleanup_tasks_;
  }
 }
 if(cleanup_tasks_.empty()&&cleanup_=="pending")cleanup_="not_required";auto reason=session_.value("stop_reason",json("interrupted"));
 settlement_=reason=="user_cancel_start"?"user_cancelled":reason=="startup_timeout"||reason=="startup_failed"?"startup_failed":(reason=="user_stop"||reason=="duration_limit")?"normal":"interrupted";
 if(settlement_=="interrupted")integrity_="with_gaps";
 if(session_["end_host_ns"].is_null())session_["end_host_ns"]=dec(host_now_ns());
 bool failed=persistence_=="failed";
 session_["lifecycle"]="ended";session_["settlement"]=settlement_;session_["persistence"]=failed?"failed":"committed";
 session_["integrity"]=integrity_=="unknown"?"with_gaps":integrity_;session_["cleanup"]=cleanup_;
 try{storage_.seal(session_);persistence_=failed?"failed":"committed";}catch(const std::exception&e){note_storage_failure(e);settlement_="interrupted";session_["settlement"]=settlement_;}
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
  for(auto&[name,source]:resources_)if(source.run)source.run->stop();if(frames_)frames_->stop();
  integrity_="with_gaps";if(!waiting_since_)waiting_since_=now;
  notice("target_rebinding",changed?"应用同版本重新打开，正在建立新采集分段":"设备采集连接恢复，正在建立新分段");
 }
 else if(now>=rebind_not_before_)launch_collectors(true);
}
void Coordinator::resume_collectors(uint64_t now){
 if(!rebinding_||rebind_target_.is_null()||stop_barrier_||suspended_||!resources_.empty()||frames_||now<rebind_not_before_)return;
 check_deadlines(now);if(stop_barrier_)return;
 target_=preserve_frame_selection(target_,rebind_target_);selected_serial_=target_.at("serial");rebind_target_=nullptr;rebinding_=false;generation_++;revision_++;health_.reset(selected_,now,session_.value("sample_period_ms",1000));
 previous_.reset();if(power_live_)power_live_->reset();previous_network_=nullptr;previous_network_ns_=0;helper_hello_=nullptr;metrics_=json::object();ready_metrics_.clear();frame_ready_=false;last_frame_ns_=0;frame_segment_++;tool_jank_.reset();deferred_system_jank_.clear();session_classified_jank_timestamps_.clear();recovery_first_=0;
 if(!session_.contains("segments"))session_["segments"]=json::array();
 session_["segments"].push_back({{"target_generation",dec(generation_)},{"host_time_ns",dec(now)},{"target",target_}});
 session_["target"]=target_;if(!persist_session(now))return;launch_collectors(true);emit();
}
