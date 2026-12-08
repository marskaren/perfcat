#include "perfcat/component_contract.hpp"
#include <iostream>
#include "perfcat/archive_jobs.hpp"
#include <fstream>

namespace perfcat {
namespace {
bool terminal(const json& job){auto status=job.value("status","");return status=="succeeded"||status=="failed"||status=="cancelled";}
fs::path path(const json& job,const char* key){return from_utf8(job.at(key).get<std::string>());}
bool safe_id(const std::string& id){return !id.empty()&&id.size()<=80&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos;}
}
ArchiveJobs::ArchiveJobs(fs::path worker,fs::path root,fs::path records):worker_(std::move(worker)),root_(fs::absolute(root).lexically_normal()),records_(fs::absolute(records).lexically_normal()){
  archive_check_local_path(root_);archive_check_local_path(records_);fs::create_directories(root_);fs::create_directories(records_);
  for(auto&entry:fs::directory_iterator(root_)){
    if(!entry.is_directory()||entry.is_symlink()||!fs::exists(entry.path()/"job.json"))continue;
    try{auto job=export_read_json(entry.path()/"job.json");auto id=job.at("id").get<std::string>();if(!safe_id(id)||entry.path().filename()!=from_utf8(id))continue;
      if(!terminal(job)){if(fs::exists(path(job,"final_path"))){job["status"]="queued";job["error"]="正在校验已发布归档/记录并恢复历史索引";}else{job["status"]="failed";job["error"]="归档作业已中断，未发布正常记录；可重新导入或重试导出";cleanup(job);}persist(job);}
      else if(job.value("cleanup_pending",false)){cleanup(job);persist(job);}
      jobs_[id]=job;commands_[job.value("command_id","")]=id;
    }catch(const std::exception&){/* Quarantine malformed journals by leaving them untouched. */}
  }
}
ArchiveJobs::~ArchiveJobs(){if(process_)process_->terminate();}
void ArchiveJobs::persist(const json& job){export_write_json(root_/job.at("id").get<std::string>()/"job.json",job);}
void ArchiveJobs::cleanup(json& job){
  try{
    const auto id=job.at("id").get<std::string>();if(!safe_id(id))throw Error("archive_ownership","归档作业身份无效");
    auto stage=path(job,"staging_path");auto parent=job.value("kind","")=="import"?records_:path(job,"final_path").parent_path();
    auto expected=job.value("kind","")=="import"?".import-"+id:".perfcat-archive-"+id+".tmp";
    if(stage.parent_path()!=parent||stage.filename()!=from_utf8(expected))throw Error("archive_ownership","暂存路径不属于当前作业");
    archive_check_local_path(parent);if(fs::exists(stage)){archive_check_local_path(stage);if(fs::is_directory(stage))fs::remove_all(stage);else fs::remove(stage);}
    auto scratch=root_/id/"work";archive_check_local_path(scratch);if(fs::exists(scratch))fs::remove_all(scratch);
    job["cleanup_pending"]=false;job["reserved_bytes"]="0";
  }catch(const std::exception& error){job["cleanup_pending"]=true;job["cleanup_error"]=error.what();}
}
json ArchiveJobs::export_record(const json& record,const fs::path& sealed_db,const fs::path& output_file,const std::string& command,const std::string& storage_layout,const std::string& display_root){
  if(commands_.contains(command))return {{"job_id",commands_.at(command)}};
  if(record.value("lifecycle","")!="ended"||number(record,"sealed_data_revision")==0||(record.value("persistence","")!="committed"&&record.value("persistence","")!="recovered_partial"))throw Error("not_sealed","请先结束并保存记录再导出数据包");
  size_t pending=0;for(auto&[id,job]:jobs_)if(!terminal(job))pending++;if(pending>=11)throw Error("archive_queue_full","归档导出队列已满");
  if(!fs::is_regular_file(worker_))throw Error("worker_missing","归档组件缺失，请修复安装");
  auto output=fs::absolute(output_file).lexically_normal();if(output.extension()!=L".aprof")throw Error("archive_extension","可导入数据包必须使用.aprof扩展名");archive_check_local_path(output);if(fs::exists(output))throw Error("archive_exists","目标文件已存在，请选择新的文件名；不会覆盖现有数据包");
  std::error_code directory_error;fs::create_directories(output.parent_path(),directory_error);if(directory_error)throw Error("export_path","无法创建数据包目录，请检查程序所在文件夹的写入权限和剩余空间："+utf8_path(output.parent_path()));auto id=unique_id();auto dir=root_/id;fs::create_directory(dir);
  if(storage_layout!="row_blocks_v1"&&storage_layout!="sqlite_snapshot_v1")throw Error("archive_layout","归档存储布局不受支持");auto frozen=archive_public_record(record);export_write_json(dir/"snapshot.json",frozen);
  json job={{"id",id},{"command_id",command},{"kind","export"},{"status","queued"},{"progress",0},{"record_id",record.at("id")},{"source_reference",true},{"source_database",utf8_path(fs::absolute(sealed_db))},{"snapshot_path",utf8_path(dir/"snapshot.json")},{"snapshot_sha256",sha256_file(dir/"snapshot.json")},{"final_path",utf8_path(output)},{"staging_path",utf8_path(output.parent_path()/from_utf8(".perfcat-archive-"+id+".tmp"))},{"record_root",utf8_path(records_)},{"error",""}};
  job["display_path"]=display_root.empty()?utf8_path(output):display_root+"/"+utf8_path(output.parent_path().filename())+"/"+utf8_path(output.filename());
  job["storage_layout"]=storage_layout;persist(job);jobs_[id]=job;commands_[command]=id;return {{"job_id",id}};
}
json ArchiveJobs::import_record(const fs::path& source_file,const std::string& command,bool force_copy,const fs::path& catalog_database,bool recover_partial,const std::string& expected_archive_sha256){
  if(commands_.contains(command))return {{"job_id",commands_.at(command)}};
  if(busy())throw Error("maintenance_busy","已有归档作业，请待其结束后重新提交导入；没有创建排队导入任务");
  if(!fs::is_regular_file(worker_))throw Error("worker_missing","归档组件缺失，请修复安装");
  auto source=fs::absolute(source_file).lexically_normal();archive_check_local_path(source);if(!fs::is_regular_file(source))throw Error("archive_missing","找不到归档文件");if(fs::file_size(source)>ArchiveLimits::compressed)throw Error("archive_quota","压缩文件超过16GiB导入上限");
  if(recover_partial){bool previewed=false;for(auto&[prior_id,prior]:jobs_)if(prior.value("status","")=="failed"&&prior.value("source_archive","")==utf8_path(source)&&prior.contains("recovery_preview")&&prior["recovery_preview"].value("recoverable",false)&&prior["recovery_preview"].value("archive_sha256","")==expected_archive_sha256)previewed=true;if(!previewed||expected_archive_sha256.size()!=64)throw Error("recovery_confirmation","请先验证归档并查看可恢复范围，再明确确认导入可恢复部分");}
  auto id=unique_id(),local=unique_id();auto stage=records_/from_utf8(".import-"+id);archive_path_key("session.sqlite",stage);
  json job={{"id",id},{"command_id",command},{"kind","import"},{"status","queued"},{"progress",0},{"source_reference",false},{"source_archive",utf8_path(source)},{"local_record_id",local},{"final_path",utf8_path(records_/local)},{"staging_path",utf8_path(stage)},{"record_root",utf8_path(records_)},{"force_copy",force_copy},{"error",""}};
  if(!catalog_database.empty()){auto catalog=fs::absolute(catalog_database).lexically_normal();archive_check_local_path(catalog);if(!fs::is_regular_file(catalog))throw Error("archive_catalog","历史索引文件不存在");job["catalog_database"]=utf8_path(catalog);}
  job["recover_partial"]=recover_partial;if(recover_partial){job["expected_archive_sha256"]=expected_archive_sha256;job["force_copy"]=true;}
  persist(job);jobs_[id]=job;commands_[command]=id;return {{"job_id",id}};
}
json ArchiveJobs::get(const std::string& id)const{auto found=jobs_.find(id);if(found==jobs_.end())throw Error("archive_missing","找不到归档作业");return found->second;}
json ArchiveJobs::snapshot()const{json result=json::array();for(auto&[id,job]:jobs_)result.push_back(job);return result;}
bool ArchiveJobs::busy()const{for(auto&[id,job]:jobs_)if(!terminal(job))return true;return false;}
json ArchiveJobs::cancel(const std::string& id){
  auto job=get(id);if(job.value("status","")=="succeeded"||job.value("status","")=="cancelled")return job;
  if(fs::exists(path(job,"final_path"))||job.value("status","")=="published_pending_catalog") {job["error"]="发布已开始，取消晚于提交；正在完成校验或历史索引登记";persist(job);jobs_[id]=job;return job;}
  if(job.value("status","")=="failed"){cleanup(job);job["status"]="cancelled";job["source_reference"]=false;persist(job);jobs_[id]=job;return job;}
  if(running_==id){if(cancelled_at_)return job;if(!export_try_claim(root_/id/"commit.lock")){job["status"]="publishing";job["error"]="正在完成发布，取消晚于提交屏障";}else{export_write_json(root_/id/"cancel.json",{{"cancel",true}});cancelled_at_=host_now_ns();job["status"]="cancelling";}}
  else {cleanup(job);job["status"]="cancelled";job["source_reference"]=false;}
  persist(job);jobs_[id]=job;return job;
}
json ArchiveJobs::retry(const std::string& id){auto job=get(id);if(job.value("status","")!="failed")return job;if(job.value("kind","")=="import"&&busy())throw Error("maintenance_busy","已有维护作业，请稍后重试");cleanup(job);if(job.value("cleanup_pending",false))throw Error("archive_cleanup","暂存文件尚未清理，请检查目录权限或空间");job["status"]="queued";job["error"]="";job["progress"]=0;persist(job);jobs_[id]=job;return job;}
json ArchiveJobs::acknowledge_import(const std::string& id){auto job=get(id);if(job.value("status","")=="succeeded")return job;if(job.value("status","")!="published_pending_catalog")throw Error("archive_state","只有已经发布并登记历史索引的导入可以确认");job["status"]="succeeded";job["progress"]=100;job["source_reference"]=false;job["error"]="";persist(job);jobs_[id]=job;return job;}
void ArchiveJobs::tick(bool allow_start){
  if(process_){auto&job=jobs_.at(running_);auto dir=root_/running_;if(fs::exists(dir/"progress.json")){try{auto progress=export_read_json(dir/"progress.json");if(!cancelled_at_){job["status"]=progress.value("status","validating");job["progress"]=progress.value("progress",0);}job["reserved_bytes"]=progress.value("reserved_bytes",std::string("0"));}catch(const std::exception&){}}
    if(cancelled_at_&&host_now_ns()-cancelled_at_>=2'000'000'000ULL&&!process_->exited())process_->terminate();if(!process_->exited())return;
    json result=json::object();try{if(fs::exists(dir/"result.json"))result=export_read_json(dir/"result.json");}catch(const std::exception&){}
    auto status=result.value("status","");
    if(status=="succeeded"&&job.value("kind","")=="export"){job["status"]="succeeded";job["progress"]=100;job["source_reference"]=false;job["archive_sha256"]=result.at("archive_sha256");job["error"]="";cleanup(job);}
    else if(status=="published_pending_catalog"&&job.value("kind","")=="import"){
      auto published=from_utf8(result.at("published_dir"));auto record=result.at("record");auto local=record.at("id").get<std::string>();bool trusted_duplicate=result.value("duplicate",false)&&result.value("catalog_verified",false)&&job.contains("catalog_database");if(!safe_id(local)||(published.parent_path()!=records_&&!trusted_duplicate)||published.filename()!=from_utf8(local)||record.value("data_path","")!=utf8_path(published)){job["status"]="failed";job["error"]="导入worker返回不属于管理目录或可信历史索引的记录";}else {job["status"]=status;job["record"]=record;job["local_record_id"]=local;job["published_dir"]=utf8_path(published);job["final_path"]=utf8_path(published);job["manifest_sha256"]=result.at("manifest_sha256");job["archive_sha256"]=result.at("archive_sha256");job["duplicate"]=result.value("duplicate",false);job["catalog_verified"]=result.value("catalog_verified",false);job["progress"]=99;job["error"]="等待历史索引提交";}
      if(job.value("status","")=="published_pending_catalog"){job["publication_file"]=result.value("publication_file",std::string("import-publication.json"));if(result.contains("duplicate_source"))job["duplicate_source"]=result.at("duplicate_source");}
    }else if(fs::exists(path(job,"final_path"))&&result.empty()){job["status"]="queued";job["error"]="发布后结果未写入，将在独立进程校验恢复";}
    else {job["status"]=cancelled_at_&&!fs::exists(path(job,"final_path"))?"cancelled":"failed";job["error"]=result.value("error",process_->error_text().empty()?"归档worker未完成校验发布":process_->error_text());if(result.contains("recovery_preview"))job["recovery_preview"]=result["recovery_preview"];job["source_reference"]=job.value("kind","")=="export"&&job["status"]!="cancelled";cleanup(job);}
    persist(job);process_.reset();running_.clear();cancelled_at_=0;
  }
  if(!allow_start)return;
  for(auto&[id,job]:jobs_){if(job.value("status","")!="queued")continue;
    try{verify_worker_contract(worker_);auto dir=root_/id;for(auto name:{"result.json","progress.json","commit.lock","cancel.json"})if(fs::exists(dir/name))fs::remove(dir/name);job["status"]="preflight";job["progress"]=1;persist(job);running_=id;process_=std::make_unique<Process>(worker_,std::vector<std::string>{"--job",utf8_path(dir/"job.json")});}
    catch(const std::exception&error){job["status"]="failed";job["error"]=error.what();persist(job);running_.clear();}break;
  }
}
}
