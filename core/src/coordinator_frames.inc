void Coordinator::finish_probe(){
 if(!probe_command_||!probe_helper_done_||!probe_frame_done_)return;
 for(auto&cap:capabilities_){auto id=cap["id"].get<std::string>();if(frame_metric(id)&&id!="system_jank"){
  bool available=frame_capability_.is_object()&&frame_capability_.value("available",false);
  cap["available"]=available;cap["source"]=available?frame_capability_.value("source","surfaceflinger_latency_experimental_v1"):"";
  cap["reason"]=frame_capability_.is_object()?frame_capability_.value("reason",""):"未验证逐帧来源";
  cap["period_ms"]=500;cap["support_level"]=available?"experimental":"unavailable";
 }}
 for(auto&cap:capabilities_)if(cap["id"]=="system_jank"){
  auto jank=frame_capability_.value("system_jank",json::object());cap["available"]=jank.value("available",false);cap["source"]=jank.value("source",std::string(frametimeline_source));cap["reason"]=jank.value("reason","当前帧来源未通过，尚不能关联系统 Jank");cap["period_ms"]=500;cap["support_level"]=cap["available"]==true?"experimental":"unavailable";cap["evidence"]=jank;
 }
 probe_at_=host_now_ns();revision_++;
 try{target_["helper_sha256"]=adb_.scoped(probe_task_).component_hash(helper_path_);}catch(...){}
 probe_task_.reset();
 for(auto&cap:capabilities_){bool transient=cap.value("state","")=="transient_error"||(frame_metric(cap.at("id").get<std::string>())&&frame_capability_.is_object()&&frame_capability_.contains("error_code"));cap["state"]=cap.value("available",false)?"supported":transient?"transient_error":"unsupported";cap["checked_host_ns"]=dec(probe_at_);cap["identity"]=capability_identity(target_,cap.at("id").get<std::string>());}
 auto command=*probe_command_;probe_command_.reset();
 response(command,{{"capabilities",capabilities_},{"target",target_},{"frame",frame_capability_}});emit();
}
void Coordinator::launch_collectors(bool recovering){
 if(stop_barrier_||suspended_)return;
 if(attachments_)attachments_->rebind(target_);
 else if(session_.contains("attachment_config")&&(session_["attachment_config"].value("screenshots","off")!="off"||session_["attachment_config"].value("logs","off")!="off")){
  try{auto id=session_.at("id").get<std::string>();attachments_=std::make_unique<AttachmentRun>(adb_,target_,storage_.record_path(session_)/"attachments",session_["attachment_config"],[this,id](json event){enqueue(id,"attachment_status",0,std::move(event));});}catch(const std::exception&e){notice("attachment_failed",e.what());}
 }

 if(stop_barrier_)return;
 std::map<std::string,std::set<std::string>>groups;for(auto&id:selected_)groups[source_group(id)].insert(id);
 const auto sid=session_.at("id").get<std::string>();
 for(auto&[name,ids]:groups){
  if(name=="frame"?bool(frames_):resources_.contains(name))continue;
  if(!recovering&&session_.value("source_status",json::object()).value(name,json::object()).value("state","")=="failed")continue;
  if(session_.value("source_status",json::object()).value(name,json::object()).value("startup_terminal",false))continue;
  const auto attempt=++source_attempts_[name];auto deployment=sid+"_g"+dec(generation_)+"_"+name+"_a"+dec(attempt);
  auto task=start_task_?start_task_->child(name,recovering?0:number(start_operation_,"deadline_host_ns")):std::make_shared<CollectionTask>();task->source=name;
  auto callback=[this,sid,g=generation_,name,attempt](std::string kind,json data){data["_source"]=name;data["_attempt"]=dec(attempt);enqueue(sid,std::move(kind),g,std::move(data));};
  auto key=name+"_a"+dec(attempt);cleanup_deployments_[dec(generation_)+"/"+key]=deployment;cleanup_result(key,generation_,"pending");
  health_.reset_sources(ids,host_now_ns());
  if(name=="frame"){
   pending_classifications_.clear();frame_attempt_=attempt;frame_task_=task;frame_ready_=false;last_frame_ns_=0;frame_segment_++;tool_jank_.reset();
   frames_=std::make_unique<FrameRun>(adb_.scoped(task),helper_path_,target_,generation_,deployment,callback,selected_.contains("system_jank"));
  }else{
   if(name=="helper"){previous_.reset();previous_network_=nullptr;previous_network_ns_=0;}
   if(name=="battery"&&power_live_)power_live_->reset();
   ResourceRun source;source.metrics=ids;source.task=task;source.deployment=deployment;source.attempt=attempt;
   source.run=std::make_unique<HelperRun>(adb_.scoped(task),helper_path_,target_,deployment,std::vector<std::string>(ids.begin(),ids.end()),callback,false,session_.value("sample_period_ms",1000));
   resources_.emplace(name,std::move(source));
  }
 }
}
static void set_classification_stats(json&metric,uint64_t jank_count,uint64_t jank_classified,uint64_t jank_population){
  metric["jank_count"]=jank_classified?json(jank_count):json(nullptr);metric["jank_ratio"]=jank_classified?json(100.0*jank_count/jank_classified):json(nullptr);metric["classification_coverage"]=jank_population?json(100.0*jank_classified/jank_population):json(nullptr);
  metric["details"]=json::array({{{"label","本窗口系统 Jank"},{"value",metric["jank_count"]},{"unit","次"}},{{"label","系统 Jank 占比"},{"value",metric["jank_ratio"]},{"unit","%"}},{{"label","分类覆盖率"},{"value",metric["classification_coverage"]},{"unit","%"}}});
}
// Revisions identify the original committed batch, never infer ownership from a timestamp alone.
void Coordinator::frame_classification(const json&revision,uint64_t now){
 const auto batch=number(revision,"classification_batch");
 auto found=pending_classifications_.find(batch);
 if(found==pending_classifications_.end()||rebinding_||!selected_.contains("system_jank"))return;
 auto pending=std::move(found->second);pending_classifications_.erase(found);
 json annotations=json::object();
 uint64_t count=0,known=0;
 for(const auto&time:pending.timestamps){
  auto evidence=revision.at("jank_annotations").value(time,json{{"jank",nullptr},{"reason","未取得系统分类"}});
  evidence["population_valid"]=true;evidence["classification_sequence"]=dec(sequence_+1);
  if(evidence["jank"].is_boolean()){++known;count+=evidence["jank"].get<bool>();}
  annotations[time]=std::move(evidence);
 }
 json metric={{"value",known?json(count):json(nullptr)},{"unit","次"},{"source",frametimeline_source},{"health",known?"valid":"waiting"},{"reason",known?"":"等待与呈现帧唯一关联的系统分类"},{"observation_host_lower_ns",dec(pending.observed)},{"device_timestamp_ns",dec(pending.device)},{"aggregation_weight",known}};
 set_classification_stats(metric,count,known,pending.timestamps.size());
 json values={{"system_jank",metric}};
 const bool current=pending.segment==frame_segment_&&!suspended_;
 if(current)health_.observe(values,now,sequence_+1,generation_,host_now_ns(),waiting_since_);
 json raw={{"classified_frame_sequence",dec(pending.sequence)},{"jank_annotations",std::move(annotations)},{"classification_wait_status",revision.value("classification_wait_status","")},{"frametimeline_diagnostics",revision.value("frametimeline_diagnostics",json::object())}};
 json row={{"sequence",dec(++sequence_)},{"host_timestamp_ns",dec(now)},{"device_timestamp_ns",dec(pending.device)},{"metrics",values},{"raw",std::move(raw)},{"source",frametimeline_source}};
 session_["sample_count"]=sequence_;
 const auto committed_lifecycle=lifecycle_;session_["integrity"]=integrity_;
 try{storage_.append(row,nullptr,&session_);}catch(const std::exception&e){storage_failed(e,now);return;}
 if(current){
  metrics_["system_jank"]=values["system_jank"];
  if(known){ready_metrics_.insert("system_jank");frame_ready_=true;last_observation_=now;last_valid_until_=health_.boundary();begin_measurement(now);source_recovered("frame",now);}
 }
 if(committed_lifecycle==lifecycle_||persist_session(now))emit();
}
void Coordinator::frame_sample(json raw,uint64_t now){
 if((stop_barrier_&&!draining_)||rebinding_||(lifecycle_!="starting"&&lifecycle_!="recording"&&!draining_))return;
 check_deadlines(host_now_ns());if(stop_barrier_&&!draining_)return;
 if(raw.value("collection_warning","")=="frame_collection_delayed"){
  const auto&delay=raw.at("collection_delay");
  notice("frame_collection_delayed","帧采集延迟告警：查询 "+std::to_string(number(delay,"query_duration_ns")/1000000)+" ms，相邻完成间隔 "+std::to_string(number(delay,"completion_gap_ns")/1000000)+" ms；有效区间按帧记录验证");
 }
 if(raw.contains("frame_diagnostics"))session_["last_frame_diagnostic"]=raw["frame_diagnostics"];
 if(raw.contains("layer_adapter"))session_["last_frame_source"]={{"source",raw.at("source")},{"adapter",raw.at("layer_adapter")},{"owner_evidence",raw.value("layer_owner_evidence","")},{"layer_name",raw.value("layer_name","")},{"layer_id",raw.value("layer_id","")},{"fallback_reason",raw.value("layer_fallback_reason","")}};
 if(raw.contains("condition_evidence"))observe_target(raw["condition_evidence"],now,false);
 // A new IPC sequence is not proof of a new presentation. Reject malformed
 // order and remove repeated endpoints before deriving any fresh window.
 json fresh_frames=json::array();uint64_t previous_input=0;bool ordered=true;
 for(const auto&t:raw.at("new_presented_ns")){auto time=std::stoull(t.get<std::string>());if(previous_input&&time<=previous_input)ordered=false;previous_input=time;if(!last_frame_ns_||time>last_frame_ns_)fresh_frames.push_back(t);}
 if(!ordered){raw["rejected_presented_ns"]=raw["new_presented_ns"];fresh_frames=json::array();raw["gap"]=true;raw["reason"]="呈现时间戳重复或乱序，重新建立连续性";}
 if(fresh_frames.empty()){raw["window"]=nullptr;if(ordered&&raw.value("reason","").empty())raw["reason"]="等待后继呈现帧";}
 else if(!raw["window"].is_null()&&last_frame_ns_&&!raw.value("gap",false)&&!raw.value("context_baseline",false))raw["window"]["start_ns"]=dec(std::max(number(raw["window"],"start_ns"),last_frame_ns_));
 raw["new_presented_ns"]=std::move(fresh_frames);
 const bool gap=raw.value("gap",false);
 const bool tools=selected_.contains("tool_jank")||selected_.contains("tool_big_jank");
 if(gap||raw.value("context_baseline",false)){last_frame_ns_=0;frame_segment_++;tool_jank_.reset();if(gap)integrity_="with_gaps";}
 std::vector<double>intervals;
 std::vector<bool>slow_values;
 uint64_t jank_classified=0,jank_count=0,jank_population=0;
 json frame_rows=json::array();
 auto target_fps=session_.value("target_fps",json(nullptr));
 auto expectation=session_.value("update_expectation","unknown");
 raw["condition_evidence"]["update_expectation"]=expectation;
 std::optional<double>budget;if(target_fps.is_number()&&target_fps.get<double>()>0&&expectation!="on_demand")budget=target_fps.get<double>();
 bool complete=!gap&&!raw["window"].is_null();
 if(tools&&complete&&start_actual_&&!tool_jank_live_){tool_jank_live_.emplace(start_actual_,UINT64_MAX);tool_big_jank_live_.emplace(start_actual_,UINT64_MAX);}
 for(auto&t:raw.at("new_presented_ns")){
  auto time=std::stoull(t.get<std::string>());json interval=nullptr,slow=nullptr;
  auto lower=static_cast<int64_t>(time)+std::stoll(raw["clock_mapping"]["offset_lower_ns"].get<std::string>());
  auto upper=static_cast<int64_t>(time)+std::stoll(raw["clock_mapping"]["offset_upper_ns"].get<std::string>());
  if(lower<0||upper<lower)throw Error("clock_range","帧时间映射无效");
  json condition=session_.value("initial_conditions",json{{"target_fps",target_fps},{"update_expectation",expectation},{"condition_id","legacy"}});bool uncertain_condition=false,uncertain_applicability=false;
  for(auto&candidate:conditions_){auto changed=number(candidate,"host_time_ns");if(changed<=static_cast<uint64_t>(lower))condition=candidate;else if(changed<=static_cast<uint64_t>(upper)){
   if(candidate.value("budget_changed",true))uncertain_condition=true;
   if((condition.value("update_expectation","unknown")=="on_demand")!=(candidate.value("update_expectation","unknown")=="on_demand"))uncertain_applicability=true;
  }}
  auto condition_key=condition.value("budget_revision",condition.value("target_fps",json(nullptr)).dump()+"/"+condition.value("update_expectation","unknown"));
  bool budget_boundary=uncertain_condition||(!last_frame_condition_id_.empty()&&condition_key!=last_frame_condition_id_);
  if(complete&&last_frame_ns_&&time>last_frame_ns_){auto ns=time-last_frame_ns_;interval=dec(ns);double ms=ns/1e6;intervals.push_back(ms);auto fps=condition.value("target_fps",json(nullptr));if(selected_.contains("slow_frames")&&!budget_boundary&&fps.is_number()&&fps.get<double>()>0&&condition.value("update_expectation","unknown")!="on_demand"){slow=ms>1500.0/fps.get<double>();slow_values.push_back(slow.get<bool>());}}
  const auto epoch=dec(generation_)+"/"+dec(frame_segment_);
  auto analysis_time=frame_time_axis_.map(time,lower-static_cast<int64_t>(time),upper-static_cast<int64_t>(time),epoch);
  raw["frame_time_contract"]=frame_time_contract;raw["analysis_offset_ns"]=std::to_string(frame_time_axis_.offset());raw["frame_epoch"]=epoch;
  json frame={{"timestamp_ns",dec(time)},{"segment",dec(frame_segment_)},{"host_timestamp_ns",dec(analysis_time)},{"host_lower_ns",dec(lower)},{"host_upper_ns",dec(upper)},{"interval_valid",complete&&last_frame_ns_&&time>last_frame_ns_}};
  if(stop_barrier_)frame["stop_membership"]=static_cast<uint64_t>(upper)<stop_at_?"inside":static_cast<uint64_t>(lower)>=stop_at_?"boundary_evidence":"uncertain_boundary";
  if(selected_.contains("fps")||selected_.contains("frame_interval")||tools)frame["interval_ns"]=interval; // FPS-only captures also need closed intervals for delayed projection.
  if(selected_.contains("slow_frames")){frame["slow"]=slow;frame["budget_boundary"]=budget_boundary;frame["condition_id"]=condition.value("condition_id","legacy");frame["target_fps"]=condition.value("target_fps",json(nullptr));frame["update_expectation"]=condition.value("update_expectation","unknown");}
  if(tools){
   auto context=tool_frame_context(generation_,frame_segment_,raw,condition);
   auto classification=tool_jank_.push(time,complete,context,uncertain_applicability,condition.value("update_expectation","unknown")!="on_demand"&&!raw.value("not_applicable",false));
   frame["tool_applicability_uncertain"]=uncertain_applicability;
   if(tool_jank_live_&&static_cast<uint64_t>(lower)>=start_actual_&&(!stop_barrier_||static_cast<uint64_t>(upper)<stop_at_)){auto status=classification["tool_jank_status"];bool valid=frame["interval_valid"]==true&&status!="not_applicable"&&status!="invalid_input";auto end=number(frame,"host_timestamp_ns"),delta=interval.is_string()?std::stoull(interval.get<std::string>()):0;tool_jank_live_->add(valid,classification["tool_jank"],end,delta);tool_big_jank_live_->add(valid,classification["tool_big_jank"],end,delta);}
   for(auto it=classification.begin();it!=classification.end();++it)if(!tool_jank_metric(it.key())||selected_.contains(it.key()))frame[it.key()]=it.value();
   frame["condition_id"]=condition.value("condition_id","legacy");frame["budget_boundary"]=budget_boundary;
  }
  if(selected_.contains("system_jank")){
   auto annotations=raw.value("jank_annotations",json::object());auto evidence=annotations.value(t.get<std::string>(),json{{"jank",nullptr},{"reason","未取得系统帧分类"},{"source",frametimeline_source}});
   frame["jank"]=complete?evidence.value("jank",json(nullptr)):json(nullptr);evidence["population_valid"]=complete;frame["jank_evidence"]=evidence;
   if(complete){jank_population++;if(frame["jank"].is_boolean()){jank_classified++;if(frame["jank"].get<bool>())jank_count++;}}
  }
  frame_rows.push_back(std::move(frame));
  last_frame_ns_=time;last_frame_condition_id_=condition_key;
 }
 raw["frames"]=frame_rows;raw.erase("jank_annotations");
 json values=json::object();json stats={{"p95_ms",nullptr},{"p99_ms",nullptr},{"slow_count",nullptr}};
 if(selected_.contains("frame_interval")&&!intervals.empty()){auto sorted=intervals;std::sort(sorted.begin(),sorted.end());stats["p95_ms"]=sorted[static_cast<size_t>(std::ceil(.95*sorted.size()))-1];stats["p99_ms"]=sorted[static_cast<size_t>(std::ceil(.99*sorted.size()))-1];}
 if(selected_.contains("slow_frames")&&!slow_values.empty())stats["slow_count"]=std::count(slow_values.begin(),slow_values.end(),true);
 uint64_t duration=complete?number(raw["window"],"end_ns")-number(raw["window"],"start_ns"):0;
 auto add=[&](const std::string&id,json value,std::string unit,double weight){if(!selected_.contains(id))return;values[id]={{"value",value},{"unit",unit},{"health",value.is_number()?"valid":complete?"valid":"waiting"},{"reason",complete?"":raw.value("reason","")},{"source",raw["source"]},{"device_timestamp_ns",last_frame_ns_?json(dec(last_frame_ns_)):json(nullptr)},{"aggregation_weight",weight}};};
 if(selected_.contains("fps"))add("fps",duration?json(raw["new_presented_ns"].size()*1e9/duration):json(nullptr),"FPS",static_cast<double>(duration));
 double interval_sum=0;for(auto value:intervals)interval_sum+=value;
 if(selected_.contains("frame_interval"))add("frame_interval",intervals.empty()?json(nullptr):json(interval_sum/intervals.size()),"ms",static_cast<double>(intervals.size()));
 if(selected_.contains("slow_frames"))add("slow_frames",stats["slow_count"],"次",static_cast<double>(intervals.size()));
 if(selected_.contains("long_frames"))add("long_frames",intervals.empty()?json(nullptr):json(std::count_if(intervals.begin(),intervals.end(),[](double ms){return ms>100.0;})),"次",static_cast<double>(intervals.size()));
 if(selected_.contains("system_jank")){
  add("system_jank",jank_classified?json(jank_count):json(nullptr),"次",static_cast<double>(jank_classified));auto&metric=values["system_jank"];metric["source"]=frametimeline_source;
  set_classification_stats(metric,jank_count,jank_classified,jank_population);
  if(jank_classified)ready_metrics_.insert("system_jank");else{metric["health"]="waiting";metric["reason"]="等待与目标呈现帧唯一关联的 FrameTimeline 分类";}
 }
 if(tools)for(auto id:{"tool_jank","tool_big_jank"})if(selected_.contains(id)){
  add(id,nullptr,"次",0);auto&metric=values[id];auto summary=tool_jank_.metric(std::string(id)=="tool_big_jank");
  if(tool_jank_live_){auto cumulative=(std::string(id)=="tool_big_jank"?tool_big_jank_live_:tool_jank_live_)->finish();for(auto key:{"event_count","eligible_interval_count","valid_interval_count","event_ratio","evaluation_coverage","evaluated_time_ns","event_rate_per_10min"})summary[key]=cumulative[key];}
  metric.update(summary);
  if(!complete){metric["value"]=nullptr;metric["display_status"]=raw.value("not_applicable",false)?"not_applicable":gap?"source_invalid":"waiting_successor";metric["reason"]=raw.value("reason","等待后继呈现帧");}
  else if(expectation=="on_demand"){metric["health"]="not_applicable";metric["value"]=nullptr;metric["display_status"]="not_applicable";metric["reason"]="场景为按需更新";}
  else {metric["health"]="valid";metric["reason"]=summary["window_complete"]==true?"":summary["display_status"]=="warmup"?"积累前三个有效间隔":"积累 1 秒窗口中";if(summary["display_status"]!="warmup")ready_metrics_.insert(id);}
  if(expectation=="unknown")metric["scene_note"]="更新预期未知，仅供观察";
  metric["details"]=json::array({{{"label","累计次数"},{"value",summary["event_count"]},{"unit","次"}},{{"label","可判定间隔"},{"value",summary["eligible_interval_count"]},{"unit","个"}},{{"label","事件占比"},{"value",summary["event_ratio"]},{"unit","%"}},{{"label","每 10 分钟率"},{"value",summary["event_rate_per_10min"]},{"unit","次"}},{{"label","算法可判定覆盖"},{"value",summary["evaluation_coverage"]},{"unit","%"}}});
 }
 if(values.contains("frame_interval"))values["frame_interval"]["details"]={{{"label","P95"},{"value",stats["p95_ms"]},{"unit","ms"}},{{"label","P99"},{"value",stats["p99_ms"]},{"unit","ms"}}};
 if(values.contains("slow_frames")&&!budget){values["slow_frames"]["health"]="not_applicable";values["slow_frames"]["reason"]=expectation=="on_demand"?"场景为按需更新":"请填写目标帧率后分析工具慢帧";}
 if(raw.value("not_applicable",false))for(auto it=values.begin();it!=values.end();++it){it.value()["health"]="not_applicable";it.value()["reason"]=raw.value("reason","");it.value()["value"]=nullptr;}
 if(values.contains("slow_frames"))values["slow_frames"]["applicability_evidence"]={{"target_fps",target_fps},{"update_expectation",expectation},{"source","frozen_conditions"}};
 if(complete){auto observation=static_cast<int64_t>(number(raw["window"],"end_ns"))+std::stoll(raw["clock_mapping"]["offset_lower_ns"].get<std::string>());if(observation>=0)for(auto it=values.begin();it!=values.end();++it)it.value()["observation_host_lower_ns"]=dec(observation);}
 const auto evidence=raw.value("condition_evidence",json::object());
 const bool query_healthy=!gap&&!raw.value("context_baseline",false)&&frame_conditions_observed(evidence);
 if(lifecycle_=="starting"&&!query_healthy){frame_ready_=false;for(const auto&id:selected_)if(frame_metric(id))ready_metrics_.erase(id);}
 for(auto it=values.begin();it!=values.end();++it)if(it.key()!="system_jank")it.value()["source_query_healthy"]=query_healthy;
 if(raw.contains("classification_batch")&&complete)values.erase("system_jank");
 const bool recovered=health_.observe(values,now,sequence_+1,generation_,host_now_ns(),waiting_since_);
 if(waiting_since_&&recovered){waiting_since_=0;recovery_first_=0;notice("observations_recovered","连续两次查询已恢复；等待后继帧时继续采集");}
 if(!frame_rows.empty()){
  if(!open_frame_event_.is_null()){auto closed=open_frame_event_;closed["right_censored"]=false;closed["end_host_ns"]=frame_rows.front()["host_upper_ns"];closed["classification"]=complete?"presentation_resumed":"presentation_resumed_after_unknown_gap";raw["frame_events"]=json::array({closed});open_frame_event_=nullptr;}
  last_presented_host_ns_=number(frame_rows.back(),"host_upper_ns");
 }
 raw["capture_phase"]=stop_barrier_?"stop_drain":first_committed_?"measurement":"preparation";
 last_frame_clock_=raw.value("clock_mapping",json(nullptr));
 if(stop_barrier_)raw["stop_cutoff_host_ns"]=dec(stop_at_);
 json row={{"sequence",dec(++sequence_)},{"device_timestamp_ns",dec(last_frame_ns_)},{"host_timestamp_ns",dec(now)},
  {"interval_start_host_ns",dec(last_frame_host_ns_?last_frame_host_ns_:now)},{"metrics",values},{"raw",raw},{"source",raw["source"]}};
 last_frame_host_ns_=now;
 if(complete&&selected_.contains("system_jank")&&raw.contains("classification_batch")&&!frame_rows.empty()){
  PendingClassification pending{sequence_,frame_segment_,number(frame_rows.back(),"host_lower_ns"),last_frame_ns_,{}};
  for(const auto&frame:frame_rows)pending.timestamps.insert(frame.at("timestamp_ns").get<std::string>());
  pending_classifications_[number(raw,"classification_batch")]=std::move(pending);
 }
 session_["sample_count"]=sequence_;for(auto it=values.begin();it!=values.end();++it)metrics_[it.key()]=it.value();
 const auto committed_lifecycle=lifecycle_;session_["integrity"]=integrity_;
 try{storage_.append(row,nullptr,&session_);}catch(const std::exception&e){storage_failed(e,now);return;}
 bool qualified=complete&&(selected_.contains("fps")||selected_.contains("frame_interval")||selected_.contains("long_frames")||selected_.contains("slow_frames")||budget.has_value()||jank_classified>0||tools);
 if(qualified){
  frame_ready_=lifecycle_!="starting"||query_healthy;last_observation_=now;last_valid_until_=health_.boundary();
  begin_measurement(now);
  if(std::any_of(values.begin(),values.end(),[](const json&value){auto health=value.value("health","");return (health=="valid"||health=="not_applicable")&&value.value("fresh_observation",false)&&!value.value("late_observation",false);}))source_recovered("frame",now);
  if(waiting_since_&&recovered){waiting_since_=0;recovery_first_=0;notice("observations_recovered","逐帧连续两个合格窗口已恢复");}
 }
 session_["integrity"]=integrity_;if(committed_lifecycle!=lifecycle_&&!persist_session(now))return;emit();
}
