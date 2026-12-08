// Native and offline reports consume the same pure frame reducer. SQL supplies
// facts and previous-frame context, never percentiles, rates or aggregate values.
bool selected_frame=false;
for(const auto&metric:r.at("selected_metrics"))if(frame_metric(metric.get<std::string>()))selected_frame=true;
if(selected_frame){
 report::FrameCapabilities capabilities;
 std::unique_ptr<report::FrameSummary> frame_summary;
 const report::Ranges selected=summary_hi>summary_lo?report::Ranges{{summary_lo,summary_hi}}:report::Ranges{};
 auto frame_record=r;
 // Ordinary live reads do not freeze the watermark; exported snapshots do.
 if(!frozen_record)frame_record.erase("persisted_watermark");
 Stmt indexed(d.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='frame_batches'");
 bool has_frames=true;
 if(indexed.step()==SQLITE_ROW&&summary_hi>summary_lo&&limit==0){
  std::lock_guard lock(frame_summary_mutex_);
  const auto key=utf8_path(record_path(r))+"/"+dec(summary_lo)+"/"+r.value("sealed_data_revision","0")+"/"+r.value("frame_time_contract","")+"/"+r.value("analysis_revision","1")+"/"+r.value("statistics_thresholds",json::object()).dump()+"/"+r.value("selected_metrics",json::array()).dump();
  auto watermark=r.contains("persisted_watermark")&&frozen_record?number(r.at("persisted_watermark"),"sequence"):UINT64_MAX;
  if(watermark==UINT64_MAX){Stmt last(d.p,"SELECT COALESCE(MAX(sequence),0) FROM samples");last.step();watermark=sqlite3_column_int64(last.p,0);}
  bool rebuild=!frame_summary_prefix_||frame_summary_prefix_->key!=key||watermark<frame_summary_prefix_->watermark||summary_hi<frame_summary_prefix_->cutoff;
  if(!rebuild){
   Stmt late(d.p,"SELECT 1 FROM frame_batches WHERE sequence>?1 AND sequence<=?2 AND first_host_ns<=?3 LIMIT 1");
   late.bind(1,static_cast<int64_t>(frame_summary_prefix_->watermark));late.bind(2,static_cast<int64_t>(watermark));late.bind(3,static_cast<int64_t>(frame_summary_prefix_->cursor.host));
   rebuild=late.step()==SQLITE_ROW;
  }
  if(rebuild){frame_summary_prefix_=std::make_shared<FrameSummaryPrefix>();frame_summary_prefix_->key=key;}
  auto&prefix=*frame_summary_prefix_;
  auto position=prefix.cursor;
  const FrameReadWindow window{std::max(summary_lo,position.host),summary_hi,&position};
  try{
   auto snapshot_prefix=[&]{
    if(!prefix.summary)prefix.summary.emplace(r,report::Ranges{{summary_lo,UINT64_MAX}},capabilities);
    frame_summary=std::make_unique<report::FrameSummary>(*prefix.summary);frame_summary->bound_end(summary_hi);
   };
   const auto stable_end=r.value("lifecycle","")=="recording"&&std::find(r["selected_metrics"].begin(),r["selected_metrics"].end(),json("system_jank"))!=r["selected_metrics"].end()?summary_hi-std::min<uint64_t>(summary_hi,2000000000ULL):summary_hi;
   has_frames=read_report_frames(d.p,frame_record,[&](const report::FrameFact&frame){
    if(!frame_summary&&std::max(frame.host,frame.upper)<stable_end){
     if(!prefix.summary)prefix.summary.emplace(r,report::Ranges{{summary_lo,UINT64_MAX}},capabilities);
     prefix.summary->add(frame);prefix.cursor.host=position.host;prefix.cursor.device=position.device;prefix.cursor.row=position.row;
    }else{
     if(!frame_summary)snapshot_prefix();
     frame_summary->add(frame);
    }
   },capabilities,checkpoint,&window);
   if(!frame_summary)snapshot_prefix();
   prefix.cursor.segments=std::move(position.segments);prefix.cursor.conditions=std::move(position.conditions);
   prefix.watermark=watermark;prefix.cutoff=summary_hi;
  }catch(...){frame_summary_prefix_.reset();throw;}
 }else{
  has_frames=read_report_frames(d.p,frame_record,[&](const report::FrameFact&frame){
   if(!frame_summary)frame_summary=std::make_unique<report::FrameSummary>(r,selected,capabilities);
   frame_summary->add(frame);
  },capabilities,checkpoint);
 }
 if(has_frames){
  if(!frame_summary)frame_summary=std::make_unique<report::FrameSummary>(r,selected,capabilities);
  frame_summary->finish(result_summary);
 }
}
