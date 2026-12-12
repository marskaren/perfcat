bool Coordinator::handle_workspace(const json&c,const std::string&name,const json&p,uint64_t now){
if(name=="cancel_query"){
 auto id=p.at("query_id").get<std::string>();auto found=queries_.find(id);if(found!=queries_.end())found->second->store(true);response(c,{{"cancelled",true}});return true;
}
if(name=="query_timeline"||name=="query_range_summary"||name=="query_label_summaries"){
 auto id=p.at("record_id").get<std::string>();if(record_maintenance_busy(id))throw Error("maintenance_busy","记录维护中，请稍后读取");
 auto frozen=storage_.record(id);if(!session_.is_null()&&session_.value("id","")==id&&active(lifecycle_)){frozen=session_;frozen["end_host_ns"]=dec(now);frozen["persisted_watermark"]=storage_.watermark();}
 for(auto key:{"analysis_revision","metadata_revision","sealed_data_revision"})if(p.contains("expected_revisions")&&p["expected_revisions"].contains(key)&&p["expected_revisions"][key]!=frozen.value(key,json("1")))throw Error("query_revision_changed","记录版本已变化，请刷新后查询");
 auto qid=p.at("query_id").get<std::string>();if(qid.empty()||qid.size()>128)throw Error("query_id","查询标识无效");
 if(pending_.size()>=4)throw Error("busy","查询繁忙，请稍后重试");
 for(auto i=queries_.begin();i!=queries_.end();)if(i->second.use_count()==1)i=queries_.erase(i);else ++i;
 auto cancel=std::make_shared<std::atomic_bool>(false);queries_[qid]=cancel;
 async(c,name,[this,p,frozen,name,cancel,qid]{
  auto checkpoint=[cancel]{if(cancel->load())throw Error("query_cancelled","查询已取消");};checkpoint();
  if(name=="query_label_summaries"||(name=="query_range_summary"&&p.contains("selection"))){
   if(p.contains("interval"))throw Error("selection_interval_conflict","selection 与 interval 不能同时指定");
   auto result=storage_.label_summary(frozen,p.at("selection"),checkpoint);result["request_id"]=qid;result["query_id"]=qid;return result;
  }
  if(name=="query_timeline")return storage_.timeline(frozen,p,checkpoint);
  std::optional<std::pair<double,double>>range;if(p.contains("interval"))range={{p["interval"].at("from_ms").get<double>(),p["interval"].at("to_ms").get<double>()}};
  auto duration=(number(frozen,"end_host_ns")-number(frozen,"actual_start_host_ns"))/1e6;if(range){if(range->first>=duration)throw Error("invalid_range","选区起点已超出记录范围");range->second=std::min(range->second,duration);}
  auto result=storage_.read(frozen.at("id"),0,0,range,&frozen,checkpoint);checkpoint();
  return json{{"summary",result.at("summary")},{"actual_interval",result.at("interval")},{"query_id",qid},{"source_revisions",{{"sealed_data_revision",frozen.value("sealed_data_revision","0")},{"analysis_revision",frozen.value("analysis_revision","1")},{"metadata_revision",frozen.value("metadata_revision","1")},{"watermark",frozen.value("persisted_watermark",json::object())}}}};
 });return true;
}
 return false;
}
