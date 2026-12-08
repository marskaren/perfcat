// Independent frame blocks can disappear while later classified rows survive.
// Recheck their history against the remaining ordered timestamps; preserve the
// captured evidence in raw samples, and revoke only unprovable classifications.
void recover_tool_jank(Sqlite&db,const json&missing,const Check&check){
 if(missing.empty())return;
 ToolJankClassifier classifier;uint64_t previous=0;std::vector<std::pair<uint64_t,uint64_t>>ranges;
 for(const auto&gap:missing)if(gap.value("table","")=="frames"||gap.value("table","")=="samples")ranges.emplace_back(number(gap,"host_begin_ns"),number(gap,"host_end_ns"));
 Query rows(db.db,"SELECT rowid,timestamp_ns,host_ns,interval_ns,interval_valid,tool_jank_epoch,tool_jank_status,tool_jank,tool_big_jank,condition_id FROM frames ORDER BY timestamp_ns,sequence");
 Query update(db.db,"UPDATE frames SET tool_jank=NULL,tool_big_jank=NULL,tool_jank_status='recovery_dependency_missing',interval_valid=?2 WHERE rowid=?1");
 while(rows.next()){
  check();auto time=static_cast<uint64_t>(sqlite3_column_int64(rows.statement,1)),host=static_cast<uint64_t>(sqlite3_column_int64(rows.statement,2)),delta=static_cast<uint64_t>(sqlite3_column_int64(rows.statement,3));
  const bool continuous=previous&&time>previous&&time-previous==delta&&sqlite3_column_int(rows.statement,4)==1;
  const auto status=rows.text(6);auto result=classifier.push(time,continuous,rows.text(5)+"/"+rows.text(9),status=="condition_boundary",status!="not_applicable");previous=time;
  const bool endpoint_missing=!status.empty()&&status!="not_applicable"&&!continuous&&sqlite3_column_int(rows.statement,4)==1;
  const bool history_missing=status=="classified"&&result["tool_jank_status"]!="classified";
  if(!endpoint_missing&&!history_missing)continue;
  sqlite3_bind_int64(update.statement,1,sqlite3_column_int64(rows.statement,0));sqlite3_bind_int(update.statement,2,continuous?1:0);update.next();sqlite3_reset(update.statement);sqlite3_clear_bindings(update.statement);ranges.emplace_back(host,host+1000000000ULL);
 }
 std::sort(ranges.begin(),ranges.end());std::vector<std::pair<uint64_t,uint64_t>>merged;for(auto span:ranges){span.second+=1500000000ULL;if(!merged.empty()&&span.first<=merged.back().second)merged.back().second=std::max(merged.back().second,span.second);else merged.push_back(span);}
 Query samples(db.db,"SELECT sequence,json FROM samples ORDER BY sequence");Query save(db.db,"UPDATE samples SET json=?2 WHERE sequence=?1");
 Query frame(db.db,"SELECT tool_jank_status,interval_valid FROM frames WHERE sequence=?1 AND timestamp_ns=?2");
 while(samples.next()){
  check();auto sample=json::parse(samples.text(1));auto host=number(sample,"host_timestamp_ns");bool changed=false;auto&raw=sample["raw"];
  if(raw.contains("frames"))for(auto&f:raw["frames"]){
   sqlite3_bind_int64(frame.statement,1,sqlite3_column_int64(samples.statement,0));sqlite3_bind_int64(frame.statement,2,static_cast<int64_t>(number(f,"timestamp_ns")));bool invalid=frame.next()&&frame.text(0)=="recovery_dependency_missing";bool interval_valid=invalid&&sqlite3_column_int(frame.statement,1)==1;sqlite3_reset(frame.statement);sqlite3_clear_bindings(frame.statement);
   if(invalid){json original=json::object();for(auto&key:tool_frame_columns)if(f.contains(key))original[key]=f[key];original["interval_valid"]=f.value("interval_valid",json(nullptr));f["recovery_original_tool_jank"]=original;f["interval_valid"]=interval_valid;for(auto key:{"tool_jank","tool_big_jank"})if(f.contains(key))f[key]=nullptr;f["tool_jank_status"]="recovery_dependency_missing";changed=true;}
  }
  bool affected=std::any_of(merged.begin(),merged.end(),[&](auto span){return host>=span.first&&host<=span.second;});
  if(affected)for(auto id:{"tool_jank","tool_big_jank"})if(sample["metrics"].contains(id)){
   auto&metric=sample["metrics"][id];raw["recovery_original_tool_metrics"][id]=metric;metric["value"]=nullptr;metric["health"]="unknown";metric["reason"]="恢复缺口影响算法历史或完整1秒窗口";metric["window_complete"]=false;metric["display_status"]="source_invalid";metric["details"]=json::array();changed=true;
  }
  if(changed){auto encoded=sample.dump();sqlite3_bind_int64(save.statement,1,sqlite3_column_int64(samples.statement,0));sqlite3_bind_text(save.statement,2,encoded.data(),static_cast<int>(encoded.size()),SQLITE_TRANSIENT);save.next();sqlite3_reset(save.statement);sqlite3_clear_bindings(save.statement);}
 }
}
