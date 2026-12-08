void Coordinator::health_events(json events,uint64_t now){
 if(events.empty()||session_.is_null()||stop_barrier_||!active(lifecycle_))return;
 json invalid=json::object();
 for(auto&event:events){auto id=event.at("metric_id").get<std::string>();if(metrics_.contains(id)){
  if(lifecycle_=="starting"){ready_metrics_.erase(id);if(frame_metric(id)&&!event.value("inferred",false))frame_ready_=false;}
  auto value=metrics_[id];auto at=event.value("host_time_ns",dec(now));
  value["health"]=event.at("health");value["reason"]=event.at("reason");value["value"]=nullptr;value["fresh_observation"]=false;value["observation_host_lower_ns"]=at;value["observation_host_upper_ns"]=at;
  if(value.contains("details"))for(auto&detail:value["details"]){detail["value"]=nullptr;detail["health"]=value["health"];detail["reason"]=value["reason"];detail["observation_host_lower_ns"]=at;detail["observation_host_upper_ns"]=at;}
  invalid[id]=std::move(value);
 }}
 json row={{"sequence",dec(++sequence_)},{"host_timestamp_ns",dec(now)},{"device_timestamp_ns",nullptr},{"metrics",invalid},{"raw",{{"health_events",events}}},{"source","core_health_v1"}};
 for(auto&event:events)if(!frame_metric(event.at("metric_id").get<std::string>())||!event.value("inferred",false))integrity_="with_gaps";
 session_["integrity"]=integrity_;try{storage_.append(row,nullptr,&session_);session_["sample_count"]=sequence_;}catch(const std::exception&e){storage_failed(e,now);return;}
 for(auto it=invalid.begin();it!=invalid.end();++it)metrics_[it.key()]=it.value();

}
void Coordinator::poll_health(uint64_t now){
 if(session_.is_null()||stop_barrier_||!active(lifecycle_))return;
 health_events(health_.expire(now),now);auto boundary=health_.boundary();if(boundary)last_valid_until_=boundary;
 if(lifecycle_=="recording"&&!waiting_since_&&health_.all_unobservable(now)){waiting_since_=std::min(now,boundary?boundary:now);recovery_first_=0;notice("all_unobservable","所有已选指标均无合格观测，按各自最后有效期开始300秒等待");}
 frame_tail(now);
}
void Coordinator::frame_tail(uint64_t now,bool final){
 if(session_.is_null()||!last_presented_host_ns_||(!selected_.contains("fps")&&!selected_.contains("frame_interval")&&!selected_.contains("slow_frames")&&!selected_.contains("long_frames")&&!selected_.contains("system_jank")&&!selected_.contains("tool_jank")&&!selected_.contains("tool_big_jank")))return;
 if(now<last_presented_host_ns_+(final?100000000ULL:1500000000ULL))return;
 if(open_frame_event_.is_null()){
  open_frame_event_={{"id",unique_id()},{"start_host_ns",dec(last_presented_host_ns_)},{"detected_host_ns",dec(now)},{"right_censored",true},{"classification","unknown_no_new_presentation_evidence"},{"reason","无后继呈现证据；未将静止画面或来源故障判为卡死"}};
  json row={{"sequence",dec(++sequence_)},{"host_timestamp_ns",dec(now)},{"device_timestamp_ns",nullptr},{"metrics",json::object()},{"raw",{{"frame_events",json::array({open_frame_event_})}}},{"source","core_frame_tail_v1"}};
  try{storage_.append(row,nullptr,&session_);session_["sample_count"]=sequence_;}catch(const std::exception&e){storage_failed(e,now);}
 }
 if(final){open_frame_event_["observed_until_host_ns"]=dec(now);open_frame_event_["minimum_open_duration_ns"]=dec(now-last_presented_host_ns_);session_["right_censored_frame_event"]=open_frame_event_;}
}
