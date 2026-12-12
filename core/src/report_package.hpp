#pragma once
#include "perfcat/report_source.hpp"
#include "perfcat/report_comparison.hpp"
#include "perfcat/report_index.hpp"
#include "perfcat/report_projection.hpp"
#include "report_template.hpp"
#include "zlib.h"
// Native-only packaging. The browser reads bounded, verified column blocks.
struct ReportPackage{json initial,rows,metadata,projection,timings;fs::path path;};
void report_write_package(const fs::path&path,perfcat::report::Dataset&data,const std::function<void()>&cancel){
 using namespace perfcat::report;
 std::vector<std::vector<unsigned char>>compressed;json blocks=json::array();uint64_t total=0;
 for(unsigned column=0;column<13;column++){
  cancel();const size_t size=column<7?data.frames.size()*8:column<10?data.frames.size()*4:column==10?data.event_offsets.size()*4:column==11?data.event_utf8.size():data.presentations.size()*8;
  auto*bytes=static_cast<unsigned char*>(data.column(column));
  // Repeated clock/category columns carry identical facts. Store a backward
  // reference only after byte-for-byte equality; expansion remains lossless.
  int alias=-1;for(unsigned previous=0;previous<column;previous++){cancel();if(blocks[previous].at("expanded")==size&&(!size||std::memcmp(bytes,data.column(previous),size)==0)){alias=static_cast<int>(previous);break;}}
  if(alias>=0){blocks.push_back({{"column",column},{"bytes",0},{"expanded",size},{"sha256",blocks[alias].at("sha256")},{"alias_of",alias}});compressed.emplace_back();continue;}
  std::vector<unsigned char>packed;z_stream stream{};if(deflateInit(&stream,3)!=Z_OK)throw Error("report_compression","无法启动报告压缩");
  try{std::array<unsigned char,65536>output;size_t offset=0;int rc=Z_OK;
   while(rc!=Z_STREAM_END){cancel();if(!stream.avail_in&&offset<size){const auto count=std::min<size_t>(65536,size-offset);stream.next_in=bytes+offset;stream.avail_in=static_cast<uInt>(count);offset+=count;}
    stream.next_out=output.data();stream.avail_out=static_cast<uInt>(output.size());rc=deflate(&stream,offset==size?Z_FINISH:Z_NO_FLUSH);if(rc!=Z_OK&&rc!=Z_STREAM_END&&rc!=Z_BUF_ERROR)throw Error("report_compression","报告压缩失败");packed.insert(packed.end(),output.begin(),output.end()-stream.avail_out);
   }deflateEnd(&stream);
  }catch(...){deflateEnd(&stream);throw;}
  total+=packed.size();if(total>256ULL*1024*1024)throw Error("report_budget","压缩分析包超过256MiB预算");
  blocks.push_back({{"column",column},{"bytes",packed.size()},{"expanded",size},{"sha256",sha256(bytes,size)}});compressed.push_back(std::move(packed));
 }
 json counts={{"frames",data.frames.size()},{"events",data.event_offsets.size()-1},{"event_bytes",data.event_utf8.size()},{"presentations",data.presentations.size()}};
 auto header=json{{"format",analysis_version},{"schema","report-columns-v1"},{"codec","deflate"},{"metadata",data.metadata},{"metadata_json",data.metadata.dump()},{"metadata_sha256",sha256(data.metadata.dump())},{"counts",counts},{"blocks",blocks}}.dump();
 if(header.size()>1024*1024||total+header.size()+12>256ULL*1024*1024)throw Error("report_budget","分析包元数据或总长度超过预算");
 std::ofstream out(path,std::ios::binary);out.exceptions(std::ios::badbit|std::ios::failbit);out.write("PCARv1\r\n",8);const auto n=static_cast<uint32_t>(header.size());unsigned char length[4]={static_cast<unsigned char>(n),static_cast<unsigned char>(n>>8),static_cast<unsigned char>(n>>16),static_cast<unsigned char>(n>>24)};out.write(reinterpret_cast<char*>(length),4);out<<header;
 for(const auto&block:compressed){cancel();out.write(reinterpret_cast<const char*>(block.data()),block.size());}out.close();export_sync_file(path);
}
ReportPackage prepare_report_package(const json&record,const fs::path&database,const fs::path&path,const std::function<void()>&cancel,const std::function<void(int)>&progress={}){
 using namespace perfcat::report;json timings=json::object();auto last=host_now_ns();auto phase=[&](const char*name,int percent){auto now=host_now_ns();timings[name]=(now-last)/1e6;last=now;if(progress)progress(percent);};auto data=read_source(database,record,cancel);phase("read_ms",15);
 build_resource_index(*data,cancel);phase("resource_index_ms",40);
 auto calculate=[&](const json&selection){AnalysisTask task(*data,selection);while(!task.step())cancel();cancel();return task.finish();};
 const auto initial=calculate(data->metadata.at("initial_selection"));phase("initial_ms",45);
 auto rows=json::array();const auto all=json{{"selection_version",1},{"record_ref",data->metadata["record_ref"]},{"mode","all"}};
 rows.push_back({{"id","all"},{"name","All · 全程可用并集"},{"result",data->metadata.at("initial_selection").value("mode","")=="all"?initial:calculate(all)}});
 for(const auto&label:data->metadata["labels"]){auto spec=all;spec["mode"]="labels";spec["label_ids"]=json::array({label.at("id")});rows.push_back({{"id",label.at("id")},{"name",label.value("name","Label")},{"result",calculate(spec)}});}
 phase("labels_ms",75);std::vector<json>cached{initial};for(const auto&row:rows)cached.push_back(row.at("result"));cache_label_results(*data,cached,cancel);phase("cache_ms",80);
 data->metadata["initial_selection_hash"]=initial.at("selection_hash");
 json projection=nullptr;
 if(record.contains("_report_selection")){
  projection={{"series",json::object()}};std::vector<std::string>ids;for(const auto&[id,metric]:initial.at("summary").at("metrics").items())ids.push_back(id);
  for(size_t offset=0;offset<ids.size();offset+=64){auto end=std::min(ids.size(),offset+64);std::vector<std::string>batch(ids.begin()+offset,ids.begin()+end);ProjectionTask task(*data,data->metadata.at("initial_selection"),{{"metric_ids",batch},{"pixels",1500}});while(!task.step())cancel();projection["series"].update(task.finish().at("series"));}
 }
 phase("projection_ms",85);report_write_package(path,*data,cancel);phase("package_ms",100);return {initial,rows,data->metadata,projection,timings,path};
}
void report_statistics_excel(lxw_workbook*book,lxw_format*head,const ReportPackage&package,const char*name){
 auto sheet=add_sheet(book,name);lxw_col_t col=0;for(auto title:{"Label ID","名称","统计范围(ns)","时长(ns)","选择身份","指标","均值 / 有效区间累计","有效样本","覆盖率","完整统计JSON"})text(sheet,0,col++,title,head);
 lxw_row_t row=1;auto rows=package.rows;rows.push_back({{"id","initial"},{"name","初始导出选择合计（网页变更不改写Excel）"},{"result",package.initial}});
 for(const auto&entry:rows){const auto&r=entry.at("result");for(auto&[id,m]:r.at("summary").at("metrics").items()){
  text(sheet,row,0,entry.at("id"));text(sheet,row,1,entry.at("name"));text(sheet,row,2,r.at("ranges").dump());text(sheet,row,3,r.at("duration_ns"));text(sheet,row,4,r.at("selection_hash"));text(sheet,row,5,id);
  const auto primary=m.contains("observed_total")?m["observed_total"]:m.value("mean",json(nullptr));if(primary.is_number())check(worksheet_write_number(sheet,row,6,primary.get<double>(),nullptr));if(m.contains("count")&&m["count"].is_number())check(worksheet_write_number(sheet,row,7,m["count"].get<double>(),nullptr));if(m.contains("coverage")&&m["coverage"].is_number())check(worksheet_write_number(sheet,row,8,m["coverage"].get<double>(),nullptr));text(sheet,row++,9,m.dump());
 }}
}
void report_base64(std::ostream&out,const fs::path&path,const std::function<void()>&cancel){
 static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";std::ifstream in(path,std::ios::binary);in.exceptions(std::ios::badbit);std::array<unsigned char,49152>bytes;
 while(in){cancel();in.read(reinterpret_cast<char*>(bytes.data()),bytes.size());const auto n=static_cast<size_t>(in.gcount());std::string encoded;encoded.reserve((n+2)/3*4);for(size_t i=0;i<n;i+=3){const unsigned a=bytes[i],b=i+1<n?bytes[i+1]:0,c=i+2<n?bytes[i+2]:0;encoded+=alphabet[a>>2];encoded+=alphabet[((a&3)<<4)|(b>>4)];encoded+=i+1<n?alphabet[((b&15)<<2)|(c>>6)]:'=';encoded+=i+2<n?alphabet[c&63]:'=';}out<<encoded;}
}
void write_interactive_report(const fs::path&path,const ReportPackage&b,const std::optional<ReportPackage>&a,const std::string&fallback,const std::function<void()>&cancel,const json&comparison_options=json::object()){
 auto html=perfcat_report_template();const std::string marker="<!--REPORT_PACKAGES-->";const auto position=html.find(marker);if(position==std::string::npos)throw Error("report_assets","报告模板缺少数据入口");
 std::ofstream out(path,std::ios::binary|std::ios::trunc);out.exceptions(std::ios::failbit|std::ios::badbit);out<<html.substr(0,position);
 auto embed=[&](const char*id,const fs::path&file){out<<"<script type='application/octet-stream' id='"<<id<<"'>";report_base64(out,file,cancel);out<<"</script>";};
 const bool shared=a&&a->metadata.at("record_ref")==b.metadata.at("record_ref")&&a->metadata.at("available_ranges")==b.metadata.at("available_ranges");
 embed("report-package-a",a?a->path:b.path);if(a&&!shared)embed("report-package-b",b.path);
 if(a){
  std::string safe;
  for(char c:comparison_options.dump())if(c=='<')safe+="\\u003c";else safe+=c;
  out<<"<script type='application/json' id='report-comparison-options'>"<<safe<<"</script>";
 }
 if(shared){auto views=json::array({a->metadata.at("initial_selection"),b.metadata.at("initial_selection")}).dump();std::string escaped;for(char c:views)if(c=='<')escaped+="\\u003c";else escaped+=c;out<<"<script type='application/json' id='report-shared-selections'>"<<escaped<<"</script>";}
 out<<"<noscript>"<<fallback<<"</noscript>"<<html.substr(position+marker.size());out.close();export_sync_file(path);
}
