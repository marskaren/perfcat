static void insert_sample(sqlite3*db,const json&s){
  Stmt q(db,"INSERT INTO samples(sequence,host_ns,json) VALUES(?1,?2,?3)");
  q.bind(1,static_cast<int64_t>(number(s,"sequence")));q.bind(2,static_cast<int64_t>(number(s,"host_timestamp_ns")));q.bind(3,s.dump());q.step();
  if(s.contains("raw")&&s["raw"].contains("classified_frame_sequence")){
   const auto&raw=s["raw"];const auto target=static_cast<int64_t>(number(raw,"classified_frame_sequence"));
   Stmt update(db,"UPDATE frames SET jank=?3,jank_evidence=?4 WHERE sequence=?1 AND timestamp_ns=?2 AND jank IS NULL");
   for(auto&[time,evidence]:raw.at("jank_annotations").items()){
    sqlite3_reset(update.p);update.bind(1,target);update.bind(2,static_cast<int64_t>(std::stoull(time)));
    if(evidence.at("jank").is_boolean())update.bind(3,static_cast<int64_t>(evidence.at("jank").get<bool>()));else sqlite3_bind_null(update.p,3);
    update.bind(4,evidence.dump());update.step();
   }
   Stmt dirty(db,"INSERT INTO frame_batches SELECT ?1,begin_ns,end_ns,first_host_ns FROM frame_batches WHERE sequence=?2");
   dirty.bind(1,static_cast<int64_t>(number(s,"sequence")));dirty.bind(2,target);dirty.step();
  }
  if(s.contains("raw")&&s["raw"].contains("frames")){
   Stmt version(db,"PRAGMA user_version");version.step();bool v2=sqlite3_column_int(version.p,0)==2;
   uint64_t begin=UINT64_MAX,end=0,first_host=UINT64_MAX;
   for(auto&f:s["raw"]["frames"]){
    const auto host=number(f,"host_timestamp_ns",number(s,"host_timestamp_ns"));
    const auto delta=number(f,"interval_ns");
    first_host=std::min(first_host,host);
    begin=std::min({begin,host-std::min(host,delta),number(f,"host_lower_ns",number(s,"host_timestamp_ns"))});
    end=std::max({end,host,number(f,"host_upper_ns",number(s,"host_timestamp_ns"))});
    Stmt frame(db,v2?"INSERT INTO frames(sequence,host_ns,timestamp_ns,interval_ns,slow,segment,host_lower_ns,host_upper_ns,interval_valid,budget_boundary,condition_id,jank,jank_evidence,tool_jank,tool_big_jank,tool_jank_epoch,tool_jank_status,tool_jank_prev3_sum_ns) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18)":"INSERT INTO frames(sequence,host_ns,timestamp_ns,interval_ns,slow,segment,host_lower_ns,host_upper_ns,interval_valid,budget_boundary,condition_id,jank,jank_evidence) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13)");
    frame.bind(1,static_cast<int64_t>(number(s,"sequence")));frame.bind(2,static_cast<int64_t>(number(f,"host_timestamp_ns",number(s,"host_timestamp_ns"))));
    frame.bind(3,static_cast<int64_t>(number(f,"timestamp_ns")));
    if(!f.contains("interval_ns")||f["interval_ns"].is_null())sqlite3_bind_null(frame.p,4);else frame.bind(4,static_cast<int64_t>(number(f,"interval_ns")));
    if(!f.contains("slow")||f["slow"].is_null())sqlite3_bind_null(frame.p,5);else frame.bind(5,f["slow"].get<bool>()?int64_t(1):int64_t(0));
    frame.bind(6,f.value("segment","0"));frame.bind(7,static_cast<int64_t>(number(f,"host_lower_ns",number(s,"host_timestamp_ns"))));frame.bind(8,static_cast<int64_t>(number(f,"host_upper_ns",number(s,"host_timestamp_ns"))));frame.bind(9,f.value("interval_valid",false)?int64_t(1):int64_t(0));frame.bind(10,f.value("budget_boundary",false)?int64_t(1):int64_t(0));frame.bind(11,f.value("condition_id",""));
    if(f.contains("jank")&&f["jank"].is_boolean())frame.bind(12,int64_t(f["jank"].get<bool>()?1:0));else sqlite3_bind_null(frame.p,12);
    if(f.contains("jank_evidence"))frame.bind(13,f["jank_evidence"].dump());else sqlite3_bind_null(frame.p,13);
    if(v2){for(auto [key,column]:std::vector<std::pair<std::string,int>>{{"tool_jank",14},{"tool_big_jank",15}})if(f.contains(key)&&f[key].is_boolean())frame.bind(column,int64_t(f[key].get<bool>()));else sqlite3_bind_null(frame.p,column);
    for(auto [key,column]:std::vector<std::pair<std::string,int>>{{"tool_jank_epoch",16},{"tool_jank_status",17}})if(f.contains(key)&&f[key].is_string())frame.bind(column,f[key].get<std::string>());else sqlite3_bind_null(frame.p,column);
    if(f.contains("tool_jank_prev3_sum_ns")&&!f["tool_jank_prev3_sum_ns"].is_null())frame.bind(18,static_cast<int64_t>(number(f,"tool_jank_prev3_sum_ns")));else sqlite3_bind_null(frame.p,18);}frame.step();
   }
   if(first_host!=UINT64_MAX){
    Stmt batch(db,"INSERT INTO frame_batches(sequence,begin_ns,end_ns,first_host_ns) VALUES(?1,?2,?3,?4)");
    batch.bind(1,static_cast<int64_t>(number(s,"sequence")));batch.bind(2,static_cast<int64_t>(begin));
    batch.bind(3,static_cast<int64_t>(end));batch.bind(4,static_cast<int64_t>(first_host));batch.step();
   }
  }

}
