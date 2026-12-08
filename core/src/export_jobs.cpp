#include "perfcat/component_contract.hpp"
#include <iostream>
#include "perfcat/export_jobs.hpp"
#include "perfcat/report_paths.hpp"
#include <algorithm>
#include <fstream>
#include <set>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace perfcat {
namespace {
bool terminal(const std::string& status) {return status=="succeeded"||status=="failed"||status=="cancelled";}
fs::path path_field(const json&j,const char*key){return from_utf8(j.at(key).get<std::string>());}
json public_record(json record){
  record.erase("data_path");record.erase("_comparison_database");
  if(record.contains("_comparison")){record["_comparison"]["a_record"].erase("data_path");for(auto key:{"a","b"})if(record["_comparison"].value("result",json::object()).contains(key))record["_comparison"]["result"][key].erase("data_path");}
  return record;
}
bool prepared_attachments_subset(const json&original,const json&prepared){
  const auto before=original.value("_report_attachment_files",json::array()),after=prepared.value("_report_attachment_files",json::array());std::set<std::string>paths;
  for(const auto&file:after)if(std::find(before.begin(),before.end(),file)==before.end()||!paths.insert(file.at("path").get<std::string>()).second)return false;
  if(original.contains("_comparison"))return prepared.contains("_comparison")&&prepared_attachments_subset(original["_comparison"]["a_record"],prepared["_comparison"]["a_record"]);return true;
}
json preparation_base(json record){
  record=public_record(std::move(record));record.erase("_report_summary");record.erase("_report_markers");record.erase("_report_log_excerpt");record.erase("_report_attachment_files");
  if(record.contains("_comparison")){record["_comparison"].erase("result");record["_comparison"]["a_record"]=preparation_base(record["_comparison"]["a_record"]);}
  return record;
}
void remove_owned_staging(const json&j) {
  auto stage=path_field(j,"staging_dir");auto parent=path_field(j,"output_dir");
  if(stage.parent_path()!=parent||stage.filename()!=from_utf8(".perfcat-export-"+j.at("id").get<std::string>()))throw Error("ownership_error","导出暂存目录身份不匹配");
  if(fs::exists(stage)&&fs::is_symlink(stage))throw Error("ownership_error","导出暂存目录不能是链接");
  if(fs::exists(stage))fs::remove_all(stage);
}
}
void export_sync_file(const fs::path&p){
#ifdef _WIN32
  HANDLE h=CreateFileW(p.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(h==INVALID_HANDLE_VALUE)throw Error("export_io","无法同步导出文件");
  bool ok=FlushFileBuffers(h)!=FALSE;CloseHandle(h);if(!ok)throw Error("export_io","导出文件同步失败");
#else
  int fd=::open(p.c_str(),O_RDWR);if(fd<0)throw Error("export_io","无法同步导出文件");int rc=fsync(fd);close(fd);if(rc)throw Error("export_io","导出文件同步失败");
#endif
}
bool export_try_claim(const fs::path&p){
#ifdef _WIN32
  HANDLE h=CreateFileW(p.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if(h==INVALID_HANDLE_VALUE){if(GetLastError()==ERROR_FILE_EXISTS||GetLastError()==ERROR_ALREADY_EXISTS)return false;throw Error("export_io","无法建立导出提交屏障");}FlushFileBuffers(h);CloseHandle(h);return true;
#else
  int fd=::open(p.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0){if(errno==EEXIST)return false;throw Error("export_io","无法建立导出提交屏障");}fsync(fd);close(fd);return true;
#endif
}
void export_write_json(const fs::path&p,const json&j){
  fs::create_directories(p.parent_path());auto tmp=p;tmp+=".tmp";
  {std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.exceptions(std::ios::failbit|std::ios::badbit);f<<j.dump(2);}
  export_sync_file(tmp);
#ifdef _WIN32
  // MoveFileEx(REPLACE_EXISTING) rejects a target held by even a SHARE_DELETE
  // reader. ReplaceFile keeps that reader on the old file object while new
  // opens see the complete replacement. Neither path deletes the old name
  // before publication. A short-lived reader can still deny removal (1175).
  // These two retryable errors retain both names per ReplaceFileW's contract.
  // Never retry its partial-move errors or remove the destination as fallback.
  const auto deadline=GetTickCount64()+250;
  for(;;){
    if(ReplaceFileW(p.c_str(),tmp.c_str(),nullptr,0,nullptr,nullptr))break;
    auto code=GetLastError();
    if(code==ERROR_FILE_NOT_FOUND){if(MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_WRITE_THROUGH))break;code=GetLastError();}
    if((code==ERROR_SHARING_VIOLATION||code==ERROR_UNABLE_TO_REMOVE_REPLACED)&&GetTickCount64()<deadline){std::this_thread::sleep_for(std::chrono::milliseconds(10));continue;}
    throw Error("export_io","无法发布导出任务日志: "+utf8_path(p)+"; Win32="+std::to_string(code));
  }
#else
  fs::rename(tmp,p);
#endif
}
json export_read_json(const fs::path&p){
#ifdef _WIN32
  // Readers must permit atomic rename of progress/journal files. Holding the
  // old file object is safe while the publisher installs a new complete file.
  HANDLE h=CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(h==INVALID_HANDLE_VALUE)throw Error("export_io","无法读取导出元数据");
  try{LARGE_INTEGER size{};if(!GetFileSizeEx(h,&size)||size.QuadPart<0||size.QuadPart>4*1024*1024)throw Error("export_manifest","导出元数据超出大小限制");
    std::string bytes(static_cast<size_t>(size.QuadPart),'\0');size_t used=0;
    while(used<bytes.size()){DWORD count=0;if(!ReadFile(h,bytes.data()+used,static_cast<DWORD>(bytes.size()-used),&count,nullptr)||count==0)throw Error("export_io","导出元数据读取不完整");used+=count;}
    CloseHandle(h);h=INVALID_HANDLE_VALUE;return json::parse(bytes);
  }catch(...){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);throw;}
#else
  if(fs::file_size(p)>4*1024*1024)throw Error("export_manifest","导出元数据超出大小限制");std::ifstream f(p,std::ios::binary);if(!f)throw Error("export_io","无法读取导出元数据");return json::parse(f);
#endif
}
ExportJobs::ExportJobs(fs::path worker,fs::path root):worker_(std::move(worker)),root_(std::move(root)){
  if(root_.empty())return;fs::create_directories(root_);
  for(auto&e:fs::directory_iterator(root_)){if(!e.is_directory()||!fs::exists(e.path()/"job.json"))continue;
    try{auto j=export_read_json(e.path()/"job.json");std::string id=j.at("id").get<std::string>();if(e.path().filename()!=from_utf8(id))continue;
      if(!terminal(j.value("status",""))){j["status"]=fs::exists(path_field(j,"final_dir")/"manifest.json")?"queued":"failed";j["error"]="导出被中断，已发布文件将由独立进程校验；未发布任务可重试原始快照";j["source_reference"]=true;persist(j);}
      commands_[j.value("command_id","")]=id;jobs_[id]=j;if(j.value("status","")=="cancelled")cleanup_staging(j);
    }catch(const std::exception&){/* Invalid jobs stay on disk for diagnostics; never advertise success. */}
  }
}
ExportJobs::~ExportJobs(){if(process_)process_->terminate();}
void ExportJobs::cleanup_staging(const json&j){
 const auto id=j.at("id").get<std::string>();if(cleanup_.contains(id)||!fs::exists(path_field(j,"staging_dir")))return;
 // Cancellation is terminal after the worker stops and the commit barrier is
 // held. Removing a large private staging tree must not block the control loop.
 cleanup_.emplace(id,std::async(std::launch::async,[j]{try{remove_owned_staging(j);return std::string();}catch(const std::exception&e){return std::string(e.what());}}));
}
void ExportJobs::persist(const json&j){export_write_json(root_/j.at("id").get<std::string>()/"job.json",j);}
bool ExportJobs::recover_published(json&j){
  try{auto final=path_field(j,"final_dir");if(!fs::exists(final/"manifest.json"))return false;auto m=export_read_json(final/"manifest.json");
    if(m.value("job_id","")!=j.at("id").get<std::string>()||m.value("snapshot_sha256","")!=j.at("snapshot_sha256").get<std::string>())return false;
    if(m.value("status","")!="complete")return false;
    std::set<std::string> expected{"report.html","raw.xlsx","report_snapshot.json"};auto snapshot=export_read_json(path_field(j,"snapshot_path")).at("record");if(m.value("analysis_format","")=="perfcat-report-analysis-v1"){expected.insert("analysis.pcr");expected.insert("label_statistics.json");if(snapshot.contains("_comparison"))expected.insert("analysis-a.pcr");}for(auto&file:snapshot.value("_report_attachment_files",json::array()))expected.insert(file.at("path"));
    for(auto&f:m.at("files")){auto name=f.at("path").get<std::string>();if(expected.erase(name)!=1)return false;auto p=final/from_utf8(name);if(!fs::is_regular_file(p)||fs::is_symlink(p)||fs::file_size(p)!=f.at("bytes").get<uint64_t>())return false;}
    if(!expected.empty())return false;
    j["status"]="succeeded";j["progress"]=100;j["source_reference"]=false;j["html_path"]=utf8_path(final/"report.html");j["xlsx_path"]=utf8_path(final/"raw.xlsx");j["published_dir"]=utf8_path(final);j["error"]="";return true;
  }catch(const std::exception&){return false;}
}
json ExportJobs::submit(const json&record,const fs::path&db,const fs::path&output,const std::string&command,const std::string&display_root){
  if(commands_.contains(command))return {{"job_id",commands_.at(command)}};
  if(record.value("lifecycle","")!="ended"||number(record,"sealed_data_revision")==0)throw Error("not_sealed","请先结束并保存这条记录");
  if(record.value("persistence","")!="committed"&&record.value("persistence","")!="recovered_partial")throw Error("not_readable","记录尚未形成可读取的封存版本");
  size_t pending=0;for(auto&[id,j]:jobs_)if(!terminal(j.value("status","")))pending++;
  if(pending>=11)throw Error("export_queue_full","已有10个等待导出的任务，请等待或取消后重试");
  if(root_.empty())root_=db.parent_path().parent_path().parent_path()/"export-jobs";
  if(!fs::is_regular_file(worker_))throw Error("worker_missing","导出组件缺失，请修复安装");
  auto destination=fs::absolute(output).lexically_normal();
#ifdef _WIN32
  if(destination.native().rfind(L"\\\\",0)==0)throw Error("network_export","请先导出到本地磁盘，再复制到网络共享");
#endif
  std::error_code directory_error;fs::create_directories(destination,directory_error);if(directory_error)throw Error("export_path","无法创建报告目录，请检查程序所在文件夹的写入权限和剩余空间："+utf8_path(destination));if(fs::is_symlink(destination))throw Error("export_path","报告目录不能是链接："+utf8_path(destination));
  auto id=unique_id();auto folder=report_folder_name(record,id);auto jobdir=root_/id;fs::create_directories(jobdir);auto stage=destination/from_utf8(".perfcat-export-"+id);auto final=destination/from_utf8(folder);
  auto frozen_record=public_record(record);
  bool prepared=record.contains("_report_summary")&&(!record.contains("_comparison")||record["_comparison"]["a_record"].contains("_report_summary"));
  json frozen={{"snapshot_schema_version",1},{"job_id",id},{"record",frozen_record},{"source_record_id",record.at("id").get<std::string>()},{"sealed_data_revision",record.at("sealed_data_revision")},{"analysis_revision",record.at("analysis_revision")},{"metadata_revision",record.at("metadata_revision")}};
  export_write_json(jobdir/"request_snapshot.json",frozen);auto request_hash=sha256_file(jobdir/"request_snapshot.json");
  std::string hash;if(prepared){export_write_json(jobdir/"report_snapshot.json",frozen);hash=sha256_file(jobdir/"report_snapshot.json");}
  json j={{"id",id},{"command_id",command},{"record_id",record.at("id").get<std::string>()},{"status","queued"},{"progress",0},{"output_dir",utf8_path(destination)},{"staging_dir",utf8_path(stage)},{"final_dir",utf8_path(final)},{"source_database",utf8_path(fs::absolute(db))},{"snapshot_path",utf8_path(jobdir/"report_snapshot.json")},{"snapshot_sha256",hash},{"source_reference",true},{"html_status","pending"},{"xlsx_status","pending"},{"error",""}};
  j["folder_name"]=folder;j["display_dir"]=display_root.empty()?utf8_path(final):display_root+"/"+folder;
  j["request_snapshot_path"]=utf8_path(jobdir/"request_snapshot.json");j["request_snapshot_sha256"]=request_hash;j["preparation_complete"]=prepared;j["preparation_generation"]="1";j["preparation_cancel_path"]=utf8_path(jobdir/"prepare-cancel-1.json");if(!prepared)j["status"]="preparing";
  j["source_record_ids"]=json::array({record.at("id")});
  if(record.contains("_comparison")){
    const auto&a=record.at("_comparison").at("a_record");
    if(a.value("lifecycle","")!="ended"||number(a,"sealed_data_revision")==0||!record.contains("_comparison_database"))throw Error("not_sealed","比较基准也必须是已封存且可读取的记录");
    j["source_database_a"]=utf8_path(fs::absolute(from_utf8(record.at("_comparison_database").get<std::string>())));j["source_record_ids"].push_back(a.at("id"));
  }
  persist(j);jobs_[id]=j;commands_[command]=id;return {{"job_id",id}};
}
json ExportJobs::preparation_jobs()const{
  json result=json::array();if(process_||resource_paused_)return result;
  for(auto&[id,j]:jobs_)if(j.value("status","")=="queued")return result;
  for(auto&[id,j]:jobs_)if(j.value("status","")=="preparing")result.push_back(j);return result;
}
json ExportJobs::preparation_input(const std::string&id)const{
  auto found=jobs_.find(id);if(found==jobs_.end())throw Error("export_missing","找不到导出任务");const auto&j=found->second;
  auto file=path_field(j,"request_snapshot_path");if(sha256_file(file)!=j.at("request_snapshot_sha256").get<std::string>())throw Error("snapshot_changed","接受时输入快照已改变，不能准备或重试报告");
  auto r=export_read_json(file).at("record");r["data_path"]=utf8_path(path_field(j,"source_database").parent_path());
  if(r.contains("_comparison")){r["_comparison_database"]=j.at("source_database_a");r["_comparison"]["a_record"]["data_path"]=utf8_path(path_field(j,"source_database_a").parent_path());}return r;
}
json ExportJobs::complete_preparation(const std::string&id,uint64_t generation,const json&record){
  auto j=jobs_.at(id);if(j.value("status","")!="preparing"||number(j,"preparation_generation")!=generation)return j;
  auto original=preparation_input(id);if(preparation_base(original)!=preparation_base(record)||!prepared_attachments_subset(original,record))throw Error("snapshot_changed","统计准备不能改变接受时的来源、选区、配置、标签或添加附件");
  if(!record.contains("_report_summary")||(record.contains("_comparison")&&!record["_comparison"]["a_record"].contains("_report_summary")))throw Error("summary_missing","统计准备尚未完成");
  auto frozen=export_read_json(path_field(j,"request_snapshot_path"));frozen["record"]=public_record(record);export_write_json(path_field(j,"snapshot_path"),frozen);
  j["snapshot_sha256"]=sha256_file(path_field(j,"snapshot_path"));j["preparation_complete"]=true;j["status"]="queued";j["error"]="";persist(j);jobs_[id]=j;return j;
}
json ExportJobs::fail_preparation(const std::string&id,uint64_t generation,const std::string&error){
  auto j=jobs_.at(id);if(j.value("status","")!="preparing"||number(j,"preparation_generation")!=generation)return j;
  j["status"]="failed";j["error"]=error;j["source_reference"]=true;persist(j);jobs_[id]=j;return j;
}
json ExportJobs::get(const std::string&id){if(!jobs_.contains(id))throw Error("export_missing","找不到导出任务");auto j=jobs_.at(id);if(resource_paused_&&(j.value("status","")=="queued"||j.value("status","")=="preparing")){j["status"]="waiting_resources";j["error"]=resource_reason_;}return j;}
json ExportJobs::snapshot()const{json a=json::array();for(auto&[id,original]:jobs_){auto j=original;if(resource_paused_&&(j.value("status","")=="queued"||j.value("status","")=="preparing")){j["status"]="waiting_resources";j["error"]=resource_reason_;}a.push_back(j);}return a;}
bool ExportJobs::busy()const{for(auto&[id,j]:jobs_)if(!terminal(j.value("status","")))return true;return false;}
json ExportJobs::cancel(const std::string&id){if(!jobs_.contains(id))throw Error("export_missing","找不到导出任务");auto j=jobs_.at(id);auto status=j.value("status","");if(status=="succeeded"||status=="cancelled")return j;
  // A recovered publication has crossed the commit barrier. Keep it queued
  // until the worker validates every file; a late cancel must not hide it.
  if(fs::exists(path_field(j,"final_dir"))){j["error"]="报告已提交，正在校验已发布文件；取消已晚于提交屏障";persist(j);jobs_[id]=j;return j;}
  if(!j.value("preparation_complete",true))export_write_json(path_field(j,"preparation_cancel_path"),{{"cancel",true}});
  if(running_==id){
    if(cancelled_at_)return j;
    if(!export_try_claim(root_/id/"commit.lock")){j["status"]="publishing";j["error"]="正在完成发布，取消已晚于提交屏障";persist(j);jobs_[id]=j;return j;}
    export_write_json(root_/id/"cancel.json",{{"cancel",true}});cancelled_at_=host_now_ns();j["status"]="cancelling";j["error"]="正在取消，未发布文件不会视为导出完成";
  }
  else {cleanup_staging(j);j["status"]="cancelled";j["source_reference"]=false;j["error"]="";}
  persist(j);jobs_[id]=j;return j;
}
json ExportJobs::retry(const std::string&id){auto j=get(id);if(j.value("status","")!="failed")return j;auto path=root_/id/"cancel.json";if(fs::exists(path))fs::remove(path);j["status"]="queued";if(!j.value("preparation_complete",true)){auto generation=number(j,"preparation_generation",1)+1;j["preparation_generation"]=dec(generation);if(!resource_paused_&&fs::exists(root_/id/"hold.json"))fs::remove(root_/id/"hold.json");j["preparation_cancel_path"]=utf8_path(root_/id/from_utf8("prepare-cancel-"+dec(generation)+".json"));j["status"]="preparing";}j["progress"]=0;j["error"]="";persist(j);jobs_[id]=j;return j;}
void ExportJobs::set_resource_pressure(bool paused,const std::string&reason){
  if(resource_paused_==paused&&resource_reason_==reason)return;
  resource_paused_=paused;resource_reason_=reason;
  if(!running_.empty()){
    auto hold=root_/running_/"hold.json";
    if(paused)export_write_json(hold,{{"paused",true},{"reason",reason}});
    else if(fs::exists(hold))fs::remove(hold);
  }
  for(auto&[id,j]:jobs_)if(!j.value("preparation_complete",true)){
    auto hold=root_/id/"hold.json";
    if(paused&&j.value("status","")=="preparing")export_write_json(hold,{{"paused",true},{"reason",reason}});
    else if(!paused&&fs::exists(hold))fs::remove(hold);
  }
}
void ExportJobs::tick(bool allow_start){
  for(auto it=cleanup_.begin();it!=cleanup_.end();)if(it->second.wait_for(std::chrono::seconds(0))==std::future_status::ready){auto error=it->second.get();if(!error.empty()&&jobs_.contains(it->first)){auto&j=jobs_.at(it->first);j["error"]="已取消，暂存清理待重试："+error;persist(j);}it=cleanup_.erase(it);}else ++it;
  if(process_){auto&j=jobs_.at(running_);auto progress=root_/running_/"progress.json";if(fs::exists(progress)){try{auto p=export_read_json(progress);if(j.value("status","")!="cancelling"){j["status"]=p.value("status","generating");j["progress"]=p.value("progress",0);}j["html_status"]=p.value("html_status","pending");j["xlsx_status"]=p.value("xlsx_status","pending");}catch(const std::exception&){}}
    // Leave time for process teardown and staging cleanup inside the 1 s
    // cancellation budget; normal checkpoints run every 20 ms.
    if(cancelled_at_&&host_now_ns()-cancelled_at_>250'000'000ULL&&!process_->exited())process_->terminate();
    if(!process_->exited())return;
    bool cancelled=cancelled_at_!=0;auto result=root_/running_/"result.json";json r=json::object();if(fs::exists(result)){try{r=export_read_json(result);}catch(const std::exception&){}}
    if(!(r.value("status","")=="succeeded"&&recover_published(j))){
      const bool published=fs::exists(path_field(j,"final_dir")/"manifest.json");
      j["status"]=published&&r.empty()?"queued":cancelled&&!published?"cancelled":"failed";j["error"]=r.value("error",process_->error_text().empty()?"导出组件未完成校验与发布":process_->error_text());j["source_reference"]=!cancelled||published;if(cancelled&&!published)cleanup_staging(j);
    }
    persist(j);process_.reset();running_.clear();cancelled_at_=0;
  }
  if(!allow_start||resource_paused_)return;
  for(auto&[id,j]:jobs_){if(j.value("status","")!="queued")continue;
    try { if(sha256_file(path_field(j,"snapshot_path"))!=j.at("snapshot_sha256").get<std::string>())throw Error("snapshot_changed","报告快照校验失败，不能更换内容重试");
      for(const auto*name:{"result.json","progress.json","commit.lock","hold.json"}){auto old=root_/id/name;if(fs::exists(old))fs::remove(old);}
      verify_worker_contract(worker_);running_=id;j["status"]="generating";j["progress"]=1;persist(j);process_=std::make_unique<Process>(worker_,std::vector<std::string>{"--job",utf8_path(root_/id/"job.json")});
    }catch(const std::exception&e){j["status"]="failed";j["error"]=e.what();persist(j);running_.clear();}break;
  }
}
}
