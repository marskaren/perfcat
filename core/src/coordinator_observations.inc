void Coordinator::observe_target(json evidence,uint64_t now,bool persist){
 if(!evidence.is_object())return;
 evidence=condition_evidence(std::move(evidence),target_,now);
 auto before=target_observation_;
 target_observation_=merge_condition_evidence(target_observation_,evidence);
 bool changed=before!=target_observation_;
 target_observation_["observed_host_ns"]=dec(now);
 if(!persist||!changed||session_.is_null()||stop_barrier_||!active(lifecycle_))return;
  json invalid=json::object();
 if(target_observation_.value("process_alive",json(nullptr))==false){
   for(auto id:{"app_cpu","app_cpu_normalized","app_rss","app_pss","fps","frame_interval","slow_frames","long_frames","system_jank","tool_jank","tool_big_jank"})if(metrics_.contains(id)){auto value=metrics_[id];value["health"]="not_applicable";value["value"]=nullptr;value["reason"]="只读核验确认目标主进程实例不存在";value["observation_host_lower_ns"]=dec(now);value["observation_host_upper_ns"]=dec(now);value["fresh_observation"]=false;invalid[id]=std::move(value);}
 }
  json row={{"sequence",dec(++sequence_)},{"host_timestamp_ns",dec(now)},{"device_timestamp_ns",nullptr},{"metrics",invalid},{"source","core_target_v1"},{"raw",{{"condition_evidence",target_observation_}}}};
  try{storage_.append(row,nullptr,&session_);session_["sample_count"]=sequence_;}catch(const std::exception&e){storage_failed(e,now);return;}
  for(auto it=invalid.begin();it!=invalid.end();++it)metrics_[it.key()]=it.value();
}
void Coordinator::target_error(const std::string&code,uint64_t now){
 if(code=="app_not_running"||code=="package_missing"||code=="ambiguous_process"){
  observe_target({{"transport","connected"},{"device_valid",true},{"process_alive",code=="ambiguous_process"?json(nullptr):json(false)},{"source",code}},now);return;
 }
 std::string transport=code=="device_disconnected"?"disconnected":code=="device_offline"?"offline":code=="device_unauthorized"?"unauthorized":"unknown";
 observe_target({{"transport",transport},{"device_valid",nullptr},{"process_alive",nullptr},{"foreground",nullptr},{"screen_on",nullptr},{"source",code}},now);
}
