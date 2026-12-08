// Analysis v2 reads closed raw intervals. Display downsampling is never used here.
if(validity_column&&mapped_columns){
 const auto origin=number(r,"actual_start_host_ns");
 const bool device_time=device_frame_time(r);const auto statistics_version=device_time?frame_analysis_algorithm:"perfcat-analysis-v2";
 struct Moments {size_t n=0;double mean=0,m2=0;void add(double x){++n;auto delta=x-mean;mean+=delta/n;m2+=delta*(x-mean);}} intervals,fps_moments;
 struct Bucket {uint64_t covered=0,last=0;size_t count=0;std::string context;bool mixed=false;};std::map<uint64_t,Bucket>buckets;
 uint64_t eligible_time=0,stutter_time=0,eligible_end=0,stutter_end=0,previous_at=0,previous_delta=0,delta_time=0,delta_duration=0,delta_count=0,small_count=0,small_eligible=0;
 std::string previous_context;
 const auto extra=tool_column?",tool_jank,tool_jank_status,tool_jank_prev3_sum_ns":",NULL,NULL,NULL";
 auto sql=std::string("SELECT host_ns,interval_ns,segment,condition_id,interval_valid,")+(budget_column?"budget_boundary":"0")+extra+",host_lower_ns,host_upper_ns FROM frames WHERE host_ns>=?1 AND host_ns-COALESCE(interval_ns,0)<?2 "+(frozen_record&&r.contains("persisted_watermark")?" AND sequence<="+dec(number(r["persisted_watermark"],"sequence")):"")+" ORDER BY host_ns,timestamp_ns";
 Stmt frames(d.p,sql.c_str());frames.bind(1,static_cast<int64_t>(frame_lo));frames.bind(2,static_cast<int64_t>(frame_hi));
 while(frames.step()==SQLITE_ROW){
  if(checkpoint)checkpoint();auto at=static_cast<uint64_t>(sqlite3_column_int64(frames.p,0)),delta=static_cast<uint64_t>(sqlite3_column_int64(frames.p,1));
  if(at>=frame_lo&&at<frame_hi)buckets[(at-origin)/1000000000ULL].count++;
  bool valid=sqlite3_column_int(frames.p,4)==1&&delta&&delta<=at;
  if(!valid){previous_at=0;previous_context.clear();continue;}
  auto context=frames.str(2)+(device_time?"":"/"+frames.str(3));auto begin=at-delta;
  auto lower=static_cast<uint64_t>(sqlite3_column_int64(frames.p,9)),upper=static_cast<uint64_t>(sqlite3_column_int64(frames.p,10));
  if(lower>=frame_lo&&upper<frame_hi&&lower>=delta&&lower-delta>=frame_lo){
   intervals.add(delta/1e6);
   if(previous_at==begin&&context==previous_context){++delta_time;delta_duration+=delta;if(std::max(delta,previous_delta)-std::min(delta,previous_delta)>100000000ULL)++delta_count;}
   previous_at=at;previous_delta=delta;previous_context=context;
   if(tool_column&&frames.str(7)=="classified"&&sqlite3_column_type(frames.p,8)!=SQLITE_NULL){++small_eligible;auto sum=static_cast<uint64_t>(sqlite3_column_int64(frames.p,8));if(delta<=uint64_t(INT64_MAX)/24&&sum<=uint64_t(INT64_MAX)/2&&3*delta>2*sum&&24*delta>1000000000ULL)++small_count;}
  }
  auto lo=std::max(begin,frame_lo),hi=std::min(at,frame_hi);if(hi<=lo)continue;
  if(tool_column&&frames.str(7)=="classified"&&sqlite3_column_type(frames.p,6)!=SQLITE_NULL){
   if(hi>std::max(lo,eligible_end))eligible_time+=hi-std::max(lo,eligible_end);eligible_end=std::max(eligible_end,hi);
   if(sqlite3_column_int(frames.p,6)){if(hi>std::max(lo,stutter_end))stutter_time+=hi-std::max(lo,stutter_end);stutter_end=std::max(stutter_end,hi);}
  }
  auto first=(lo-origin)/1000000000ULL,last=(hi-1-origin)/1000000000ULL;
  for(auto k=first;k<=last&&k<28800;++k){auto&b=buckets[k];auto a=std::max(lo,origin+k*1000000000ULL),z=std::min(hi,origin+(k+1)*1000000000ULL);if(z>std::max(a,b.last))b.covered+=z-std::max(a,b.last);b.last=std::max(b.last,z);if(b.context.empty())b.context=context;else if(b.context!=context)b.mixed=true;}
 }
 auto&metrics=result_summary["metrics"];
 if(metrics.contains("frame_interval")){
  auto&m=metrics["frame_interval"];m["closed_interval_statistics_count"]=intervals.n;m["variance_ms2"]=intervals.n?json(intervals.m2/intervals.n):json(nullptr);m["stddev_ms"]=intervals.n?json(std::sqrt(intervals.m2/intervals.n)):json(nullptr);m["statistics_algorithm"]=statistics_version;m["delta_event_count"]=delta_time?json(delta_count):json(nullptr);m["delta_comparable_pairs"]=delta_time;m["delta_event_rate_per_hour"]=delta_duration?json(delta_count*3600e9/delta_duration):json(nullptr);
 }
 if(metrics.contains("fps")){
  auto&m=metrics["fps"];m["one_percent_low_fps"]=nullptr;m["one_percent_low_small_sample"]=intervals.n<100;m["one_percent_low_count"]=intervals.n;m["statistics_algorithm"]=statistics_version;
  if(intervals.n){auto count=static_cast<int64_t>(std::ceil(intervals.n*.01));auto sql="SELECT AVG(interval_ns) FROM (SELECT interval_ns FROM frames WHERE "+filter+" AND interval_valid=1 AND "+std::string(budget_column&&!device_time?"budget_boundary=0 AND ":"")+"interval_ns>0 AND host_lower_ns-interval_ns>=?1 ORDER BY interval_ns DESC LIMIT ?3)";Stmt low(d.p,sql.c_str());low.bind(1,static_cast<int64_t>(frame_lo));low.bind(2,static_cast<int64_t>(frame_hi));low.bind(3,count);low.step();auto mean=sqlite3_column_double(low.p,0);if(mean>0)m["one_percent_low_fps"]=1e9/mean;}
  std::vector<double>values;uint64_t previous_bucket=UINT64_MAX,drop_count=0,pairs=0;double previous_fps=0;std::string context;
  double threshold=r.value("statistics_thresholds",json::object()).value("fps_low",55.0);size_t below=0;
  for(auto&[k,b]:buckets){auto begin=origin+k*1000000000ULL,end=begin+1000000000ULL;if(begin<frame_lo||end>frame_hi||b.covered<1000000000ULL||b.mixed){previous_bucket=UINT64_MAX;continue;}auto value=static_cast<double>(b.count);values.push_back(value);fps_moments.add(value);below+=value<threshold;if(previous_bucket!=UINT64_MAX&&previous_bucket+1==k&&context==b.context){++pairs;if(previous_fps-value>8)++drop_count;}previous_bucket=k;previous_fps=value;context=b.context;}
  std::sort(values.begin(),values.end());m["min"]=values.empty()?json(nullptr):json(values.front());m["max"]=values.empty()?json(nullptr):json(values.back());m["fps_bucket_mean"]=values.empty()?json(nullptr):json(fps_moments.mean);m["fps_curve_basis"]="complete_1s_presentation_count";m["captured_sample_count"]=m.value("count",json(0));m["count"]=values.size();m["sample_count_basis"]="complete_one_second_buckets";m["complete_one_second_buckets"]=values.size();m["fps_variance"]=values.empty()?json(nullptr):json(fps_moments.m2/values.size());m["fps_stddev"]=values.empty()?json(nullptr):json(std::sqrt(fps_moments.m2/values.size()));m["fps_median"]=values.empty()?json(nullptr):json(values.size()%2?values[values.size()/2]:(values[values.size()/2-1]+values[values.size()/2])/2);m["fps_med_range"]=nullptr;
  if(!values.empty()){auto q=[&](double p){return values[static_cast<size_t>(std::ceil(values.size()*p))-1];};m["fps_interquartile_range"]=q(.75)-q(.25);m["fps_med_range"]=*fps_med_range(values);m["fps_med_range_definition"]="percentage_of_complete_1s_buckets_within_median_80_to_120_percent_inclusive_v1";}
  m["fps_low_threshold"]=threshold;m["fps_below_threshold_ratio"]=values.empty()?json(nullptr):json(100.0*below/values.size());m["fps_drop_count"]=pairs?json(drop_count):json(nullptr);m["fps_drop_comparable_seconds"]=pairs;m["fps_drop_per_hour"]=pairs?json(drop_count*3600.0/pairs):json(nullptr);m["stability_coverage"]=frame_hi>frame_lo?json(values.size()*1e11/(frame_hi-frame_lo)):json(nullptr);
 }
 if(metrics.contains("tool_jank")){
  auto&m=metrics["tool_jank"];m["stutter_time_ratio"]=eligible_time?json(100.0*stutter_time/eligible_time):json(nullptr);m["stutter_evaluated_time_ns"]=dec(eligible_time);m["stutter_time_ns"]=dec(stutter_time);m["stutter_coverage"]=frame_hi>frame_lo?json(100.0*eligible_time/(frame_hi-frame_lo)):json(nullptr);m["small_jank_count"]=small_eligible?json(small_count):json(nullptr);m["small_jank_eligible_count"]=small_eligible;m["statistics_algorithm"]=statistics_version;
 }
 result_summary["statistics_algorithm"]=statistics_version;
}
