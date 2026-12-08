#pragma once
// Shared by the HTML curves, label overview and Excel tables.
json report_labels(const json&record){
 auto labels=record.value("_report_markers",json::array());json result=json::array();
 auto origin=number(record,"actual_start_host_ns"),end=number(record,"end_host_ns");
 for(size_t i=0;i<labels.size();++i){auto label=labels[i];if(label.value("kind","scene")!="scene")continue;
  if(!label.contains("interval")){auto from=number(label,"host_time_ns",origin),to=end;if(label.contains("range")){from=perfcat::report::integer(label["range"][0]);to=perfcat::report::integer(label["range"][1]);}else for(size_t j=i+1;j<labels.size();++j)if(labels[j].value("kind","scene")=="scene"){to=number(labels[j],"host_time_ns",end);break;}label["interval"]={{"from_ms",(std::max(from,origin)-origin)/1e6},{"to_ms",(std::max(to,origin)-origin)/1e6}};}
  label["color"]=label_color(label,i+1);
  if(record.contains("_report_available_ranges")){
   const auto lo=origin+static_cast<uint64_t>(label["interval"]["from_ms"].get<double>()*1e6),hi=origin+static_cast<uint64_t>(label["interval"]["to_ms"].get<double>()*1e6);
   for(auto range:perfcat::report::intersection({{lo,hi}},perfcat::report::decode_ranges(record["_report_available_ranges"]))){auto clipped=label;clipped["interval"]={{"from_ms",(range.begin-origin)/1e6},{"to_ms",(range.end-origin)/1e6}};clipped["clipped"]=range.begin!=lo||range.end!=hi;result.push_back(std::move(clipped));}
  }else result.push_back(std::move(label));
 }
 return result;
}
std::pair<double,double> label_report_range(const json&r){
 auto origin=number(r,"actual_start_host_ns"),end=number(r,"end_host_ns");double from=0,to=end>origin?(end-origin)/1e6:0;
 if(r.contains("_report_interval")&&!r["_report_interval"].is_null()){from=std::max(from,r["_report_interval"].value("from_ms",0.0));to=std::min(to,r["_report_interval"].value("to_ms",to));}return {from,to};
}
void label_curve_background(std::ostream&out,const json&r,double domain_ms){
 const auto[from,to]=label_report_range(r);out<<"<g class='label-background' aria-label='Label 时间段'>";
 for(const auto&label:report_labels(r)){const auto&interval=label.at("interval");auto lo=std::max(from,interval.at("from_ms").get<double>()),hi=std::min(to,interval.at("to_ms").get<double>());if(hi<=lo)continue;
  out<<"<rect x='"<<30+950*lo/std::max(1.0,domain_ms)<<"' y='10' width='"<<950*(hi-lo)/std::max(1.0,domain_ms)<<"' height='120' fill='"<<label_color(label)<<"' fill-opacity='.14'><title>"<<html(label.value("name","Label"))<<" · "<<lo/1000<<"–"<<hi/1000<<" 秒</title></rect>";
 }out<<"</g>";
}
void labels_html(std::ostream&out,const json&r,const std::string&title){
 const auto labels=report_labels(r);if(labels.empty())return;const auto[from,to]=label_report_range(r);
 out<<"<section class='report-labels'><h2>"<<html(title)<<"</h2><div style='position:relative;height:32px;background:#f0f3f7;border-radius:4px;overflow:hidden' aria-label='Label 时间带'>";
 for(const auto&label:labels){auto lo=std::max(from,label["interval"]["from_ms"].get<double>()),hi=std::min(to,label["interval"]["to_ms"].get<double>());if(hi<=lo)continue;
  out<<"<span style='position:absolute;top:0;height:32px;left:"<<100*(lo-from)/std::max(1.0,to-from)<<"%;width:"<<100*(hi-lo)/std::max(1.0,to-from)<<"%;background:"<<label_color(label)<<"38;display:flex;align-items:center;justify-content:center;white-space:nowrap;overflow:hidden;color:#23384c' title='"<<html(label.value("name","Label"))<<"'>"<<html(label.value("name","Label"))<<"</span>";
 }out<<"</div><table><tr><th>Label</th><th>颜色</th><th>起点（秒）</th><th>终点（秒）</th><th>时长（秒）</th></tr>";
 for(const auto&label:labels){auto lo=std::max(from,label["interval"]["from_ms"].get<double>()),hi=std::min(to,label["interval"]["to_ms"].get<double>());if(hi<lo)continue;
  out<<"<tr><td>"<<html(label.value("name","Label"))<<"</td><td><span style='display:inline-block;width:12px;height:12px;margin-right:6px;background:"<<label_color(label)<<"'></span>"<<label_color(label)<<"</td><td>"<<lo/1000<<"</td><td>"<<hi/1000<<"</td><td>"<<std::max(0.0,hi-lo)/1000<<"</td></tr>";
 }out<<"</table></section>";
}
void labels_excel(lxw_workbook*book,lxw_format*head,const json&r,const char*sheet_name){
 auto sheet=add_sheet(book,sheet_name);lxw_col_t column=0;for(auto title:{"Label ID","名称","颜色","起点（秒）","终点（秒）","时长（秒）"})text(sheet,0,column++,title,head);
 lxw_row_t row=1;std::map<std::string,lxw_format*>formats;const auto[from,to]=label_report_range(r);
 for(const auto&label:report_labels(r)){auto lo=std::max(from,label["interval"]["from_ms"].get<double>()),hi=std::min(to,label["interval"]["to_ms"].get<double>());if(hi<lo)continue;
  auto color=label_color(label);if(!formats.contains(color)){auto format=workbook_add_format(book);format_set_bg_color(format,static_cast<lxw_color_t>(std::stoul(color.substr(1),nullptr,16)));formats[color]=format;}
  text(sheet,row,0,label.value("id",""));text(sheet,row,1,label.value("name","Label"));text(sheet,row,2,color,formats.at(color));check(worksheet_write_number(sheet,row,3,lo/1000,nullptr));check(worksheet_write_number(sheet,row,4,hi/1000,nullptr));check(worksheet_write_number(sheet,row,5,std::max(0.0,hi-lo)/1000,nullptr));++row;
 }
}
