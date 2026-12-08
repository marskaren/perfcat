#pragma once
// Included inside the report worker namespace, using the same streaming XML/
// SQLite helpers and cancellation policy as the main (B) record.
void comparison_excel(lxw_workbook*book,lxw_format*head,const json&comparison,const fs::path&source,const std::function<void()>&cancel,const json&available=nullptr){
  const auto&a=comparison.at("a_record");Database db(source);Query meta(db.p,"SELECT json FROM metadata WHERE id=1");
  if(!meta.next())throw Error("comparison_source","比较A缺少元数据");auto actual=json::parse(meta.text(0));
  for(auto key:{"id","sealed_data_revision"})if(actual.at(key)!=a.at(key))throw Error("comparison_source","比较A封存版本与快照不一致");
  Query integrity(db.p,"PRAGMA quick_check");if(!integrity.next()||integrity.text(0)!="ok")throw Error("comparison_source","比较A数据库校验失败");
  auto overview=add_sheet(book,"A_B比较");std::vector<std::string>heads{"指标","统计量","单位","A","B","B-A","相对差(%)","等级","限制原因","回退门限与判定"};
  for(size_t c=0;c<heads.size();++c)text(overview,0,static_cast<lxw_col_t>(c),heads[c],head);lxw_row_t row=1;
  for(const auto&m:comparison.at("result").at("metrics")){
    lxw_col_t col=0;for(auto key:{"metric_id","statistic","unit","a","b","delta","relative_delta","level","reason","threshold_result"})text(overview,row,col++,scalar(m.value(key,json(nullptr))));++row;
  }
  auto metadata=add_sheet(book,"A元数据");row=0;
  for(auto it=a.begin();it!=a.end();++it){if(it.key()=="data_path"||it.key().starts_with("_report_"))continue;text(metadata,row,0,it.key());text(metadata,row++,1,scalar(it.value()));}
  auto stats=add_sheet(book,"A统计");row=0;
  text(stats,row,0,"指标",head);text(stats,row++,1,"冻结统计JSON",head);
  for(auto it=a.at("_report_summary").at("metrics").begin();it!=a.at("_report_summary").at("metrics").end();++it){text(stats,row,0,it.key());text(stats,row++,1,scalar(it.value()));}
  const auto interval=a.value("_report_interval",json(nullptr));uint64_t lo=0,hi=INT64_MAX;
  if(!interval.is_null()){
    auto from=interval.at("from_ms").get<double>(),to=interval.at("to_ms").get<double>();auto origin=number(a,"actual_start_host_ns");
    if(!std::isfinite(from)||!std::isfinite(to)||from<0||to<=from||to>static_cast<double>(INT64_MAX-origin)/1e6)throw Error("invalid_range","比较A区间无效");
    lo=origin+static_cast<uint64_t>(from*1e6);hi=origin+static_cast<uint64_t>(to*1e6);
  }
  const auto where=!available.is_null()?report_range_where(available,"CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER)","CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER)"):interval.is_null()?std::string():" WHERE host_ns >= "+std::to_string(lo)+" AND host_ns < "+std::to_string(hi);
  auto selected=a.at("selected_metrics").get<std::vector<std::string>>();
  auto has=[&](const char*key){return std::find(selected.begin(),selected.end(),key)!=selected.end();};
  bool frameTable=false,mapped=false;std::set<std::string>frameColumns;
  {Query q(db.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='frames'");frameTable=q.next();}
  if(frameTable){Query q(db.p,"PRAGMA table_info(frames)");while(q.next()){frameColumns.insert(q.text(1));if(q.text(1)=="host_lower_ns")mapped=true;}}
  if((has("fps")||has("frame_interval")||has("slow_frames")||has("long_frames")||has("system_jank")||has("tool_jank")||has("tool_big_jank"))&&!interval.is_null()&&!mapped)throw Error("legacy_frame_time","比较A缺少逐帧区间映射；请选择全程");
  uint64_t part=0,seen=0;lxw_worksheet*sheet=nullptr;row=1;
  Query samples(db.p,("SELECT json FROM samples"+where+" ORDER BY sequence").c_str());
  while(samples.next()){
    if(seen++%128==0)cancel();auto sample=json::parse(samples.text(0));
    if(!sheet||row>=1048576){sheet=add_sheet(book,("A原始_"+std::to_string(++part)).c_str());row=1;lxw_col_t col=0;for(auto key:{"序号","设备时间(ns)","PC接收时间(ns)"})text(sheet,0,col++,key,head);for(auto&id:selected)for(auto key:{".value",".unit",".health",".reason",".source",".details_json"})text(sheet,0,col++,id+key,head);text(sheet,0,col,"原始依赖JSON",head);}
    lxw_col_t col=0;for(auto key:{"sequence","device_timestamp_ns","host_timestamp_ns"})text(sheet,row,col++,scalar(sample.value(key,json(nullptr))));
    for(auto&id:selected){auto m=sample.at("metrics").value(id,json::object());for(auto key:{"value","unit","health","reason","source","details"})text(sheet,row,col++,scalar(m.value(key,json(nullptr))));}
    auto raw=sample.value("raw",json::object());if(frameTable)raw.erase("frames");text(sheet,row++,col,scalar(raw));
  }
  if(frameTable&&(has("fps")||has("frame_interval")||has("slow_frames")||has("long_frames")||has("system_jank")||has("tool_jank")||has("tool_big_jank"))){
    auto sql=std::string("SELECT sequence,host_ns,timestamp_ns,segment,interval_ns,slow")+(mapped?",host_lower_ns,host_upper_ns":",NULL,NULL");for(auto k:{"interval_valid","budget_boundary","condition_id","jank","jank_evidence","tool_jank","tool_big_jank","tool_jank_epoch","tool_jank_status","tool_jank_prev3_sum_ns"})sql+=frameColumns.contains(k)?","+std::string(k):",NULL";sql+=" FROM frames";
    if(!available.is_null())sql+=report_range_where(available,"host_lower_ns","host_upper_ns");else if(!interval.is_null())sql+=" WHERE host_lower_ns >= "+std::to_string(lo)+" AND host_upper_ns < "+std::to_string(hi);sql+=" ORDER BY sequence,timestamp_ns";
    Query frames(db.p,sql.c_str());sheet=nullptr;row=1;part=0;seen=0;
    while(frames.next()){
      if(seen++%4096==0)cancel();if(!sheet||row>=1048576){sheet=add_sheet(book,("A逐帧_"+std::to_string(++part)).c_str());row=1;lxw_col_t col=0;for(auto key:{"序号","PC映射中点(ns)","呈现时间(ns)","分段","PC下界(ns)","PC上界(ns)"})text(sheet,0,col++,key,head);if(has("frame_interval")||has("tool_jank")||has("tool_big_jank"))text(sheet,0,col++,"帧间隔(ns)",head);if(has("slow_frames"))text(sheet,0,col++,"采集时慢帧判定(captured_slow)",head);for(auto k:{"采集时间隔有效性","采集时预算边界","采集时条件ID"})text(sheet,0,col++,k,head);if(has("system_jank"))for(auto k:{"系统Jank分类(空值表示未知)","FrameTimeline原始分类与关联证据"})text(sheet,0,col++,k,head);if(has("tool_jank"))text(sheet,0,col++,"Jank（帧间隔算法）",head);if(has("tool_big_jank"))text(sheet,0,col++,"BigJank（帧间隔算法）",head);if(has("tool_jank")||has("tool_big_jank"))for(auto key:{"算法分段","算法分类状态","前三间隔和(ns)"})text(sheet,0,col++,key,head);}
      std::vector<int>cols{0,1,2,3,6,7};if(has("frame_interval")||has("tool_jank")||has("tool_big_jank"))cols.push_back(4);if(has("slow_frames"))cols.push_back(5);for(int c:{8,9,10})cols.push_back(c);if(has("system_jank"))for(int c:{11,12})cols.push_back(c);if(has("tool_jank"))cols.push_back(13);if(has("tool_big_jank"))cols.push_back(14);if(has("tool_jank")||has("tool_big_jank"))for(int c:{15,16,17})cols.push_back(c);frame_row(sheet,row++,frames.p,cols);
    }
  }
  labels_excel(book,head,a,"A Label 分段");
  auto markers=add_sheet(book,"A场景");row=0;text(markers,row++,0,"冻结场景标记JSON",head);
  if(a.contains("_report_markers")){for(auto&m:a["_report_markers"]){cancel();text(markers,row++,0,scalar(m));}}
  else {Query q(db.p,("SELECT json FROM markers"+where+" ORDER BY host_ns").c_str());while(q.next()){cancel();text(markers,row++,0,q.text(0));}}
}
void comparison_html(std::ostream&out,const json&comparison){
  const auto&a=comparison.at("a_record");out<<"<section><h2>A/B 比较</h2><p>A："<<html(a.value("name",""))<<"；本报告其余曲线与未冠A的原始工作表属于B。A原始数据、场景与冻结统计另见Excel的A开头工作表。差值方向 B − A；仅在可比且配置门限时给出回退判定。</p><table><tr><th>指标</th><th>统计量</th><th>A</th><th>B</th><th>差值</th><th>相对差%</th><th>等级</th><th>原因</th><th>回退门限与判定</th></tr>";
  for(auto&m:comparison.at("result").at("metrics")){out<<"<tr>";for(auto key:{"metric_id","statistic","a","b","delta","relative_delta","level","reason","threshold_result"})out<<"<td>"<<html(m.contains(key)&&!m[key].is_null()?scalar(m[key]):"—")<<"</td>";out<<"</tr>";}out<<"</table><p>A/B身份、各自三类修订、选区、条件与限制均绑定 report_snapshot.json，不随后续编辑改变。</p></section>";
  labels_html(out,a,"A · Label 分段");
  if(a.contains("_report_summary")){bool opened=false;for(auto id:{"tool_jank","tool_big_jank"})if(a["_report_summary"]["metrics"].contains(id)){
   if(!opened){out<<"<details><summary>A：工具 Jank 冻结分母与算法</summary><table><tr><th>指标</th><th>次数</th><th>占比%</th><th>每10分钟率</th><th>E</th><th>V</th><th>算法覆盖%</th><th>可判定时长(ns)</th><th>算法版本</th></tr>";opened=true;}
   const auto&m=a["_report_summary"]["metrics"][id];out<<"<tr><td>"<<html(id)<<"</td>";for(auto key:{"event_count","event_ratio","event_rate_per_10min","eligible_interval_count","valid_interval_count","evaluation_coverage","evaluated_time_ns","algorithm_version"})out<<"<td>"<<html(scalar(m.value(key,json(nullptr))))<<"</td>";out<<"</tr>";
  }if(opened)out<<"</table></details>";}
}
