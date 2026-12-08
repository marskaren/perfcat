// Boundaries are resolved from the complete record before viewport/export clipping.
static json read_scene_labels(sqlite3*db,const json&r,uint64_t end){
 json labels=json::array();const auto origin=number(r,"actual_start_host_ns");
 if(!origin||end<origin)return labels;
 Stmt q(db,"SELECT json FROM markers WHERE COALESCE(json_extract(json,'$.kind'),'scene')='scene' AND host_ns<=?1 ORDER BY host_ns,rowid LIMIT 1001");
 q.bind(1,static_cast<int64_t>(end));
 while(q.step()==SQLITE_ROW){
  auto label=json::parse(q.str(0));const auto id=label.at("id").get<std::string>();
  // Edits are display metadata: never trust an overlay to change identity/time.
  if(r.contains("marker_overrides")&&r["marker_overrides"].contains(id)){
   const auto&overlay=r["marker_overrides"][id];for(auto key:{"name","note","color"})if(overlay.contains(key))label[key]=overlay[key];
  }
  if(labels.size()==1000)throw Error("label_limit","Label 数量超过1000，请缩小记录规模");
  label["ordinal"]=label.value("ordinal",labels.size()+1);label["color"]=label_color(label,label["ordinal"].get<size_t>());labels.push_back(std::move(label));
 }
 for(size_t i=0;i<labels.size();++i){
  auto&label=labels[i];auto begin=std::clamp(number(label,"host_time_ns"),origin,end);
  auto finish=i+1<labels.size()?std::clamp(number(labels[i+1],"host_time_ns"),begin,end):end;
  label["end_host_ns"]=dec(finish);label["interval"]={{"from_ms",(begin-origin)/1e6},{"to_ms",(finish-origin)/1e6}};
  label["active"]=i+1==labels.size()&&r.value("lifecycle","")=="recording";
  // Condition evidence remains in raw marker events. Label projections only need
  // display metadata; repeating full conditions can overflow the control budget.
  label.erase("conditions");
 }
 return labels;
}

json Storage::edit_live_scene(json r,const std::string&id,const std::string&expected,const json&changes,uint64_t now){
 if(!active_||r.value("id","")!=active_id_||r.value("lifecycle","")!="recording")throw Error("record_read_only","仅采集中可修改 Label，报告为只读");
 if(r.value("metadata_revision","1")!=expected)throw Error("metadata_changed","Label 已更新，请重新打开后编辑");
 for(auto it=changes.begin();it!=changes.end();++it)if(it.key()!="record_id"&&it.key()!="marker_id"&&it.key()!="expected_metadata_revision"&&it.key()!="name"&&it.key()!="color")throw Error("label_field","只能修改 Label 名称和颜色");
 Stmt q(active_,"SELECT json FROM markers WHERE id=?1");q.bind(1,id);if(q.step()!=SQLITE_ROW)throw Error("marker_missing","Label 不存在");
 auto value=json::parse(q.str(0));if(value.value("kind","scene")!="scene")throw Error("not_scene","此标记不是 Label");
 if(r.contains("marker_overrides")&&r["marker_overrides"].contains(id))for(auto key:{"name","color"})if(r["marker_overrides"][id].contains(key))value[key]=r["marker_overrides"][id][key];
 if(changes.contains("name"))value["name"]=validate_label_name(changes.at("name").get<std::string>());
 if(changes.contains("color")){auto color=changes.at("color").get<std::string>();if(!valid_label_color(color))throw Error("label_color","请选择有效的 Label 颜色");value["color"]=color;}
 r["marker_overrides"][id]={{"name",value.at("name")},{"color",label_color(value)}};
 if(r["marker_overrides"].dump().size()>256*1024)throw Error("label_metadata_limit","Label 名称与颜色超过保存预算");
 if(r.contains("current_label")&&r["current_label"].value("id","")==id)r["current_label"]=value;
 r["metadata_revision"]=dec(number(r,"metadata_revision",1)+1);
 json event={{"sequence",dec(number(watermark_,"sequence")+1)},{"host_timestamp_ns",dec(now)},{"device_timestamp_ns",nullptr},{"metrics",json::object()},{"source","core_label_edit_v1"},{"raw",{{"label_edit",{{"id",id},{"name",value.at("name")},{"color",label_color(value)}}}}}};
 append(event,nullptr,&r);r["persisted_watermark"]=watermark_;r["sample_count"]=number(watermark_,"sequence");return r;
}
