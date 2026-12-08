void Coordinator::create_session(const json&c){
 auto op=c.at("start_operation_id").get<std::string>();const auto&p=c.at("payload");
 auto attachment_options=attachment_config(p);
 auto thresholds=validate_statistics_thresholds(p.value("statistics_thresholds",json::object()));
 auto fps_low=thresholds.value("fps_low",55.0);if(!std::isfinite(fps_low)||fps_low<1||fps_low>480)throw Error("statistics_threshold","FPS门限须在1到480之间");
 const auto plan=capture_plan(p,capabilities_);selected_=plan.available;auto now=host_now_ns();
 start_request_=number(start_operation_,"accepted_host_ns",now);start_actual_=0;baseline_grace_until_=0;last_observation_=0;last_valid_until_=0;waiting_since_=0;recovery_first_=0;sequence_=0;previous_.reset();previous_network_=nullptr;previous_network_ns_=0;helper_hello_=nullptr;metrics_=json::object();stop_barrier_=false;cleanup_timeout_sent_=false;stop_sources_.clear();last_frame_clock_=nullptr;rebinding_=false;rebind_target_=nullptr;rebind_not_before_=0;const uint64_t target_obs_ns=number(target_,"observed_host_ns",now);target_watch_at_=(target_obs_ns>0&&target_obs_ns<=now)?target_obs_ns:now;target_watch_full_at_=target_watch_at_;target_watch_next_=target_watch_at_+5000000000ULL;first_committed_=false;ready_metrics_.clear();frame_ready_=false;last_frame_ns_=0;last_frame_host_ns_=0;frame_segment_=0;tool_jank_=ToolJankClassifier{};frame_time_axis_.reset();tool_jank_live_.reset();tool_big_jank_live_.reset();deferred_system_jank_.clear();session_classified_jank_timestamps_.clear();replay_barrier_floor_ns_=0;max_readiness_obs_ns_=0;settlement_="unsettled";integrity_=(start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op&&start_operation_.value("preparation_gap",false))?"with_gaps":"unknown";cleanup_tasks_.clear();cleanup_deployments_.clear();cleanup_expect_ft_.clear();power_live_.reset();cleanup_="pending";
 const auto record_id=unique_id();
 const auto resolved_dir=storage_.save_directory()/record_id;
 if(start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op){
  start_operation_["session_id"]=record_id;
  start_operation_["record_id"]=record_id;
  start_operation_["data_path"]=utf8_path(resolved_dir);
  start_operation_["phase"]="creating_session";
  // Persist pre-allocated record_id, resolved data_path (including custom save
  // directories), and full sources/deployments ownership BEFORE storage_.begin().
  storage_.save_operation(instance_,op,operation_snapshot(now));
 }
 session_={{"id",record_id},{"sample_period_ms",p.value("sample_period_ms",1000)},{"name",p.value("name","性能测试")},{"start_operation_id",op},{"target",target_},{"selected_metrics",plan.requested},{"capture_metrics",plan.available},{"unavailable_metrics",plan.unavailable},{"startup_mode",plan.strict?"strict":"available"},{"target_fps",p.value("target_fps",json(nullptr))},{"update_expectation",p.value("update_expectation","unknown")},{"created_at_utc",utc_timestamp()},{"requested_start_host_ns",dec(start_request_)},{"actual_start_host_ns",nullptr},{"end_host_ns",nullptr},{"stop_reason",nullptr},{"lifecycle","starting"},{"persistence","writing"},{"settlement",settlement_},{"integrity",integrity_},{"cleanup",cleanup_},{"sealed_data_revision","0"},{"analysis_revision","1"},{"metadata_revision","1"},{"algorithm_version","perfcat-statistics-v1"},{"sample_count",0}};
 conditions_.clear();last_frame_condition_id_.clear();health_.reset(selected_,now,session_.value("sample_period_ms",1000));open_frame_event_=nullptr;last_presented_host_ns_=0;
 auto condition=conditions_payload(p,now);session_["initial_conditions"]=condition;session_["current_conditions"]=condition;session_["capture_sources"]=json::object();
 for(auto&cap:capabilities_)if(selected_.contains(cap.at("id")))session_["capture_sources"][cap.at("id").get<std::string>()]={{"source",cap.value("source","")},{"algorithm_version","perfcat-statistics-v1"},{"sampling_period_ns",dec(HealthTracker::period_ns(cap.at("id"),session_.value("sample_period_ms",1000)))},{"frame_population",(cap.value("source","").starts_with("surfaceflinger")||cap.at("id")=="system_jank")?json("presented_surfaceflinger_layer"):json(nullptr)}};
 for(const auto&id:selected_)if(power_metric(id)){session_["capture_sources"][id]["algorithm_version"]="battery-energy-v1";session_["capture_sources"][id]["measurement_scope"]="whole_device_battery";}
 session_["battery_observation_schema"]=1;session_["metric_definitions"]=json::object();
 for(auto id:{"tool_jank","tool_big_jank"})if(selected_.contains(id)){session_["metric_definitions"][id]=tool_jank_definition();session_["capture_sources"][id]["algorithm_version"]=tool_jank_algorithm;}
 session_["attachment_config"]=attachment_options;session_["statistics_thresholds"]=thresholds;session_["startup_policy"]=plan.strict?"selected_sources_ready_v1":"available_sources_ready_v2";session_["startup_phase"]="target_check";session_["measurement_started"]=false;session_["statistics_algorithm"]=frame_analysis_algorithm;session_["frame_time_contract"]=frame_time_contract;session_["tool_jank_epoch_policy"]="physical_applicability_v2";
 for(auto&id:selected_)if(frame_metric(id))session_["capture_sources"][id]["algorithm_version"]=tool_jank_metric(id)?"perfcat_presented_jank_v1_epoch2":frame_analysis_algorithm;
 accept_conditions(condition);
 for(const auto& item:plan.unavailable)metrics_[item.at("id").get<std::string>()]={{"value",nullptr},{"unit",item.at("unit")},{"health","unsupported"},{"reason",item.at("reason")},{"source",""}};
 session_["startup_operation_contract"]="operation_budget_v1";session_["pending_metrics"]=json::array();
 for(auto&cap:capabilities_)if(plan.requested.contains(cap.at("id"))&&cap.value("state","")=="checking")session_["pending_metrics"].push_back(cap.at("id"));
 try{
  const auto storage_begin_at=host_now_ns();storage_.begin(session_);const auto storage_begin_ns=host_now_ns()-storage_begin_at;
  if(start_task_)start_task_->costs->add("storage","storage_begin_ns",storage_begin_ns);
  session_["startup_timings"]={{"storage_begin_ns",dec(storage_begin_ns)}};
  lifecycle_="starting";persistence_="writing";
 }catch(...){
  if(start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op){
   start_operation_["session_id"]=nullptr;start_operation_["record_id"]=nullptr;start_operation_["data_path"]=nullptr;
  }
  lifecycle_="idle";persistence_="failed";session_=nullptr;throw;
 }
 revision_++;
 if(start_operation_.is_object()&&start_operation_.value("start_operation_id","")==op){
  start_operation_["session_id"]=session_["id"];start_operation_["record_id"]=session_["id"];start_operation_["data_path"]=session_.value("data_path",utf8_path(resolved_dir));start_operation_["phase"]="baselines";
  try{storage_.save_operation(instance_,op,operation_snapshot(now));}catch(const std::exception&e){storage_failed(e,now);throw;}
 }
 if(persist_session(now)){
  std::vector<std::string> to_promote;
  for(const auto&[group,src]:preparing_sources_){
   for(const auto&id:src.metrics)if(selected_.contains(id)){to_promote.push_back(group);break;}
  }
  for(const auto&group:to_promote)promote_preparing_source(group,now);
  if(!stop_barrier_)launch_collectors();
 }
 emit();
}
