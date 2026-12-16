#include "perfcat/component_contract.hpp"
#include "perfcat/scene_labels.hpp"
#include <iostream>
#include "perfcat/export_jobs.hpp"
#include "perfcat/archive_jobs.hpp"
#include "perfcat/components.hpp"
#include "perfcat/frame_projection.hpp"
#include "perfcat/report_source.hpp"
#include "perfcat/report_comparison.hpp"
#include "perfcat/report_index.hpp"
#include "perfcat/report_projection.hpp"
#include "sqlite3.h"
#include "xlsxwriter.h"
#include "unzip.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <sstream>
#include <set>
#include <thread>
#include <future>
#include <atomic>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#include "iowin32.h"
#else
#include <sys/resource.h>
#endif

using namespace perfcat;
#include "export_xml.hpp"
namespace {
struct Database { sqlite3*p{};Database(const fs::path&path){if(sqlite3_open_v2(utf8_path(path).c_str(),&p,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)throw Error("export_source","无法读取已封存记录");sqlite3_busy_timeout(p,1000);if(sqlite3_exec(p,"PRAGMA temp_store=MEMORY;PRAGMA cache_size=-32768;PRAGMA mmap_size=1073741824;",nullptr,nullptr,nullptr)!=SQLITE_OK)throw Error("export_source","无法初始化只读导出缓存");}~Database(){sqlite3_close(p);} };
struct Query {sqlite3_stmt*p{};sqlite3*db;Query(sqlite3*d,const char*sql):db(d){if(sqlite3_prepare_v2(d,sql,-1,&p,nullptr)!=SQLITE_OK)throw Error("export_source",sqlite3_errmsg(d));}~Query(){sqlite3_finalize(p);}bool next(){int rc=sqlite3_step(p);if(rc==SQLITE_ROW)return true;if(rc!=SQLITE_DONE)throw Error("export_source",sqlite3_errmsg(db));return false;}std::string text(int col){auto v=sqlite3_column_text(p,col);return v?reinterpret_cast<const char*>(v):"";} };
std::string html(const std::string&s){std::string o;for(char c:s)switch(c){case '&':o+="&amp;";break;case '<':o+="&lt;";break;case '>':o+="&gt;";break;case '"':o+="&quot;";break;case '\'':o+="&#39;";break;default:o+=c;}return o;}
std::string scalar(const json&v){return v.is_string()?v.get<std::string>():v.is_null()?"":v.dump();}
void check(lxw_error error){if(error!=LXW_NO_ERROR)throw Error("xlsx_error",lxw_strerror(error));}
void long_cell(lxw_worksheet*,lxw_row_t,lxw_col_t,const std::string&,lxw_format*);
void text(lxw_worksheet*s,lxw_row_t row,lxw_col_t col,const std::string&v,lxw_format*f=nullptr){if(v.size()>32767){long_cell(s,row,col,v,f);return;}check(worksheet_write_string(s,row,col,v.c_str(),f));}
lxw_worksheet* add_sheet(lxw_workbook*book,const char*name){auto*s=workbook_add_worksheet(book,name);if(!s)throw Error("xlsx_error","无法创建工作表");check(worksheet_set_column(s,0,0,30,nullptr));check(worksheet_set_column(s,1,100,22,nullptr));check(worksheet_set_row(s,0,30,nullptr));worksheet_freeze_panes(s,1,0);return s;}
void validate_zip(const fs::path&path,const std::function<void()>&checkpoint={}){
#ifdef _WIN32
  zlib_filefunc64_def callbacks{};fill_win32_filefunc64W(&callbacks);
  unzFile z=unzOpen2_64(path.c_str(),&callbacks);
#else
  unzFile z=unzOpen64(utf8_path(path).c_str());
#endif
  if(!z)throw Error("xlsx_validation","Excel ZIP无法打开");
  try {std::set<std::string> names;int rc=unzGoToFirstFile(z);std::vector<char>buffer(65536);
    while(rc==UNZ_OK){unz_file_info64 info{};char filename[512]{};
      if(unzGetCurrentFileInfo64(z,&info,filename,sizeof filename,nullptr,0,nullptr,0)!=UNZ_OK||info.size_filename>=sizeof filename)throw Error("xlsx_validation","Excel ZIP索引无效");
      std::string name(filename);if(!names.insert(name).second)throw Error("xlsx_validation","Excel ZIP包含重复部件");
      if(unzOpenCurrentFile(z)!=UNZ_OK)throw Error("xlsx_validation","Excel ZIP条目无法打开");
      try {
#ifdef _WIN32
        if(name.ends_with(".xml")||name.ends_with(".rels"))validate_open_xml(z,name,checkpoint);
#endif
        int n;while((n=unzReadCurrentFile(z,buffer.data(),static_cast<unsigned>(buffer.size())))>0){if(checkpoint)checkpoint();}if(n<0)throw Error("xlsx_validation","Excel ZIP条目读取失败");
      }catch(...){unzCloseCurrentFile(z);throw;}
      if(unzCloseCurrentFile(z)!=UNZ_OK)throw Error("xlsx_validation","Excel ZIP CRC校验失败");rc=unzGoToNextFile(z);
    }
    for(const auto*required:{"[Content_Types].xml","xl/workbook.xml","_rels/.rels","xl/_rels/workbook.xml.rels"})if(!names.contains(required))throw Error("xlsx_validation","Excel缺少工作簿结构");
    if(rc!=UNZ_END_OF_LIST_OF_FILE)throw Error("xlsx_validation","Excel ZIP目录不完整");unzClose(z);
  }catch(...){unzClose(z);throw;}
}
#include "export_plot.hpp"
struct WorkbookOwner{lxw_workbook*p{};~WorkbookOwner(){if(p)workbook_close(p);}void close(){auto*w=p;p=nullptr;check(workbook_close(w));}};
struct LongCells;
LongCells* long_cells=nullptr;
struct LongCells {
 lxw_workbook*book;lxw_worksheet*sheet=nullptr;lxw_row_t row=1;uint64_t part=0,id=0;
 explicit LongCells(lxw_workbook*b):book(b){long_cells=this;}
 ~LongCells(){long_cells=nullptr;}
 void write(lxw_worksheet*source,lxw_row_t source_row,lxw_col_t source_col,const std::string&value,lxw_format*format){
  auto key=++id;uint64_t chunk=0;
  for(size_t offset=0;offset<value.size();){
   if(!sheet||row>=1048576){auto name="长文本_"+std::to_string(++part);sheet=add_sheet(book,name.c_str());row=1;lxw_col_t col=0;for(auto header:{"条目ID","来源表","来源行","来源列","分片序号","UTF-8原文（按序拼接）","原文字节数"})text(sheet,0,col++,header);}
   auto end=std::min(value.size(),offset+30000);while(end<value.size()&&end>offset&&(static_cast<unsigned char>(value[end])&0xc0)==0x80)--end;
   if(end==offset)throw Error("xlsx_utf8","原始文本包含无效UTF-8边界");
   text(sheet,row,0,dec(key));text(sheet,row,1,source->name);text(sheet,row,2,dec(source_row+1));text(sheet,row,3,dec(source_col+1));text(sheet,row,4,dec(++chunk));text(sheet,row,5,value.substr(offset,end-offset));text(sheet,row,6,dec(value.size()));++row;offset=end;
  }
  text(source,source_row,source_col,"完整内容见长文本工作表，条目ID="+dec(key)+"，按分片序号拼接（"+dec(chunk)+"片；未截断）",format);
 }
};
void long_cell(lxw_worksheet*s,lxw_row_t row,lxw_col_t col,const std::string&value,lxw_format*format){if(!long_cells)throw Error("xlsx_cell","长文本工作表未初始化");long_cells->write(s,row,col,value,format);}
#include "report_labels.hpp"
#include "report_raw_ranges.hpp"
#include "export_frame_rows.hpp"
#include "export_comparison.hpp"
#include "report_package.hpp"

int run(const fs::path&jobfile){
  auto job=export_read_json(jobfile);auto jobdir=jobfile.parent_path();auto id=job.at("id").get<std::string>();
  auto snapshot_path=from_utf8(job.at("snapshot_path"));if(sha256_file(snapshot_path)!=job.at("snapshot_sha256").get<std::string>())throw Error("snapshot_changed","报告快照校验失败");
  auto frozen=export_read_json(snapshot_path);auto record=frozen.at("record");
  if(record.value("lifecycle","")!="ended"||number(record,"sealed_data_revision")==0)throw Error("not_sealed","导出只接受已封存记录");
  auto stage=from_utf8(job.at("staging_dir"));auto final=from_utf8(job.at("final_dir"));auto output=from_utf8(job.at("output_dir"));
  auto folder=job.value("folder_name","perfcat-"+id);auto folder_path=from_utf8(folder);
  if(folder_path.has_parent_path()||!folder.ends_with(id)||stage.parent_path()!=output||final.parent_path()!=output||stage.filename()!=from_utf8(".perfcat-export-"+id)||final.filename()!=folder_path)throw Error("export_ownership","导出路径身份校验失败");
  if(fs::exists(final)){
    auto manifest=export_read_json(final/"manifest.json");if(manifest.value("job_id","")!=id||manifest.value("snapshot_sha256","")!=job.at("snapshot_sha256").get<std::string>()||manifest.value("status","")!="complete")throw Error("export_exists","现有发布目录身份或快照不匹配");
    std::set<std::string> expected{"report.html","raw.xlsx","report_snapshot.json","analysis.pcr","label_statistics.json"};if(record.contains("_comparison"))expected.insert("analysis-a.pcr");for(auto&file:record.value("_report_attachment_files",json::array())){auto name=file.at("path").get<std::string>();archive_path_key(name,final);expected.insert(name);}
    for(auto&file:manifest.at("files")){auto name=file.at("path").get<std::string>();if(expected.erase(name)!=1)throw Error("manifest_path","报告清单文件重复或不在预期集合内");auto path=final/from_utf8(name);if(!fs::is_regular_file(path)||fs::is_symlink(path)||fs::file_size(path)!=file.at("bytes").get<uint64_t>()||sha256_file(path)!=file.at("sha256").get<std::string>())throw Error("export_corrupt","已发布文件校验失败，未误报成功");}
    if(!expected.empty()||sha256_file(final/"report_snapshot.json")!=job.at("snapshot_sha256").get<std::string>())throw Error("export_corrupt","已发布文件集合或冻结快照校验失败");
    validate_zip(final/"raw.xlsx");export_write_json(jobdir/"result.json",{{"status","succeeded"},{"recovered",true}});return 0;
  }
  if(fs::exists(stage)&&fs::is_symlink(stage))throw Error("export_ownership","暂存目录不能是链接");
  fs::create_directories(stage);fs::create_directories(stage/"tmp");
  std::atomic<uint64_t> last_cancel_check{0};
  auto cancel=[&]{
    const auto now=host_now_ns(),last=last_cancel_check.load();if(last&&now-last<20'000'000ULL)return;last_cancel_check=now;
    auto cancelled=[&]{if(fs::exists(jobdir/"cancel.json"))throw Error("cancelled","导出已取消，源记录已保留");};cancelled();
    bool announced=false;while(fs::exists(jobdir/"hold.json")){
      cancelled();if(!announced){auto progress=fs::exists(jobdir/"progress.json")?export_read_json(jobdir/"progress.json"):json::object();progress["status"]="waiting_resources";progress["reason"]="优先保证当前测试，导出等待中";export_write_json(jobdir/"progress.json",progress);announced=true;}
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  };
  auto progress=[&](const std::string&status,int percent,const std::string&hs,const std::string&xs){cancel();export_write_json(jobdir/"progress.json",{{"status",status},{"progress",percent},{"html_status",hs},{"xlsx_status",xs}});};
  cancel();Database db(from_utf8(job.at("source_database")));Query meta(db.p,"SELECT json FROM metadata WHERE id=1");if(!meta.next())throw Error("source_missing","缺少封存记录元数据");auto actual=json::parse(meta.text(0));
  for(const char*key:{"id","sealed_data_revision"})if(actual.at(key)!=record.at(key))throw Error("source_changed","源记录数据版本与冻结报告不一致");
  Query integrity(db.p,"PRAGMA quick_check");if(!integrity.next()||integrity.text(0)!="ok")throw Error("source_corrupt","源记录完整性校验失败");
  uint64_t rangeBegin=0,rangeEnd=INT64_MAX;
  const auto reportInterval=record.value("_report_interval",json(nullptr));
  if(!reportInterval.is_null()){
    auto begin=reportInterval.at("from_ms").get<double>(),end=reportInterval.at("to_ms").get<double>();
    auto start=number(record,"actual_start_host_ns");
    if(!std::isfinite(begin)||!std::isfinite(end)||begin<0||end<=begin||end>(static_cast<double>(INT64_MAX-start)/1e6))throw Error("invalid_range","冻结报告区间无效");
    rangeBegin=start+static_cast<uint64_t>(begin*1e6);rangeEnd=start+static_cast<uint64_t>(end*1e6);
  }
  auto sampleWhere=reportInterval.is_null()?std::string():" WHERE host_ns >= "+std::to_string(rangeBegin)+" AND host_ns < "+std::to_string(rangeEnd);
  auto selected=record.at("selected_metrics").get<std::vector<std::string>>();if(selected.empty()||selected.size()>100)throw Error("invalid_metrics","所选指标集合无效");
  auto summary=record.value("_report_summary",json::object());if(!summary.contains("metrics"))throw Error("summary_missing","报告缺少Core冻结统计结果");
  const auto displayed=summary_metric_ids(summary,selected);
  progress("generating",5,"preparing_analysis","pending");
  std::mutex preparation_progress_mutex;int side_a_progress=0,side_b_progress=0;const bool comparison_package=record.contains("_comparison");
  auto package_progress=[&](bool side_a,int percent){std::lock_guard lock(preparation_progress_mutex);(side_a?side_a_progress:side_b_progress)=percent;progress("generating",5+30*(side_a_progress+side_b_progress)/(comparison_package?200:100),"preparing_analysis","pending");};
  std::future<ReportPackage> a_package;if(comparison_package)a_package=std::async(std::launch::async,[&]{return prepare_report_package(record["_comparison"]["a_record"],from_utf8(job.at("source_database_a")),stage/"analysis-a.pcr",cancel,[&](int value){package_progress(true,value);});});
  auto report_b=prepare_report_package(record,from_utf8(job.at("source_database")),stage/"analysis.pcr",cancel,[&](int value){package_progress(false,value);});
  std::optional<ReportPackage> report_a;
  if(comparison_package)report_a=a_package.get();
  record["_report_available_ranges"]=report_b.metadata.at("available_ranges");if(report_a)record["_comparison"]["a_record"]["_report_available_ranges"]=report_a->metadata.at("available_ranges");
  const bool selectedOnly=record.value("_report_selected_only",false);
  if(selectedOnly)sampleWhere=report_range_where(report_b.metadata.at("available_ranges"),"CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER)","CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER)");
  Query countQuery(db.p,("SELECT COUNT(*) FROM samples"+sampleWhere).c_str());countQuery.next();auto total=static_cast<uint64_t>(sqlite3_column_int64(countQuery.p,0));
  export_write_json(stage/"label_statistics.json",{{"format","perfcat-label-statistics-v1"},{"snapshot_sha256",job.at("snapshot_sha256")},{"b",{{"initial",report_b.initial},{"rows",report_b.rows}}},{"a",report_a?json{{"initial",report_a->initial},{"rows",report_a->rows}}:json(nullptr)}});
  const auto xlsxpath=stage/"raw.xlsx";std::string xlsxname=utf8_path(xlsxpath),tmpdir=utf8_path(stage/"tmp");
  lxw_workbook_options options{};options.constant_memory=LXW_TRUE;options.tmpdir=tmpdir.c_str();options.use_zip64=LXW_TRUE;
  WorkbookOwner book{workbook_new_opt(xlsxname.c_str(),&options)};if(!book.p)throw Error("xlsx_error","无法创建Excel文件");
  LongCells overflow(book.p);
  auto head=workbook_add_format(book.p);format_set_bold(head);format_set_bg_color(head,0xE5EFF6);format_set_text_wrap(head);auto numberFormat=workbook_add_format(book.p);format_set_num_format(numberFormat,"0.000000");
  if(record.contains("_comparison"))comparison_excel(book.p,head,record.at("_comparison"),from_utf8(job.at("source_database_a").get<std::string>()),cancel,record["_comparison"]["a_record"].value("_report_selected_only",false)?report_a->metadata.at("available_ranges"):json(nullptr));
  auto m=add_sheet(book.p,"元数据");if(!m)throw Error("xlsx_error","无法创建元数据工作表");check(worksheet_set_column(m,0,0,30,nullptr));check(worksheet_set_column(m,1,1,85,nullptr));
  text(m,0,0,"字段",head);text(m,0,1,"值",head);lxw_row_t mr=1;auto displayrecord=record;displayrecord.erase("_report_summary");displayrecord.erase("_report_markers");displayrecord.erase("_comparison");displayrecord.erase("data_path");
  for(auto it=displayrecord.begin();it!=displayrecord.end();++it){text(m,mr,0,it.key());text(m,mr++,1,scalar(it.value()));}text(m,mr,0,"snapshot_sha256");text(m,mr++,1,job.at("snapshot_sha256").get<std::string>());
  auto ss=add_sheet(book.p,"统计");for(lxw_col_t c=0;c<26;c++)text(ss,0,c,std::vector<std::string>{"指标","均值","最小","最大","有效样本数","单位","P95","P99","慢帧数","慢帧占比","长帧数","长帧占比","覆盖率","有效时长(ns)","适用时长(ns)","系统Jank数","系统Jank占比(%)","系统Jank分类覆盖率(%)","工具Jank次数","工具Jank占比(%)","工具Jank每10分钟率","可判定间隔E","有效间隔V","算法可判定覆盖率(%)","可判定时长(ns)","工具算法版本"}[c],head);lxw_row_t sr=1;
  for(auto&idmetric:displayed){auto v=summary.at("metrics").value(idmetric,json::object());text(ss,sr,0,idmetric);for(lxw_col_t c=1;c<=3;c++){auto k=std::vector<const char*>{"mean","min","max"}[c-1];if(v.contains(k)&&v[k].is_number())check(worksheet_write_number(ss,sr,c,v[k].get<double>(),numberFormat));}text(ss,sr,4,scalar(v.value("count",json(0))));text(ss,sr,5,v.value("unit",""));lxw_col_t sc=6;for(auto key:{"p95_ms","p99_ms","slow_count","slow_ratio","long_count","long_ratio","coverage","effective_time_ns","applicable_time_ns","jank_count","jank_ratio","classification_coverage","event_count","event_ratio","event_rate_per_10min","eligible_interval_count","valid_interval_count","evaluation_coverage","evaluated_time_ns","algorithm_version"})text(ss,sr,sc++,scalar(v.value(key,json(nullptr))));sr++;}
#include "report_statistics.inc"
#include "report_attachments_excel.inc"
  auto qualitySheet=add_sheet(book.p,"质量审计");lxw_col_t qc=0;
  for(auto label:{"指标","适用时长(ns)","有效时长(ns)","不适用时长(ns)","未知时长(ns)","缺失时长(ns)","覆盖率(%)","未知来源缺失","时钟映射有效","冻结质量JSON"})text(qualitySheet,0,qc++,label,head);
  lxw_row_t qr=1;for(auto&idmetric:displayed){auto v=summary.at("metrics").value(idmetric,json::object());auto q=v.value("quality",v);text(qualitySheet,qr,0,idmetric);qc=1;for(auto key:{"applicable_time_ns","effective_time_ns","not_applicable_time_ns","unknown_time_ns","missing_time_ns","coverage","unknown_loss","clock_mapping_valid"})text(qualitySheet,qr,qc++,scalar(q.value(key,json(nullptr))));text(qualitySheet,qr++,qc,scalar(q));}
  auto index=add_sheet(book.p,"索引");text(index,0,0,"分表",head);text(index,0,1,"起始原始序号",head);text(index,0,2,"说明",head);
  auto newSheet=[&](uint64_t part,const std::string&first){auto name="原始采样_"+std::to_string(part);auto sheet=add_sheet(book.p,name.c_str());if(!sheet)throw Error("xlsx_error","无法创建原始采样工作表");text(index,static_cast<lxw_row_t>(part),0,name);text(index,static_cast<lxw_row_t>(part),1,first);text(index,static_cast<lxw_row_t>(part),2,"每表最多1048575条记录；纳秒与64位整数以文本保存");std::vector<std::string> headers={"序号","设备时间(ns)","PC观测时间(ns)"};for(auto&metric:displayed)for(auto&s:{".value",".unit",".health",".reason",".source",".details_json"})headers.push_back(metric+s);headers.push_back("原始依赖JSON");for(size_t col=0;col<headers.size();col++)text(sheet,0,static_cast<lxw_col_t>(col),headers[col],head);worksheet_freeze_panes(sheet,1,3);return sheet;};
  lxw_worksheet*raw=nullptr;uint64_t part=0,seen=0;lxw_row_t row=1;std::map<std::string,std::vector<DisplayPoint>>plot;uint64_t stride=std::max<uint64_t>(1,(total+1499)/1500);std::map<std::string,DisplayBucket>buckets;std::map<std::string,json>latestDetails;
  const auto hasMetric=[&](const char* key){return std::find(selected.begin(),selected.end(),key)!=selected.end();};
  const bool frameSelected=hasMetric("fps")||hasMetric("frame_interval")||hasMetric("slow_frames")||hasMetric("long_frames")||hasMetric("system_jank")||hasMetric("tool_jank")||hasMetric("tool_big_jank");
  bool frameTable=false,frameMapped=false;std::set<std::string>frameColumns;
  {Query tables(db.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='frames'");frameTable=tables.next();}
  if(frameTable){Query columns(db.p,"PRAGMA table_info(frames)");while(columns.next()){frameColumns.insert(columns.text(1));if(columns.text(1)=="host_lower_ns")frameMapped=true;}}
  if(frameSelected&&(!reportInterval.is_null()||selectedOnly)&&!frameMapped)throw Error("legacy_frame_time","此记录缺少逐帧时钟映射，不能导出精确帧区间；请选择全程");
  lxw_worksheet*frames=nullptr;lxw_row_t fr=1;uint64_t framePart=0,frameCount=0;
  auto prepareFrameSheet=[&](){
    if(!frames||fr>=1048576){auto name="逐帧明细_"+std::to_string(++framePart);frames=add_sheet(book.p,name.c_str());if(!frames)throw Error("xlsx_error","无法创建逐帧工作表");fr=1;std::vector<std::string> h{"采样序号",device_frame_time(record)?"设备分析时间(ns)":"PC映射中点(ns)","呈现时间(ns)","来源分段","PC映射下界(ns)","PC映射上界(ns)"};if(hasMetric("frame_interval")||hasMetric("tool_jank")||hasMetric("tool_big_jank"))h.push_back("显示帧间隔(ns)");if(hasMetric("slow_frames"))h.push_back("采集时工具慢帧判定(captured_slow)");for(auto k:{"采集时间隔有效性","采集时预算边界","采集时条件ID"})h.push_back(k);if(hasMetric("system_jank")){h.push_back("系统Jank分类(空值表示未知)");h.push_back("FrameTimeline原始分类与关联证据");}if(hasMetric("tool_jank"))h.push_back("Jank（帧间隔算法）");if(hasMetric("tool_big_jank"))h.push_back("BigJank（帧间隔算法）");if(hasMetric("tool_jank")||hasMetric("tool_big_jank"))for(auto k:{"算法分段","算法分类状态","前三间隔和(ns)"})h.push_back(k);for(size_t c=0;c<h.size();++c)text(frames,0,static_cast<lxw_col_t>(c),h[c],head);worksheet_freeze_panes(frames,1,0);}
  };
  auto writeFrame=[&](const json&frame,const json&sample){prepareFrameSheet();
    text(frames,fr,0,scalar(sample.at("sequence")));text(frames,fr,1,scalar(sample.at("host_timestamp_ns")));text(frames,fr,2,scalar(frame.value("timestamp_ns",json(nullptr))));text(frames,fr,3,scalar(frame.value("segment",json(nullptr))));text(frames,fr,4,scalar(frame.value("host_lower_ns",json(nullptr))));text(frames,fr,5,scalar(frame.value("host_upper_ns",json(nullptr))));lxw_col_t fc=6;if(hasMetric("frame_interval")||hasMetric("tool_jank")||hasMetric("tool_big_jank"))text(frames,fr,fc++,scalar(frame.value("interval_ns",json(nullptr))));if(hasMetric("slow_frames"))text(frames,fr,fc++,scalar(frame.value("slow",json(nullptr))));for(auto k:{"interval_valid","budget_boundary","condition_id"})text(frames,fr,fc++,scalar(frame.value(k,json(nullptr))));if(hasMetric("system_jank")){text(frames,fr,fc++,scalar(frame.value("jank",json(nullptr))));text(frames,fr,fc++,scalar(frame.value("jank_evidence",json(nullptr))));}for(auto k:{"tool_jank","tool_big_jank"})if(hasMetric(k))text(frames,fr,fc++,scalar(frame.value(k,json(nullptr))));if(hasMetric("tool_jank")||hasMetric("tool_big_jank"))for(auto k:{"tool_jank_epoch","tool_jank_status","tool_jank_prev3_sum_ns"})text(frames,fr,fc++,scalar(frame.value(k,json(nullptr))));++fr;++frameCount;
  };
  auto start=number(record,"actual_start_host_ns");bool sample_host_column=false;{Query columns(db.p,"PRAGMA table_info(samples)");while(columns.next())sample_host_column|=columns.text(1)=="host_ns";}
  Query samples(db.p,("SELECT json FROM samples"+sampleWhere+(sample_host_column?" ORDER BY host_ns,sequence":" ORDER BY CAST(json_extract(json,'$.host_timestamp_ns') AS INTEGER),sequence")).c_str());
  while(samples.next()){
      if(seen%128==0){cancel();progress("generating",static_cast<int>(35+40.0*seen/std::max<uint64_t>(1,total)),"pending","generating");}
    auto sample=json::parse(samples.text(0));if(!raw||row>=1048576){part++;row=1;raw=newSheet(part,scalar(sample.at("sequence")));}
    text(raw,row,0,scalar(sample.at("sequence")));text(raw,row,1,scalar(sample.value("device_timestamp_ns",json(nullptr))));text(raw,row,2,scalar(sample.at("host_timestamp_ns")));
    auto expanded=expanded_metrics(sample.at("metrics"));
    for(auto&metric:displayed){auto parent=summary["metrics"].value(metric,json::object()).value("parent_metric_id","");if(!parent.empty()&&expanded.contains(parent)&&!expanded.contains(metric))expanded[metric]={{"value",nullptr},{"health","unknown"},{"reason","当前批次未取得此分项"}};}
    lxw_col_t col=3;for(auto&metric:displayed){auto value=expanded.value(metric,json::object());const bool valid=value.value("health","")=="valid"&&value.contains("value")&&value["value"].is_number();if(valid)check(worksheet_write_number(raw,row,col,value["value"].get<double>(),numberFormat));else if(value.value("health","")=="valid"&&value.value("value",json(nullptr)).is_string())text(raw,row,col,value["value"].get<std::string>());if(expanded.contains(metric))buckets[metric].add((static_cast<double>(number(sample,"host_timestamp_ns"))-static_cast<double>(start))/1e9,valid?std::optional<double>(value["value"].get<double>()):std::nullopt);col++;for(auto&key:{"unit","health","reason","source"})text(raw,row,col++,value.value(key,""));text(raw,row,col++,scalar(value.value("details",json(nullptr))));if(value.value("health","")=="valid"&&value.contains("details"))latestDetails[metric]=value["details"];}
    auto rawDependencies=sample.value("raw",json::object());
    if(frameSelected&&rawDependencies.contains("frames")){if(!frameTable)for(auto& frame:rawDependencies["frames"])writeFrame(frame,sample);rawDependencies.erase("frames");rawDependencies.erase("jank_annotations");rawDependencies["frames_location"]="逐帧明细工作表（按采样序号关联）";}
    text(raw,row,col,scalar(rawDependencies));row++;seen++;
    if(seen%stride==0||seen==total)for(auto&metric:displayed)buckets[metric].flush(plot[metric]);
  }
  if(!raw)raw=newSheet(1,"");if(seen!=total)throw Error("source_changed","原始行数在导出过程中发生变化");
  // The same closed-frame projection as the interactive timeline. Keep raw
  // samples for audit and publish corrected event-time values in their own sheet.
  std::map<std::string,std::map<uint64_t,DisplayBucket>>confirmed;
  lxw_worksheet*confirmedSheet=nullptr;lxw_row_t confirmedRow=1;size_t confirmedPart=0;
  auto plotFrom=std::max(start,rangeBegin),plotTo=std::min(number(record,"end_host_ns"),rangeEnd);
  auto projected=project_frames(db.p,start,plotFrom,report_b.projection.is_null()?plotTo:plotFrom,number(record.value("persisted_watermark",json::object()),"sequence",UINT64_MAX),displayed,
   [&](const std::string&metric,uint64_t at,std::optional<double>value){
    if(!confirmedSheet||confirmedRow>=1048576){confirmedSheet=add_sheet(book.p,("确认帧曲线_"+std::to_string(++confirmedPart)).c_str());confirmedRow=1;lxw_col_t col=0;for(auto label:{"指标","相对时间(秒)","值","状态","算法"})text(confirmedSheet,0,col++,label,head);}
    auto seconds=(at-start)/1e9;text(confirmedSheet,confirmedRow,0,metric);check(worksheet_write_number(confirmedSheet,confirmedRow,1,seconds,numberFormat));if(value)check(worksheet_write_number(confirmedSheet,confirmedRow,2,*value,numberFormat));text(confirmedSheet,confirmedRow,3,value?"confirmed":"unknown");text(confirmedSheet,confirmedRow++,4,device_frame_time(record)?"closed-frames-device-v2":"closed-frames-v1");
    auto k=std::min<uint64_t>(1499,static_cast<uint64_t>((at-plotFrom)*1500.0/std::max<uint64_t>(1,plotTo-plotFrom)));confirmed[metric][k].add(seconds,value);
   },cancel,device_frame_time(record));
  for(auto&metric:projected){auto&points=plot[metric];points.clear();for(auto&[k,bucket]:confirmed[metric])bucket.flush(points);for(size_t i=0;i<points.size();++i)if(points[i].value&&(i==0||!points[i-1].value)&&(i+1==points.size()||!points[i+1].value))points[i].isolated=true;}
  if(!report_b.projection.is_null()){
   plot.clear();for(const auto&[metric,series]:report_b.projection.at("series").items()){std::string previous_run;size_t previous_segment=SIZE_MAX;
    for(const auto&point:series){cancel();const auto at=point.at("t").get<double>();const auto segment=point.at("segment").get<size_t>();const auto run=point.at("run").get<std::string>();auto value=point["value"].is_number()?std::optional<double>(point["value"].get<double>()):std::nullopt;
     if(previous_run!=run||previous_segment!=segment)plot[metric].push_back({at,std::nullopt,false});plot[metric].push_back({at,value,false});previous_run=run;previous_segment=segment;
     if(!confirmedSheet){confirmedSheet=add_sheet(book.p,"确认帧曲线_1");lxw_col_t col=0;for(auto title:{"指标","相对时间(秒)","值","状态","算法"})text(confirmedSheet,0,col++,title,head);}
     text(confirmedSheet,confirmedRow,0,metric);check(worksheet_write_number(confirmedSheet,confirmedRow,1,at,numberFormat));if(value)check(worksheet_write_number(confirmedSheet,confirmedRow,2,*value,numberFormat));text(confirmedSheet,confirmedRow,3,value?"confirmed":"unknown");text(confirmedSheet,confirmedRow++,4,"report-minmax-label-boundaries-v1");
    }
   }
  }
  if(frameSelected&&frameTable){
    auto query=std::string("SELECT sequence,host_ns,timestamp_ns,interval_ns,slow,segment")+(frameMapped?",host_lower_ns,host_upper_ns":",NULL,NULL");for(auto k:{"interval_valid","budget_boundary","condition_id","jank","jank_evidence","tool_jank","tool_big_jank","tool_jank_epoch","tool_jank_status","tool_jank_prev3_sum_ns"})query+=frameColumns.contains(k)?","+std::string(k):",NULL";query+=" FROM frames";
    if(selectedOnly)query+=report_range_where(report_b.metadata.at("available_ranges"),"host_lower_ns","host_upper_ns");else if(!reportInterval.is_null())query+=" WHERE host_lower_ns >= "+std::to_string(rangeBegin)+" AND host_upper_ns < "+std::to_string(rangeEnd);
    query+=" ORDER BY sequence,timestamp_ns";Query frameRows(db.p,query.c_str());
    while(frameRows.next()){
      if(frameCount%4096==0)cancel();
      prepareFrameSheet();
      std::vector<int>cols{0,1,2,5,6,7};if(hasMetric("frame_interval")||hasMetric("tool_jank")||hasMetric("tool_big_jank"))cols.push_back(3);if(hasMetric("slow_frames"))cols.push_back(4);for(int c:{8,9,10})cols.push_back(c);if(hasMetric("system_jank"))for(int c:{11,12})cols.push_back(c);if(hasMetric("tool_jank"))cols.push_back(13);if(hasMetric("tool_big_jank"))cols.push_back(14);if(hasMetric("tool_jank")||hasMetric("tool_big_jank"))for(int c:{15,16,17})cols.push_back(c);
      frame_row(frames,fr++,frameRows.p,cols,true);++frameCount;
    }
  }
  auto markers=add_sheet(book.p,"场景标记");text(markers,0,0,"标记ID",head);text(markers,0,1,"PC时间(ns)",head);text(markers,0,2,"名称",head);text(markers,0,3,"备注",head);text(markers,0,4,"条件与原始信息JSON",head);lxw_row_t ir=1;
  auto writeMarker=[&](const json&scene){cancel();text(markers,ir,0,scalar(scene.value("id",json(""))));text(markers,ir,1,scalar(scene.value("host_time_ns",json(""))));text(markers,ir,2,scene.value("name",""));text(markers,ir,3,scene.value("note",""));text(markers,ir,4,scalar(scene));++ir;};
  if(record.contains("_report_markers")){for(auto&scene:report_labels(record))writeMarker(scene);}
  else {auto label_record=record;label_record["_report_markers"]=report_b.metadata.at("labels");for(const auto&scene:report_labels(label_record))writeMarker(scene);}
  labels_excel(book.p,head,record,"Label 分段");
  report_statistics_excel(book.p,head,report_b,"Label 分析统计");if(report_a)report_statistics_excel(book.p,head,*report_a,"A Label 分析统计");
  cancel();book.close();export_sync_file(xlsxpath);progress("generating",80,"generating","generated");
  const std::string intervalLabel=reportInterval.is_null()?"全程（边界按冻结统计说明处理）":scalar(reportInterval.at("from_ms"))+"–"+scalar(reportInterval.at("to_ms"))+" ms，左闭右开";
  auto report=stage/"report.html";std::ofstream out(report,std::ios::binary);out.exceptions(std::ios::failbit|std::ios::badbit);
  out<<"<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>PerfCat 性能报告</title><style>body{font:14px/1.6 'Segoe UI','Microsoft YaHei',sans-serif;color:#27465e;background:#f2f6fa;margin:0}main{max-width:1100px;margin:auto;padding:36px}header,section{background:white;border:1px solid #dce7ef;border-radius:9px;padding:25px;margin-bottom:20px}h1{font-size:26px}small,p{color:#6d8294}table{border-collapse:collapse;width:100%}th,td{text-align:left;border-bottom:1px solid #e5eef4;padding:10px}svg{width:100%;height:170px}.path{overflow-wrap:anywhere}code{font-size:11px}</style><main><header><small>PerfCat · 本地性能报告</small><h1>"<<html(record.value("name","性能测试"))<<"</h1><p>"<<html(record.value("target",json::object()).value("package",""))<<" · "<<html(record.value("target",json::object()).value("model",""))<<"</p><p>采集完整性："<<html(record.value("integrity","unknown"))<<"；原始采样 "<<total<<" 条。</p><p>结束原因："<<html(scalar(record.value("stop_reason",json(nullptr))))<<"；结算："<<html(record.value("settlement","unknown"))<<"</p><p>统计区间："<<html(intervalLabel)<<"</p><p>数据版本 "<<html(scalar(record["sealed_data_revision"]))<<" / 分析版本 "<<html(scalar(record["analysis_revision"]))<<" / 元数据版本 "<<html(scalar(record["metadata_revision"]))<<"</p><code class=path>快照 SHA-256："<<html(job["snapshot_sha256"])<<"</code></header><section><h2>统计结果</h2><p>以下统计由 Core 的统一计算模块生成，绑定冻结区间与分析版本；缩放图表不会重新计算统计。缺失保持空值，不替换为零。Excel 逐帧慢帧列保存采集时判定；重新分析结果以本统计表为准。</p><table><tr><th>指标</th><th>均值</th><th>最小</th><th>最大</th><th>P95(ms)</th><th>P99(ms)</th><th>慢帧数</th><th>慢帧占比(%)</th><th>长帧数</th><th>长帧占比(%)</th><th>系统Jank数</th><th>系统Jank占比(%)</th><th>分类覆盖率(%)</th><th>覆盖率(%)</th><th>有效样本数</th></tr>";
  for(auto&metric:displayed){if(tool_jank_metric(metric))continue;auto values=summary.at("metrics").value(metric,json::object());out<<"<tr><td>"<<html(metric)<<"</td>";for(auto&key:{"mean","min","max","p95_ms","p99_ms","slow_count","slow_ratio","long_count","long_ratio","jank_count","jank_ratio","classification_coverage","coverage","count"})out<<"<td>"<<html(values.contains(key)&&!values[key].is_null()?scalar(values[key]):"—")<<"</td>";out<<"</tr>";}out<<"</table></section>";
#include "report_statistics_html.inc"
  if(hasMetric("tool_jank")||hasMetric("tool_big_jank")){
   out<<"<section><h2>Jank / BigJank（帧间隔算法）</h2><p>次数来自唯一闭合间隔，曲线为最近完整1秒次数，不能对曲线累加。BigJank 是 Jank 子集；零次不表示游戏流畅。预热、缺口和未闭合尾部不计入可判定时长。</p><table><tr><th>指标</th><th>次数</th><th>占比%</th><th>次/10min</th><th>E</th><th>V</th><th>算法覆盖%</th><th>可判定时长(ns)</th><th>算法</th><th>来源</th></tr>";
   for(auto id:{"tool_jank","tool_big_jank"})if(hasMetric(id)){const auto&m=summary["metrics"][id];out<<"<tr><td>"<<html(id)<<"</td>";for(auto key:{"event_count","event_ratio","event_rate_per_10min","eligible_interval_count","valid_interval_count","evaluation_coverage","evaluated_time_ns","algorithm_version"})out<<"<td>"<<html(scalar(m.value(key,json(nullptr))))<<"</td>";out<<"<td>"<<html(scalar(record.value("capture_sources",json::object()).value(id,json::object()).value("source",json(nullptr))))<<"</td></tr>";}out<<"</table></section>";
  }
  out<<"<section><h2>覆盖率与缺失</h2><p>各时长单位为纳秒，完整性未知不会作为不适用排除。数值为空表示缺少相应证据。逐项排除区间和质量策略见 Excel 质量审计与冻结快照。</p><table><tr><th>指标</th><th>适用时长</th><th>有效时长</th><th>不适用时长</th><th>未知时长</th><th>缺失时长</th><th>覆盖率%</th></tr>";
  for(auto&metric:displayed){auto v=summary.at("metrics").value(metric,json::object());auto q=v.value("quality",v);out<<"<tr><td>"<<html(metric)<<"</td>";for(auto key:{"applicable_time_ns","effective_time_ns","not_applicable_time_ns","unknown_time_ns","missing_time_ns","coverage"})out<<"<td>"<<html(q.contains(key)&&!q[key].is_null()?scalar(q[key]):"—")<<"</td>";out<<"</tr>";}out<<"</table></section>";
  if(record.contains("right_censored_frame_event")&&!record["right_censored_frame_event"].is_null())out<<"<section><h2>结束时尚未闭合的帧间隔</h2><p>以下是停止时截尾的原始证据，下一帧未知；不作为已闭合间隔纳入分位数，不据此判定应用卡死。</p><pre>"<<html(record["right_censored_frame_event"].dump(2))<<"</pre></section>";
  if(record.contains("_comparison"))comparison_html(out,record.at("_comparison"));
  labels_html(out,record,record.contains("_comparison")?"B · Label 分段":"Label 分段");
  for(auto&metric:displayed){cancel();out<<"<section><h2>"<<html(summary["metrics"].value(metric,json::object()).value("label",metric))<<"</h2><p>可视化最多1,500个时间桶，保留每桶极值；含缺失的桶只显示孤立点，不跨缺口连线。完整原始明细见 raw.xlsx。</p>";double low=std::numeric_limits<double>::max(),high=std::numeric_limits<double>::lowest();for(auto&p:plot[metric])if(p.value){low=std::min(low,*p.value);high=std::max(high,*p.value);}if(low==std::numeric_limits<double>::max()){if(latestDetails.contains(metric)){out<<"<p>此指标按分项记录。各分项的独立统计与曲线列在下方；以下保留最后一次有效观测，完整时间序列见 Excel 的分项列。网络下载和上传仅汇总可识别的 Wi-Fi、移动网络及以太网接口，不重复计入虚拟接口。</p><table><tr><th>分项</th><th>值</th><th>单位</th></tr>";for(auto&d:latestDetails[metric])out<<"<tr><td>"<<html(d.value("label",""))<<"</td><td>"<<html(d["value"].is_null()?"—":scalar(d["value"]))<<"</td><td>"<<html(d.value("unit",""))<<"</td></tr>";out<<"</table></section>";}else out<<"<p>没有有效数据。</p></section>";continue;}low=std::min(0.0,low);high=std::max(0.0,high);if(high==low)high=low+1;double span=high-low,end=std::max(1.0,static_cast<double>(number(record,"end_host_ns")-number(record,"actual_start_host_ns"))/1e9);out<<"<svg viewBox='0 0 1000 170' role=img aria-label='性能时间曲线'><path d='M30 10V130H980' fill=none stroke='#cbdce8'/>";label_curve_background(out,record,end*1000);bool opened=false;for(auto&p:plot[metric]){if(!p.value){if(opened){out<<"'/>";opened=false;}continue;}if(p.isolated){if(opened){out<<"'/>";opened=false;}out<<"<circle r='1.7' fill='#277aab' cx='"<<30+950*p.x/end<<"' cy='"<<130-110*(*p.value-low)/span<<"'/>";continue;}if(!opened){out<<"<polyline fill='none' stroke='#277aab' stroke-width='1.6' points='";opened=true;}out<<std::fixed<<std::setprecision(2)<<30+950*p.x/end<<","<<130-110*(*p.value-low)/span<<" ";}if(opened)out<<"'/>";out<<"<text x='30' y='162' fill='#6b8497' font-size='11'>0 秒</text><text x='900' y='162' fill='#6b8497' font-size='11'>"<<end<<" 秒</text></svg><small>显示范围 "<<low<<" — "<<high<<" "<<html(summary["metrics"].value(metric,json::object()).value("unit",""))<<"</small></section>";}
  out<<R"HTML(<script>
document.querySelectorAll('section svg').forEach(svg=>{
  const panel=document.createElement('div');
  panel.style.cssText='display:flex;gap:20px;flex-wrap:wrap;align-items:center;margin:12px 0';
  panel.innerHTML='<label>显示起点 <input type="range" min="0" max="99" value="0" aria-label="显示起点百分比"></label><label>显示范围 <input type="range" min="1" max="100" value="100" aria-label="显示范围百分比"></label><label><input type="checkbox" checked>显示曲线</label><button type="button">重置视图</button>';
  svg.before(panel);svg.setAttribute('preserveAspectRatio','none');
  const inputs=panel.querySelectorAll('input');
  function show(){const width=Number(inputs[1].value)*10;const x=Math.min(Number(inputs[0].value)*10,1000-width);svg.setAttribute('viewBox',`${x} 0 ${width} 170`);svg.querySelectorAll('polyline,circle').forEach(p=>p.style.visibility=inputs[2].checked?'visible':'hidden');}
  inputs.forEach(i=>i.addEventListener('input',show));
  panel.querySelector('button').addEventListener('click',()=>{inputs[0].value='0';inputs[1].value='100';inputs[2].checked=true;show();});
});
</script>)HTML";
#include "report_attachments_html.inc"
  out<<"<p>本报告只描述本记录；未执行准确性、扰动和设备适配验收时，不代表对应组合通过发布验收。</p></main></html>";out.close();
  std::ifstream fallback_stream(report,std::ios::binary);std::string fallback((std::istreambuf_iterator<char>(fallback_stream)),{});fallback_stream.close();
  write_interactive_report(report,report_b,report_a,fallback,cancel,record.value("_comparison",json::object()).value("options",json::object()));progress("validating",92,"generated","generated");
  validate_zip(xlsxpath,cancel);if(fs::file_size(report)<200)throw Error("html_validation","HTML报告不完整");
  json files=attachment_outputs;for(auto&p:{report,xlsxpath})files.push_back({{"path",utf8_path(p.filename())},{"bytes",fs::file_size(p)},{"sha256",sha256_file(p)}});
  for(const auto&name:std::vector<std::string>{"analysis.pcr","label_statistics.json"}){const auto p=stage/name;files.push_back({{"path",name},{"bytes",fs::file_size(p)},{"sha256",sha256_file(p)}});}if(report_a)files.push_back({{"path","analysis-a.pcr"},{"bytes",fs::file_size(report_a->path)},{"sha256",sha256_file(report_a->path)}});
  fs::copy_file(snapshot_path,stage/"report_snapshot.json",fs::copy_options::overwrite_existing);export_sync_file(stage/"report_snapshot.json");files.push_back({{"path","report_snapshot.json"},{"bytes",fs::file_size(stage/"report_snapshot.json")},{"sha256",sha256_file(stage/"report_snapshot.json")}});
  auto manifest=json{{"format_version",1},{"job_id",id},{"record_id",record.at("id").get<std::string>()},{"status","complete"},{"snapshot_sha256",job.at("snapshot_sha256").get<std::string>()},{"sealed_data_revision",record.at("sealed_data_revision")},{"analysis_revision",record.at("analysis_revision")},{"metadata_revision",record.at("metadata_revision")},{"sample_count",seen},{"frame_count",frameCount},{"frame_sheet_count",framePart},{"selected_metrics",selected},{"files",files}};
  export_write_json(stage/"manifest.json",manifest);
  manifest["analysis_format"]="perfcat-report-analysis-v1";manifest["analysis_components"]=json::parse(perfcat_report_contract());manifest["analysis_preparation_ms"]={{"b",report_b.timings},{"a",report_a?report_a->timings:json(nullptr)}};manifest["initial_selection_hash"]=report_b.initial.at("selection_hash");if(report_a)manifest["a_initial_selection_hash"]=report_a->initial.at("selection_hash");export_write_json(stage/"manifest.json",manifest);
  // The temporary directory contains only libxlsxwriter-owned temporary files.
  if(fs::is_directory(stage/"tmp")&&!fs::is_symlink(stage/"tmp"))fs::remove_all(stage/"tmp");
  progress("publishing",99,"validated","validated");cancel();if(!export_try_claim(jobdir/"commit.lock"))throw Error("cancelled","取消先于提交，报告未发布");fs::rename(stage,final);
  export_write_json(jobdir/"result.json",{{"status","succeeded"},{"final_dir",utf8_path(final)}});return 0;
}
}
int worker_entry(const fs::path& path){
#ifdef _WIN32
  SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
#else
  setpriority(PRIO_PROCESS,0,10);
#endif
  try{return run(path);}catch(const std::exception&e){try{export_write_json(path.parent_path()/"result.json",{{"status","failed"},{"error",e.what()}});}catch(...){}return 1;}
}

#ifdef _WIN32
int wmain(int argc,wchar_t**argv){if(argc==2&&std::wstring(argv[1])==L"--report-contract"){std::cout<<perfcat_report_contract();return 0;}if(argc==2&&std::wstring(argv[1])==L"--component-contract"){std::cout<<component_contract;return 0;}if(argc!=3||std::wstring(argv[1])!=L"--job")return 64;return worker_entry(fs::path(argv[2]));}
#else
int main(int argc,char**argv){if(argc==2&&std::string(argv[1])=="--report-contract"){std::cout<<perfcat_report_contract();return 0;}if(argc==2&&std::string(argv[1])=="--component-contract"){std::cout<<component_contract;return 0;}if(argc!=3||std::string(argv[1])!="--job")return 64;return worker_entry(from_utf8(argv[2]));}
#endif
