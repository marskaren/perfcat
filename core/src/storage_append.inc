void Storage::append(const json&s,const json*marker_row,const json*record_snapshot){
 if(!active_)throw Error("writer_closed","记录已封存");
 const auto sequence=number(s,"sequence");if(sequence!=number(watermark_,"sequence")+1)throw Error("sample_sequence","原始采样必须紧接已确认水位");
 auto block=blocks_->append(sequence,s,watermark_.value("sha256",std::string("")));
 json stamped;
 exec(active_,"BEGIN IMMEDIATE");
 try{
  insert_sample(active_,s);
  {Stmt reference(active_,"INSERT INTO raw_blocks(sequence,relative_path,bytes,sha256,previous_sha256) VALUES(?1,?2,?3,?4,?5)");reference.bind(1,static_cast<int64_t>(sequence));reference.bind(2,block.at("relative_path").get<std::string>());reference.bind(3,static_cast<int64_t>(number(block,"bytes")));reference.bind(4,block.at("sha256").get<std::string>());reference.bind(5,block.at("previous_sha256").get<std::string>());reference.step();}
  {Stmt confirmed(active_,"INSERT INTO committed_watermark(id,sequence,sha256) VALUES(1,?1,?2) ON CONFLICT(id) DO UPDATE SET sequence=excluded.sequence,sha256=excluded.sha256");confirmed.bind(1,static_cast<int64_t>(sequence));confirmed.bind(2,block.at("sha256").get<std::string>());confirmed.step();}
  if(marker_row)marker(*marker_row);
  if(record_snapshot){stamped=*record_snapshot;stamped["sample_count"]=sequence;stamped["persisted_watermark"]={{"sequence",dec(sequence)},{"sha256",block.at("sha256")},{"host_timestamp_ns",s.at("host_timestamp_ns")}};store_meta(active_,stamped);}
  exec(active_,"COMMIT");watermark_={{"sequence",dec(sequence)},{"sha256",block.at("sha256")},{"host_timestamp_ns",s.at("host_timestamp_ns")}};
 }catch(...){sqlite3_exec(active_,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
 if(record_snapshot&&(marker_row||host_now_ns()-last_catalog_ns_>=2000000000ULL||catalog_state(stamped)!=last_catalog_state_))catalog_record(stamped);
}
