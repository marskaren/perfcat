bool Coordinator::handle_conditions_commands(const json&c,const std::string&name,const json&p,uint64_t now){
if(name=="mark_scene"||name=="set_conditions"){
 if(lifecycle_!="recording"||stop_barrier_||c.at("session_id")!=session_["id"])throw Error("session_mismatch","当前没有可标记或修改条件的测试");
 if(name=="mark_scene"){
  for(auto it=p.begin();it!=p.end();++it)if(it.key()!="name"&&it.key()!="note"&&it.key()!="conditions")throw Error("label_field","Label 只能在当前时刻创建");
  if(number(session_,"label_count")>=1000)throw Error("label_limit","每次测试最多1000个 Label");
  auto previous=number(session_,"label_last_host_ns");if(previous&&now<previous+350000000ULL)throw Error("label_rate","标点过快，请稍后再试");
 }
 json marker={{"id",unique_id()},{"host_time_ns",dec(now)},{"kind",name=="mark_scene"?"scene":"conditions"},{"name",p.value("name",name=="mark_scene"?"场景":"条件变更")},{"note",p.value("note","")}};
 if(name=="mark_scene"){auto ordinal=number(session_,"label_count")+1;marker["ordinal"]=ordinal;marker["name"]=validate_label_name(p.value("name","Label"+dec(ordinal)));marker["color"]=default_label_color(ordinal);}
 if(marker["name"].get<std::string>().size()>1000||marker["note"].get<std::string>().size()>10000)throw Error("text_limit","场景名称或备注过长");
 auto config=name=="set_conditions"?p:p.value("conditions",json::object());if(name=="mark_scene")config["scene_occurrence_id"]=marker.at("id");
 auto condition=conditions_payload(config,now);marker["conditions"]=condition;
 auto updated=session_;updated["current_conditions"]=condition;updated["target_fps"]=condition["target_fps"];updated["update_expectation"]=condition["update_expectation"];updated["condition_revision"]=dec(number(session_,"condition_revision")+1);
 updated["metadata_revision"]=dec(number(session_,"metadata_revision",1)+1);
 if(name=="mark_scene"){updated["label_count"]=marker["ordinal"];updated["label_last_host_ns"]=dec(now);updated["current_label"]=marker;}
 try{storage_.marker_with_conditions(marker,updated);}catch(const std::exception&e){storage_failed(e,now);throw;}
 sequence_=number(storage_.watermark(),"sequence");session_["sample_count"]=sequence_;accept_conditions(condition);
 session_["metadata_revision"]=updated["metadata_revision"];
 if(name=="mark_scene")for(auto key:{"label_count","label_last_host_ns","current_label"})session_[key]=updated[key];
 response(c,{{"marker_id",marker["id"]},{"condition_id",condition["condition_id"]},{"host_time_ns",marker["host_time_ns"]},{"conditions",condition},{"marker",marker}});emit();return true;
}
if(name=="edit_scene"){
 if(lifecycle_!="recording"||stop_barrier_||c.at("session_id")!=session_.value("id",json(nullptr))||p.at("record_id")!=session_.value("id",json(nullptr)))throw Error("record_read_only","仅采集中可修改 Label，报告为只读");
 try{session_=storage_.edit_live_scene(session_,p.at("marker_id"),p.at("expected_metadata_revision"),p,now);}catch(const Error&e){if(e.code=="storage_error")storage_failed(e,now);throw;}
 sequence_=number(storage_.watermark(),"sequence");revision_++;response(c,{{"metadata_revision",session_["metadata_revision"]}});emit();return true;
}
 return false;
}
