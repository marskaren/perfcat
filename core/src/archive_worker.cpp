#include "perfcat/component_contract.hpp"
#include <iostream>
#include "perfcat/archive_jobs.hpp"
#include "perfcat/data_schema.hpp"
#include "sqlite3.h"
#include "zip.h"
#include "unzip.h"
#include <algorithm>
#include <fstream>
#include <functional>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <map>
#include <set>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include "iowin32.h"
#endif

using namespace perfcat;
namespace {
using Check = std::function<void()>;
fs::path field(const json& value,const char* key){return from_utf8(value.at(key).get<std::string>());}
void must(bool okay,const char* code,const char* message){if(!okay)throw Error(code,message);}
struct Sqlite {
  sqlite3* db{};
  Sqlite(const fs::path& file,bool write=false){int rc=sqlite3_open_v2(utf8_path(file).c_str(),&db,write?SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE:SQLITE_OPEN_READONLY,nullptr);if(rc!=SQLITE_OK){std::string message=db?sqlite3_errmsg(db):"open failed";if(db)sqlite3_close(db);db=nullptr;throw Error("archive_sqlite",message);}
    sqlite3_busy_timeout(db,1000);sqlite3_db_config(db,SQLITE_DBCONFIG_TRUSTED_SCHEMA,0,nullptr);sqlite3_db_config(db,SQLITE_DBCONFIG_DEFENSIVE,1,nullptr);sqlite3_limit(db,SQLITE_LIMIT_LENGTH,8*1024*1024);sqlite3_limit(db,SQLITE_LIMIT_SQL_LENGTH,1024*1024);
  }
  ~Sqlite(){if(db)sqlite3_close(db);}
  void exec(const char* sql){char* message=nullptr;int rc=sqlite3_exec(db,sql,nullptr,nullptr,&message);std::string error=message?message:"";sqlite3_free(message);if(rc!=SQLITE_OK)throw Error("archive_sqlite",error);}
};
struct Query {
  sqlite3_stmt* statement{};sqlite3* db{};
  Query(sqlite3* database,const char* sql):db(database){if(sqlite3_prepare_v2(db,sql,-1,&statement,nullptr)!=SQLITE_OK)throw Error("archive_sqlite",sqlite3_errmsg(db));}
  ~Query(){sqlite3_finalize(statement);}
  bool next(){int rc=sqlite3_step(statement);if(rc==SQLITE_ROW)return true;if(rc!=SQLITE_DONE)throw Error("archive_sqlite",sqlite3_errmsg(db));return false;}
  std::string text(int col){auto value=sqlite3_column_text(statement,col);return value?reinterpret_cast<const char*>(value):"";}
};
std::string hash_file(const fs::path& file,const Check& check){
#ifdef _WIN32
  BCRYPT_ALG_HANDLE algorithm{};BCRYPT_HASH_HANDLE hash{};std::vector<unsigned char> object;must(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0,"archive_hash","无法初始化SHA-256");
  try{DWORD object_size=0,used=0;must(BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&object_size),sizeof object_size,&used,0)==0,"archive_hash","无法分配SHA-256状态");object.resize(object_size);must(BCryptCreateHash(algorithm,&hash,object.data(),object_size,nullptr,0,0)==0,"archive_hash","无法创建SHA-256状态");
    std::ifstream input(file,std::ios::binary);must(static_cast<bool>(input),"archive_io","无法读取待校验文件");std::vector<unsigned char> buffer(ArchiveLimits::block);while(input){check();input.read(reinterpret_cast<char*>(buffer.data()),static_cast<std::streamsize>(buffer.size()));auto count=input.gcount();if(count)must(BCryptHashData(hash,buffer.data(),static_cast<ULONG>(count),0)==0,"archive_hash","SHA-256读取失败");}must(input.eof(),"archive_io","读取文件时出现I/O错误");std::array<unsigned char,32> digest{};must(BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)==0,"archive_hash","SHA-256结束失败");BCryptDestroyHash(hash);hash=nullptr;BCryptCloseAlgorithmProvider(algorithm,0);algorithm=nullptr;std::string result;constexpr char hex[]="0123456789abcdef";for(auto byte:digest){result+=hex[byte>>4];result+=hex[byte&15];}return result;
  }catch(...){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);throw;}
#else
  check();return sha256_file(file);
#endif
}
void free_space(const fs::path& directory,uint64_t need){auto available=fs::space(directory).available;must(need<=UINT64_MAX-ArchiveLimits::reserve&&available>=need+ArchiveLimits::reserve,"archive_space","目标磁盘空间不足：需要预计解包/影子副本空间加2GiB预留");}
void write_metadata(Sqlite& db,const json& record){Query update(db.db,"UPDATE metadata SET json=?1 WHERE id=1");auto encoded=record.dump();sqlite3_bind_text(update.statement,1,encoded.data(),static_cast<int>(encoded.size()),SQLITE_TRANSIENT);update.next();must(sqlite3_changes(db.db)==1,"archive_sqlite","记录元数据行缺失");}
void validate_schema_objects(sqlite3* db,const Check& check,bool source=false){
  std::set<std::string> required{"metadata","samples","markers","frames"};
  Query objects(db,"SELECT name,type,tbl_name FROM sqlite_schema WHERE name NOT LIKE 'sqlite_%'");
  while(objects.next()){check();auto name=objects.text(0),type=objects.text(1),table=objects.text(2);
    if(type=="table")must(required.erase(name)==1||(source&&(name=="raw_blocks"||name=="committed_watermark"||name=="frame_batches")),"archive_schema","SQLite包含未知表或缺少预期表");
    else must(type=="index"&&((name=="frames_time"&&table=="frames")||(name=="samples_time"&&table=="samples")||
        (source&&table=="frames"&&(name=="frames_by_sequence"||name=="frames_by_segment"))||
        (source&&table=="frame_batches"&&(name=="frame_batches_end"||name=="frame_batches_span"))),"archive_schema","SQLite包含非白名单索引、视图或触发器");
  }
  must(required.empty(),"archive_schema","SQLite缺少会话原始数据表");
}
json validate_database(const fs::path& file,const json& expected,const Check& check,bool source_layout=false){
  Sqlite db(file);Query version(db.db,"PRAGMA user_version");must(version.next(),"archive_version","缺少数据版本");int data_version=sqlite3_column_int(version.statement,0);must((data_version==1||data_version==2)&&data_version==expected.value("data_schema_version",1),"archive_version","SQLite 与记录版本不一致或不受支持");
  validate_schema_objects(db.db,check,source_layout);
  Query integrity(db.db,"PRAGMA integrity_check");must(integrity.next()&&integrity.text(0)=="ok"&&!integrity.next(),"archive_integrity","SQLite完整性校验失败");Query foreign_keys(db.db,"PRAGMA foreign_key_check");must(!foreign_keys.next(),"archive_integrity","SQLite引用完整性校验失败");
  Query meta(db.db,"SELECT json FROM metadata WHERE id=1");must(meta.next(),"archive_identity","SQLite缺少记录元数据");auto record=json::parse(meta.text(0));for(auto key:{"id","sealed_data_revision","analysis_revision","metadata_revision"})must(record.at(key)==expected.at(key),"archive_identity","SQLite记录身份/版本与清单不一致");must(record.value("lifecycle","")=="ended"&&number(record,"sealed_data_revision")>0,"archive_state","归档不能恢复为活动采集");
  must(archive_public_record(record)==archive_public_record(expected),"archive_identity","SQLite完整记录配置与冻结元数据不一致");
  auto selected=record.at("selected_metrics").get<std::set<std::string>>();must(!selected.empty()&&selected.size()<=100,"archive_metrics","所选指标集合无效");
  const bool frame_selected=selected.contains("fps")||selected.contains("frame_interval")||selected.contains("slow_frames")||selected.contains("long_frames")||selected.contains("system_jank")||selected.contains("tool_jank")||selected.contains("tool_big_jank");
  Query samples(db.db,"SELECT sequence,host_ns,json FROM samples ORDER BY sequence");uint64_t last=0;while(samples.next()){check();auto sequence=sqlite3_column_int64(samples.statement,0),host=sqlite3_column_int64(samples.statement,1);must(sequence>0&&static_cast<uint64_t>(sequence)>last&&host>=0,"archive_schema","采样序号/索引时间无效");last=static_cast<uint64_t>(sequence);auto sample=json::parse(samples.text(2));must(number(sample,"sequence")==last&&number(sample,"host_timestamp_ns")==static_cast<uint64_t>(host),"archive_schema","采样JSON与索引序号/时间不一致");must(sample.contains("metrics")&&sample["metrics"].is_object(),"archive_schema","采样缺少指标对象");for(auto it=sample["metrics"].begin();it!=sample["metrics"].end();++it)must(selected.contains(it.key()),"archive_metrics","归档包含未选择的指标");if(sample.contains("raw")&&sample["raw"].contains("frames")&&!sample["raw"]["frames"].empty())must(frame_selected,"archive_metrics","未选择帧指标的记录含逐帧数据");}
  Query markers(db.db,"SELECT id,host_ns,json FROM markers ORDER BY host_ns");while(markers.next()){check();auto marker=json::parse(markers.text(2));auto host=sqlite3_column_int64(markers.statement,1);must(marker.value("id","")==markers.text(0)&&host>=0&&number(marker,"host_time_ns")==static_cast<uint64_t>(host),"archive_schema","场景索引身份或时间不一致");}
  Query orphan(db.db,"SELECT 1 FROM frames LEFT JOIN samples ON samples.sequence=frames.sequence WHERE samples.sequence IS NULL LIMIT 1");must(!orphan.next(),"archive_schema","逐帧记录引用不存在的采样序号");
  Query frames(db.db,"SELECT sequence,host_ns,timestamp_ns,interval_ns,slow,segment FROM frames ORDER BY host_ns");while(frames.next()){check();must(frame_selected&&sqlite3_column_int64(frames.statement,1)>=0&&sqlite3_column_int64(frames.statement,2)>=0&&!frames.text(5).empty(),"archive_schema","逐帧时间/来源分段或所选指标无效");if(sqlite3_column_type(frames.statement,3)!=SQLITE_NULL)must(sqlite3_column_int64(frames.statement,3)>=0,"archive_schema","逐帧间隔无效");if(sqlite3_column_type(frames.statement,4)!=SQLITE_NULL){auto slow=sqlite3_column_int(frames.statement,4);must(slow==0||slow==1,"archive_schema","逐帧慢帧判定无效");}}
  std::set<std::string> frame_columns;{Query columns(db.db,"PRAGMA table_info(frames)");while(columns.next())frame_columns.insert(columns.text(1));}
  must(supported_frame_columns(frame_columns,data_version),"archive_schema","帧字段集合与数据版本不一致");
  must(frame_columns.contains("jank")==frame_columns.contains("jank_evidence"),"archive_schema","系统Jank分类与证据列不完整");
  if(frame_columns.contains("jank")){
    Query classified(db.db,"SELECT jank,jank_evidence FROM frames");while(classified.next()){
      check();bool known=sqlite3_column_type(classified.statement,0)!=SQLITE_NULL;json evidence=nullptr;
      if(sqlite3_column_type(classified.statement,1)!=SQLITE_NULL){evidence=json::parse(classified.text(1));must(evidence.is_object(),"archive_schema","系统Jank证据格式无效");}
      if(known){auto value=sqlite3_column_int(classified.statement,0);must(selected.contains("system_jank")&&sqlite3_column_type(classified.statement,0)==SQLITE_INTEGER&&(value==0||value==1),"archive_schema","系统Jank分类值无效");must(evidence.is_object()&&evidence.value("population_valid",false)&&evidence.contains("jank")&&evidence["jank"].is_boolean()&&int(evidence["jank"].get<bool>())==value,"archive_schema","系统Jank分类与证据不一致");}
    }
  }
  if(data_version==2){
    Query rows(db.db,"SELECT tool_jank,tool_big_jank,tool_jank_epoch,tool_jank_status,tool_jank_prev3_sum_ns,interval_ns,interval_valid FROM frames");while(rows.next()){
      check();json frame=json::object();int column=0;for(auto key:{"tool_jank","tool_big_jank","tool_jank_epoch","tool_jank_status","tool_jank_prev3_sum_ns","interval_ns","interval_valid"}){auto kind=sqlite3_column_type(rows.statement,column);frame[key]=kind==SQLITE_NULL?json(nullptr):(column==2||column==3)?json(rows.text(column)):json(sqlite3_column_int64(rows.statement,column));++column;}validate_tool_frame(frame,selected);
    }
  }
  return record;
}
void backup_database(const fs::path& source,const fs::path& destination,const json& record,const Check& check){
  Sqlite input(source),output(destination,true);validate_schema_objects(input.db,check,true);Query meta(input.db,"SELECT json FROM metadata WHERE id=1");must(meta.next(),"archive_source","源数据库元数据缺失");auto current=json::parse(meta.text(0));for(auto key:{"id","sealed_data_revision"})must(current.at(key)==record.at(key),"archive_source_changed","源记录数据版本不匹配冻结快照");
  auto backup=sqlite3_backup_init(output.db,"main",input.db,"main");must(backup!=nullptr,"archive_backup","无法创建SQLite一致备份");int rc=SQLITE_OK;auto begin=host_now_ns();try{while((rc=sqlite3_backup_step(backup,256))!=SQLITE_DONE){check();must(rc==SQLITE_OK||rc==SQLITE_BUSY||rc==SQLITE_LOCKED,"archive_backup","SQLite备份失败");if(rc!=SQLITE_OK){must(host_now_ns()-begin<30'000'000'000ULL,"archive_backup","SQLite备份等待超时");std::this_thread::sleep_for(std::chrono::milliseconds(10));}}auto finished=sqlite3_backup_finish(backup);backup=nullptr;must(finished==SQLITE_OK,"archive_backup","SQLite备份未提交");}catch(...){if(backup)sqlite3_backup_finish(backup);throw;}
  validate_schema_objects(output.db,check,true);output.exec("PRAGMA journal_mode=DELETE; PRAGMA secure_delete=ON; DROP TABLE IF EXISTS raw_blocks; DROP TABLE IF EXISTS committed_watermark; DROP TABLE IF EXISTS frame_batches; DROP INDEX IF EXISTS frames_by_sequence; DROP INDEX IF EXISTS frames_by_segment;");write_metadata(output,record);check();output.exec("VACUUM;");check();
}
struct ZipReader {
  unzFile value{};
  explicit ZipReader(const fs::path& path){
#ifdef _WIN32
    zlib_filefunc64_def callbacks{};fill_win32_filefunc64W(&callbacks);value=unzOpen2_64(path.c_str(),&callbacks);
#else
    value=unzOpen64(utf8_path(path).c_str());
#endif
    must(value!=nullptr,"archive_zip","归档不是可读取的ZIP64容器");
  }
  ~ZipReader(){if(value)unzClose(value);}
};
struct Entry {std::string name;uint64_t bytes{};};
std::vector<Entry> inspect_zip(ZipReader& zip,const fs::path& stage,const Check& check){
  std::vector<Entry> entries;std::set<std::wstring> identities;uint64_t total=0;int rc=unzGoToFirstFile(zip.value);
  while(rc==UNZ_OK){check();must(entries.size()<ArchiveLimits::entries,"archive_quota","归档条目超过100000个上限");unz_file_info64 info{};must(unzGetCurrentFileInfo64(zip.value,&info,nullptr,0,nullptr,0,nullptr,0)==UNZ_OK,"archive_zip","ZIP目录无效");must(info.size_filename>0&&info.size_filename<=4096,"archive_path","ZIP路径过长");std::string name(info.size_filename,'\0');must(unzGetCurrentFileInfo64(zip.value,&info,name.data(),static_cast<uLong>(name.size()),nullptr,0,nullptr,0)==UNZ_OK,"archive_zip","ZIP文件名无效");auto key=archive_path_key(name,stage);must(identities.insert(key).second,"archive_duplicate_path","归档含大小写折叠后重复路径");
    auto mode=(info.external_fa>>16)&0170000;must((mode==0||mode==0100000)&&(info.external_fa&0x410)==0,"archive_link","归档禁止符号链接、目录链接及特殊文件");must((info.flag&1)==0,"archive_encrypted","不支持加密归档");must(info.uncompressed_size<=ArchiveLimits::file&&total<=ArchiveLimits::expanded-info.uncompressed_size,"archive_quota","归档超过单文件16GiB或解包总量64GiB上限");total+=info.uncompressed_size;entries.push_back({name,info.uncompressed_size});rc=unzGoToNextFile(zip.value);
  }
  must(rc==UNZ_END_OF_LIST_OF_FILE&&!entries.empty(),"archive_zip","ZIP目录未完整结束");free_space(stage.parent_path(),total);return entries;
}
std::string read_entry(ZipReader& zip,const Entry& entry,const fs::path& output,uint64_t& actual_total,const Check& check){
  auto located=unzLocateFile(zip.value,entry.name.c_str(),1);must(located!=UNZ_ERRNO,"archive_io","定位ZIP条目时发生I/O错误");must(located==UNZ_OK,"archive_zip","无法定位ZIP条目");auto opened_status=unzOpenCurrentFile(zip.value);must(opened_status!=UNZ_ERRNO,"archive_io","打开ZIP条目时发生I/O错误");must(opened_status!=UNZ_INTERNALERROR&&opened_status!=Z_MEM_ERROR,"archive_resource","无法分配ZIP解压资源");must(opened_status==UNZ_OK,"archive_zip","无法打开ZIP条目");bool opened=true;std::string memory;std::ofstream target;
  try{if(output.empty())must(entry.bytes<=16*1024*1024,"archive_manifest","清单超过16MiB解析上限");else{archive_check_local_path(output);fs::create_directories(output.parent_path());target.open(output,std::ios::binary|std::ios::trunc);target.exceptions(std::ios::failbit|std::ios::badbit);}
    std::vector<char> buffer(ArchiveLimits::block);uint64_t actual=0;int count=0;while((count=unzReadCurrentFile(zip.value,buffer.data(),static_cast<unsigned>(buffer.size())))>0){check();must(actual<=entry.bytes&&static_cast<uint64_t>(count)<=entry.bytes-actual,"archive_size","实际解压量超过ZIP目录/清单声明");must(actual_total<=ArchiveLimits::expanded-static_cast<uint64_t>(count),"archive_quota","实际解压总量超过64GiB上限");actual+=count;actual_total+=count;if(output.empty())memory.append(buffer.data(),count);else{free_space(output.parent_path(),0);target.write(buffer.data(),count);}}
    must(count!=UNZ_ERRNO,"archive_io","读取ZIP条目时发生I/O错误");must(count!=UNZ_INTERNALERROR&&count!=Z_MEM_ERROR,"archive_resource","ZIP解压资源不足");must(count==0&&actual==entry.bytes,"archive_size","实际解压大小与声明不一致");int closed=unzCloseCurrentFile(zip.value);opened=false;must(closed!=UNZ_ERRNO,"archive_io","关闭ZIP条目时发生I/O错误");must(closed==UNZ_OK,"archive_crc","ZIP CRC校验失败");if(target.is_open()){target.close();export_sync_file(output);}return memory;
  }catch(...){if(opened)unzCloseCurrentFile(zip.value);throw;}
}
json inspect_manifest(ZipReader& zip,const std::vector<Entry>& entries,const Check& check){
  auto manifest_entry=std::find_if(entries.begin(),entries.end(),[](auto&e){return e.name=="manifest.json";});must(manifest_entry!=entries.end(),"archive_manifest","归档缺少顶层manifest.json");uint64_t bytes=0;auto manifest=json::parse(read_entry(zip,*manifest_entry,{},bytes,check));archive_check_manifest(manifest);bool blocks=manifest.value("storage_layout","sqlite_snapshot_v1")=="row_blocks_v1";
  std::set<std::string> allowed{"manifest.json"};for(auto&file:manifest["files"]){auto name=file.at("path").get<std::string>();allowed.insert(name);auto found=std::find_if(entries.begin(),entries.end(),[&](auto&e){return e.name==name;});if(!blocks||!file.contains("table"))must(found!=entries.end()&&found->bytes==number(file,"bytes"),"archive_size","ZIP实际元数据条目声明与清单不一致");}for(auto&entry:entries)must(allowed.contains(entry.name),"archive_manifest","ZIP包含清单外文件");if(!blocks)must(entries.size()==3,"archive_manifest","旧SQLite快照布局只能包含三个文件");return manifest;
}
#include "archive_blocks.inc"
void verify_identity(const json& manifest,const json& record){must(record.value("data_schema_version",1)==manifest.value("data_schema_version",0),"archive_version","记录与归档数据版本不一致");must(record.at("id")==manifest.at("source_session_id"),"archive_identity","原会话身份与清单不一致");for(auto key:{"sealed_data_revision","analysis_revision","metadata_revision"})must(record.at(key)==manifest.at(key),"archive_identity","归档修订不一致");}
json verify_published(const fs::path& directory,const std::string& expected_job,const Check& check){
  archive_check_local_path(directory);auto publication=export_read_json(directory/"import-publication.json");must(publication.value("format_version",0)==1&&publication.value("status","")=="published_prepared","archive_recovery","导入发布日志无效");if(!expected_job.empty())must(publication.value("job_id","")==expected_job,"archive_recovery","发布目录属于其他作业");
  auto record=publication.at("record");must(directory.filename()==from_utf8(record.at("id")),"archive_recovery","发布目录与本地ID不一致");std::set<std::string> required{"session.sqlite","record.json"};for(auto&name:archive_attachment_names(record))required.insert(name);if(record.contains("recovery_gaps_file")){must(record.at("recovery_gaps_file")=="recovery-gaps.ndjson","archive_recovery","恢复缺口文件引用无效");required.insert("recovery-gaps.ndjson");}for(auto&file:publication.at("files")){auto name=file.at("path").get<std::string>();must(required.erase(name)==1,"archive_recovery","发布日志文件路径重复或不在预期集合");auto path=directory/name;archive_check_local_path(path);must(fs::file_size(path)==number(file,"bytes")&&hash_file(path,check)==file.at("sha256").get<std::string>(),"archive_recovery","发布目录文件校验失败");}
  must(required.empty()&&export_read_json(directory/"record.json")==record,"archive_recovery","发布日志缺少文件或记录元数据不一致");validate_database(directory/"session.sqlite",record,check);record["data_path"]=utf8_path(directory);return {{"status","published_pending_catalog"},{"record",record},{"published_dir",utf8_path(directory)},{"manifest_sha256",hash_file(directory/"import-publication.json",check)},{"publication_file","import-publication.json"},{"archive_sha256",publication.at("archive_sha256")}};
}
json verify_recovered_publication(const fs::path& directory,const json& current,const Check& check){
  archive_check_local_path(directory);auto publication=export_read_json(directory/"recovery-publication.json");
  must(publication.value("schema_version",0)==1&&publication.contains("job_id")&&publication["job_id"].is_string()&&!publication["job_id"].get<std::string>().empty(),"archive_recovery","恢复发布日志版本或作业身份无效");
  auto record=publication.at("record");must(record.value("lifecycle","")=="ended"&&record.value("persistence","")=="recovered_partial"&&record.at("id")==current.at("id")&&directory.filename()==from_utf8(record.at("id"))&&record.at("sealed_data_revision")==current.at("sealed_data_revision")&&record.at("import_source")==current.at("import_source"),"archive_recovery","恢复发布身份或封存来源与历史索引不一致");
  std::set<std::string> required{"session.sqlite"};if(record.contains("recovery_gaps_file")){must(record.at("recovery_gaps_file")=="recovery-gaps.ndjson","archive_recovery","恢复缺口文件引用无效");required.insert("recovery-gaps.ndjson");}
  for(auto&file:publication.at("files")){auto name=file.at("path").get<std::string>();must(required.erase(name)==1,"archive_recovery","恢复发布文件重复或不在预期集合");auto path=directory/name;archive_check_local_path(path);must(fs::file_size(path)==number(file,"bytes")&&hash_file(path,check)==file.at("sha256").get<std::string>(),"archive_recovery","恢复发布文件大小或校验失败");}
  must(required.empty(),"archive_recovery","恢复发布日志缺少必要文件");validate_database(directory/"session.sqlite",record,check,true);
  return {{"status","published_pending_catalog"},{"record",current},{"published_dir",utf8_path(directory)},{"manifest_sha256",hash_file(directory/"recovery-publication.json",check)},{"publication_file","recovery-publication.json"},{"archive_sha256",record.at("import_source").at("archive_sha256")}};
}
json catalog_duplicate(const json& job,const json& manifest,const std::string& archive_hash,const Check& check,const std::string& required_id={}){
  if(!job.contains("catalog_database"))return nullptr;auto catalog=field(job,"catalog_database");archive_check_local_path(catalog);Sqlite db(catalog);Query rows(db.db,"SELECT json FROM records");
  while(rows.next()){check();auto record=json::parse(rows.text(0));if(!record.contains("import_source"))continue;if(!required_id.empty()&&record.value("id","")!=required_id)continue;auto provenance=record.at("import_source");if(provenance.value("archive_sha256","")!=archive_hash||provenance.at("source_session_id")!=manifest.at("source_session_id"))continue;bool same=true;for(auto key:{"sealed_data_revision","analysis_revision","metadata_revision"})same=same&&provenance.at(key)==manifest.at(key);if(!same)continue;
    must(record.value("lifecycle","")=="ended"&&record.value("maintenance_state","")!="deleting"&&record.contains("data_path"),"archive_duplicate_unavailable","同源记录正在维护或位置无效，请先处理现有记录");auto directory=fs::absolute(field(record,"data_path")).lexically_normal();auto result=fs::exists(directory/"recovery-publication.json")?verify_recovered_publication(directory,record,check):verify_published(directory,"",check);must(result.at("archive_sha256")==archive_hash&&result.at("record").at("id")==record.at("id"),"archive_duplicate_identity","历史索引与同源发布记录身份不一致");record["data_path"]=utf8_path(directory);result["record"]=record;result["duplicate"]=true;result["catalog_verified"]=true;result["duplicate_source"]={{"source_session_id",manifest.at("source_session_id")},{"sealed_data_revision",manifest.at("sealed_data_revision")},{"analysis_revision",manifest.at("analysis_revision")},{"metadata_revision",manifest.at("metadata_revision")}};return result;
  }
  return nullptr;
}
void publish_rename(const fs::path& source,const fs::path& destination){must(!fs::exists(destination),"archive_exists","目标已存在，不覆盖其他文件或记录");
#ifdef _WIN32
  must(MoveFileExW(source.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE,"archive_publish","无法原子发布归档文件或记录目录");
#else
  fs::rename(source,destination);
#endif
}
void export_archive(const json& job,const fs::path& jobdir,const Check& check,const std::function<void(const char*,int,uint64_t)>& progress){
  auto snapshot=field(job,"snapshot_path");must(hash_file(snapshot,check)==job.at("snapshot_sha256").get<std::string>(),"snapshot_changed","冻结归档元数据已变化，不能用最新数据替代");auto record=export_read_json(snapshot);auto final=field(job,"final_path"),stage=field(job,"staging_path");archive_check_local_path(final);archive_check_local_path(stage);
  if(fs::exists(final)){auto receipt=export_read_json(jobdir/"publish_prepared.json");must(receipt.value("job_id","")==job.at("id").get<std::string>()&&receipt.value("snapshot_sha256","")==job.at("snapshot_sha256").get<std::string>()&&hash_file(final,check)==receipt.at("archive_sha256").get<std::string>(),"archive_recovery","已发布归档身份/校验失败");export_write_json(jobdir/"result.json",{{"status","succeeded"},{"archive_sha256",receipt.at("archive_sha256")}});return;}
  auto layout=job.value("storage_layout","sqlite_snapshot_v1");bool blocks=layout=="row_blocks_v1";auto source=field(job,"source_database");archive_check_local_path(source);auto size=fs::file_size(source);must((blocks&&size<=UINT64_MAX/3)||(!blocks&&size<=ArchiveLimits::file),"archive_quota","旧快照布局超过16GiB单文件上限，或暂存估算溢出");auto estimated=size*(blocks?3:2);free_space(jobdir,estimated);free_space(final.parent_path(),size);auto work=jobdir/"work";fs::create_directory(work);auto database=work/"session.sqlite";progress("snapshot",8,estimated);backup_database(source,database,record,check);validate_database(database,record,check);export_write_json(work/"record.json",record);
  json files=json::array(),block_index=json::object();if(blocks)block_index=create_row_blocks(database,work,check);std::vector<std::string> metadata_names{"record.json",blocks?"schema.json":"session.sqlite"};if(record.contains("recovery_gaps_file")){must(blocks&&record.at("recovery_gaps_file")=="recovery-gaps.ndjson","archive_recovery","含恢复缺口的记录必须使用独立数据块布局");auto gaps=source.parent_path()/"recovery-gaps.ndjson";archive_check_local_path(gaps);fs::copy_file(gaps,work/"recovery-gaps.ndjson");metadata_names.push_back("recovery-gaps.ndjson");}
#include "archive_attachments.inc"
 uint64_t declared=0;for(auto&name:metadata_names){auto file=work/name;auto bytes=fs::file_size(file);archive_path_key(name,work);must(bytes<=ArchiveLimits::file&&declared<=ArchiveLimits::expanded-bytes,"archive_quota","归档编码前超过配额");declared+=bytes;files.push_back({{"path",name},{"bytes",bytes},{"sha256",hash_file(file,check)}});}if(blocks)for(auto&file:block_index["files"]){files.push_back(file);declared+=number(file,"bytes");}
  json manifest={{"aprof_format_version",attachment_names.empty()?1:2},{"data_schema_version",record.value("data_schema_version",1)},{"storage_layout",layout},{"source_session_id",record.at("id")},{"sealed_data_revision",record.at("sealed_data_revision")},{"analysis_revision",record.at("analysis_revision")},{"metadata_revision",record.at("metadata_revision")},{"selected_metrics",record.at("selected_metrics")},{"algorithm_version",record.value("algorithm_version",std::string("perfcat-statistics-v1"))},{"files",files}};if(blocks)manifest["table_rows"]=block_index["table_rows"];archive_check_manifest(manifest);export_write_json(work/"manifest.json",manifest);must(fs::file_size(work/"manifest.json")<=16*1024*1024,"archive_manifest","归档清单超过16MiB解析上限");progress("encoding",35,declared);
  zipFile zip{};
#ifdef _WIN32
  zlib_filefunc64_def callbacks{};fill_win32_filefunc64W(&callbacks);zip=zipOpen2_64(stage.c_str(),APPEND_STATUS_CREATE,nullptr,&callbacks);
#else
  zip=zipOpen64(utf8_path(stage).c_str(),APPEND_STATUS_CREATE);
#endif
  must(zip!=nullptr,"archive_io","无法创建暂存归档");
  std::vector<std::string> archive_names{"manifest.json"};for(auto&file:files)archive_names.push_back(file.at("path").get<std::string>());
  try{uint64_t actual=0;std::vector<char> buffer(ArchiveLimits::block);for(auto&name:archive_names){check();auto file=work/from_utf8(name);uint64_t expected=fs::file_size(file),seen=0;zip_fileinfo info{};info.external_fa=0100600UL<<16;must(zipOpenNewFileInZip64(zip,name.c_str(),&info,nullptr,0,nullptr,0,nullptr,Z_DEFLATED,Z_DEFAULT_COMPRESSION,1)==ZIP_OK,"archive_zip","无法编码ZIP64条目");std::ifstream input(file,std::ios::binary);must(static_cast<bool>(input),"archive_io","无法读取归档源文件");while(input){check();input.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));auto count=input.gcount();if(count){seen+=count;actual+=count;must(seen<=ArchiveLimits::file&&actual<=ArchiveLimits::expanded,"archive_quota","实际编码大小超过归档配额");must(zipWriteInFileInZip(zip,buffer.data(),static_cast<unsigned>(count))==ZIP_OK,"archive_zip","ZIP写入失败");free_space(stage.parent_path(),0);must(fs::file_size(stage)<=ArchiveLimits::compressed,"archive_quota","压缩归档超过16GiB上限");}}must(input.eof()&&seen==expected,"archive_size","归档源文件在编码期间发生变化");must(zipCloseFileInZip(zip)==ZIP_OK,"archive_zip","ZIP条目提交失败");}auto closed=zipClose(zip,nullptr);zip=nullptr;must(closed==ZIP_OK,"archive_zip","ZIP64目录提交失败");}catch(...){if(zip)zipClose(zip,nullptr);throw;}
  export_sync_file(stage);must(fs::file_size(stage)<=ArchiveLimits::compressed,"archive_quota","压缩归档超过16GiB上限");progress("validating",85,declared);{ZipReader verify(stage);auto entries=inspect_zip(verify,work,check);inspect_manifest(verify,entries,check);uint64_t actual=0;for(auto&entry:entries){if(entry.name=="manifest.json")continue;auto checkfile=work/("verify-"+entry.name);read_entry(verify,entry,checkfile,actual,check);must(hash_file(checkfile,check)==hash_file(work/entry.name,check),"archive_hash","输出ZIP往返校验失败");fs::remove(checkfile);}}
  auto archive_hash=hash_file(stage,check);export_write_json(jobdir/"publish_prepared.json",{{"job_id",job.at("id")},{"snapshot_sha256",job.at("snapshot_sha256")},{"archive_sha256",archive_hash},{"final_path",utf8_path(final)}});progress("publishing",99,declared);check();must(export_try_claim(jobdir/"commit.lock"),"cancelled","取消先于提交，归档未发布");publish_rename(stage,final);export_write_json(jobdir/"result.json",{{"status","succeeded"},{"archive_sha256",archive_hash}});
}
void import_archive(const json& job,const fs::path& jobdir,const Check& check,const std::function<void(const char*,int,uint64_t)>& progress){
  auto final=field(job,"final_path"),stage=field(job,"staging_path"),records=field(job,"record_root");archive_check_local_path(records);
  if(fs::exists(final)){
    json result;
    if(job.value("duplicate",false)){
      auto publication_file=job.value("publication_file",std::string("import-publication.json"));must(publication_file=="import-publication.json"||publication_file=="recovery-publication.json","archive_recovery","重复导入发布日志路径无效");must(job.contains("manifest_sha256")&&job.contains("archive_sha256")&&hash_file(final/publication_file,check)==job.at("manifest_sha256").get<std::string>(),"archive_recovery","重复导入恢复缺少已验证的发布身份");
      if(job.value("catalog_verified",false)){auto source=job.contains("duplicate_source")?job.at("duplicate_source"):export_read_json(final/"import-publication.json").at("source_manifest");result=catalog_duplicate(job,source,job.at("archive_sha256"),check,job.at("local_record_id"));must(!result.is_null()&&result.at("published_dir")==utf8_path(final)&&result.at("manifest_sha256")==job.at("manifest_sha256"),"archive_recovery","已移动的重复导入记录不再与历史索引一致");}
      else {must(publication_file=="import-publication.json","archive_recovery","恢复记录必须通过可信历史索引核验");result=verify_published(final,"",check);result["duplicate"]=true;}
      must(result.at("archive_sha256")==job.at("archive_sha256")&&result.at("record").at("id")==job.at("local_record_id"),"archive_recovery","重复导入恢复来源身份不一致");
    }else result=verify_published(final,job.at("id"),check);
    export_write_json(jobdir/"result.json",result);return;
  }
  auto source=field(job,"source_archive");archive_check_local_path(source);must(fs::file_size(source)<=ArchiveLimits::compressed,"archive_quota","压缩归档超过16GiB上限");progress("validating_archive",3,0);auto archive_hash=hash_file(source,check);if(job.value("recover_partial",false))must(archive_hash==job.value("expected_archive_sha256",""),"archive_source_changed","源归档与用户确认的恢复预览不一致，请重新校验");ZipReader zip(source);auto entries=inspect_zip(zip,stage,check);auto manifest=inspect_manifest(zip,entries,check);bool blocks=manifest.value("storage_layout","sqlite_snapshot_v1")=="row_blocks_v1";
  if(!job.value("force_copy",false)){auto known=catalog_duplicate(job,manifest,archive_hash,check);if(!known.is_null()){must(hash_file(source,check)==archive_hash,"archive_source_changed","源归档在重复身份校验期间发生变化");export_write_json(jobdir/"result.json",known);return;}for(auto&entry:fs::directory_iterator(records)){check();if(!entry.is_directory()||entry.is_symlink()||entry.path().filename().wstring().front()==L'.'||!fs::exists(entry.path()/"import-publication.json"))continue;try{auto publication=export_read_json(entry.path()/"import-publication.json");if(publication.value("archive_sha256","")!=archive_hash)continue;auto provenance=publication.at("record").at("import_source");if(provenance.at("source_session_id")!=manifest.at("source_session_id"))continue;bool same=true;for(auto key:{"sealed_data_revision","analysis_revision","metadata_revision"})same=same&&provenance.at(key)==manifest.at(key);if(same){auto result=verify_published(entry.path(),"",check);result["duplicate"]=true;must(hash_file(source,check)==archive_hash,"archive_source_changed","源归档在重复身份校验期间发生变化");export_write_json(jobdir/"result.json",result);return;}}catch(const Error& error){if(error.code=="cancelled"||error.code=="archive_source_changed")throw;}catch(const std::exception&){} }}
  uint64_t expected=0;for(auto&e:entries)expected+=e.bytes;free_space(records,expected*2);must(!fs::exists(stage),"archive_stage","暂存目录已存在，需要先完成清理或恢复");fs::create_directory(stage);progress("extracting",15,expected);uint64_t actual=0;
  for(auto&entry:entries){check();auto listed=std::find_if(manifest["files"].begin(),manifest["files"].end(),[&](const json& file){return file.at("path").get<std::string>()==entry.name;});if(blocks&&listed!=manifest["files"].end()&&listed->contains("table"))continue;read_entry(zip,entry,stage/from_utf8(entry.name),actual,check);if(entry.name!="manifest.json")must(listed!=manifest["files"].end()&&hash_file(stage/entry.name,check)==listed->at("sha256").get<std::string>(),"archive_hash","归档元数据/SQLite文件SHA-256校验失败；来源无法验证，不提供部分恢复");}
  auto original=export_read_json(stage/"record.json");verify_identity(manifest,original);must(original.at("selected_metrics")==manifest.at("selected_metrics"),"archive_identity","归档所选指标声明不一致");must(original.value("lifecycle","")=="ended","archive_identity","归档不是封存记录");if(original.contains("recovery_gaps_file"))must(blocks&&original.at("recovery_gaps_file")=="recovery-gaps.ndjson"&&fs::is_regular_file(stage/"recovery-gaps.ndjson"),"archive_identity","归档缺少来源恢复缺口明细");else must(!fs::exists(stage/"recovery-gaps.ndjson"),"archive_identity","归档包含未引用的恢复元数据");
  auto attachment_files=archive_attachment_names(original);std::set<std::string> expected_attachments(attachment_files.begin(),attachment_files.end());for(auto&file:manifest["files"]){auto name=file.at("path").get<std::string>();if(name.starts_with("attachments/"))must(manifest.value("aprof_format_version",0)==2&&expected_attachments.erase(name)==1,"attachment_manifest","归档包含未引用的附件");}must(expected_attachments.empty(),"attachment_missing","归档缺少冻结附件");if(!attachment_files.empty())must(export_read_json(stage/"attachments/manifest.json")==original.at("attachment_manifest"),"attachment_manifest","附件清单与记录冻结版本不一致");
  if(original.contains("attachment_manifest"))for(auto&file:original["attachment_manifest"]["files"]){auto target=stage/"attachments"/from_utf8(file.at("path"));archive_check_local_path(target);must(hash_file(target,check)==file.at("sha256").get<std::string>()&&fs::file_size(target)==number(file,"bytes"),"attachment_checksum","归档附件与记录冻结清单不一致");}
  json recovered=json::object();bool partial=false;
  if(blocks){progress("validating_blocks",45,expected);recovered=recover_row_blocks(zip,entries,manifest,stage,original,check);must(hash_file(source,check)==archive_hash,"archive_source_changed","源归档在块校验期间发生变化");if(number(recovered,"invalid_blocks")){
      json preview=recovered;preview["archive_sha256"]=archive_hash;preview["source_session_id"]=manifest.at("source_session_id");preview["storage_layout"]="row_blocks_v1";preview["missing_range_count"]=recovered["missing_ranges"].size();if(preview["missing_ranges"].size()>200){preview["missing_ranges"].erase(preview["missing_ranges"].begin()+200,preview["missing_ranges"].end());preview["missing_ranges_truncated"]=true;}
      {std::ofstream detail(jobdir/"recovery-preview.ndjson",std::ios::binary|std::ios::trunc);detail.exceptions(std::ios::badbit|std::ios::failbit);for(auto&gap:recovered["missing_ranges"])detail<<gap.dump()<<'\n';}export_sync_file(jobdir/"recovery-preview.ndjson");preview["details_file"]="recovery-preview.ndjson";
      if(!job.value("recover_partial",false)||!recovered.value("recoverable",false))throw RecoveryAvailable(preview);partial=true;
    }else must(!job.value("recover_partial",false),"recovery_not_needed","本次独立块全部通过校验，请使用普通导入");
    auto block_directory=fs::absolute(stage/"blocks").lexically_normal();must(block_directory.parent_path()==fs::absolute(stage).lexically_normal(),"archive_ownership","数据块清理目录无效");archive_check_local_path(block_directory);if(fs::exists(block_directory))fs::remove_all(block_directory);fs::remove(stage/"schema.json");
  }else {must(!job.value("recover_partial",false),"recovery_unavailable","旧整SQLite快照没有可独立验证的数据块，不能跳过损坏恢复");must(actual==expected,"archive_size","实际解包量与声明不一致");must(hash_file(source,check)==archive_hash,"archive_source_changed","源归档在校验期间发生变化");}
  progress("validating_database",65,expected);validate_database(stage/"session.sqlite",original,check);
  auto record=archive_public_record(original);record["id"]=job.at("local_record_id");record["lifecycle"]="ended";record["persistence"]=original.value("integrity","")=="complete"?"committed":"recovered_partial";record["cleanup"]="not_required";record["import_source"]={{"source_session_id",manifest.at("source_session_id")},{"sealed_data_revision",manifest.at("sealed_data_revision")},{"analysis_revision",manifest.at("analysis_revision")},{"metadata_revision",manifest.at("metadata_revision")},{"archive_sha256",archive_hash},{"archive_name",utf8_path(source.filename())}};
  if(partial){must(number(original,"sealed_data_revision")<UINT64_MAX&&number(original,"recovery_revision")<UINT64_MAX,"recovery_revision","恢复修订已超范围");record["sealed_data_revision"]=dec(number(original,"sealed_data_revision")+1);record["recovery_revision"]=dec(number(original,"recovery_revision")+1);record["persistence"]="recovered_partial";record["integrity"]="partial_corruption";record["sample_count"]=recovered.at("valid_sample_rows");record["recovery_source"]={{"source_session_id",manifest.at("source_session_id")},{"archive_sha256",archive_hash},{"source_sealed_data_revision",manifest.at("sealed_data_revision")},{"valid_sample_blocks",recovered.at("valid_sample_blocks")},{"invalid_blocks",recovered.at("invalid_blocks")},{"orphan_frames_discarded",recovered.at("orphan_frames_discarded")}};record["recovery_gaps_file"]="recovery-gaps.ndjson";auto range_count=number(original,"missing_range_count",original.value("missing_ranges",json::array()).size())+recovered["missing_ranges"].size();record["missing_range_count"]=range_count;auto ranges=original.value("missing_ranges",json::array());std::ofstream gaps(stage/"recovery-gaps.ndjson",std::ios::binary|std::ios::app);gaps.exceptions(std::ios::badbit|std::ios::failbit);for(auto gap:recovered["missing_ranges"]){gap["archive_sha256"]=archive_hash;gap["source_session_id"]=manifest.at("source_session_id");gap["recovery_revision"]=record["recovery_revision"];gaps<<gap.dump()<<'\n';if(ranges.size()<200)ranges.push_back(gap);}gaps.close();export_sync_file(stage/"recovery-gaps.ndjson");record["missing_ranges"]=ranges;record["missing_ranges_truncated"]=range_count>ranges.size();}
  {Sqlite db(stage/"session.sqlite",true);db.exec("PRAGMA journal_mode=DELETE; PRAGMA secure_delete=ON;");write_metadata(db,record);}export_sync_file(stage/"session.sqlite");export_write_json(stage/"record.json",record);validate_database(stage/"session.sqlite",record,check);fs::remove(stage/"manifest.json");
  json files=json::array();std::vector<std::string> published_names{"record.json","session.sqlite"};if(record.contains("recovery_gaps_file"))published_names.push_back("recovery-gaps.ndjson");for(auto&name:archive_attachment_names(record))published_names.push_back(name);for(auto&name:published_names)files.push_back({{"path",name},{"bytes",fs::file_size(stage/name)},{"sha256",hash_file(stage/name,check)}});
  auto source_identity=manifest;source_identity.erase("files");source_identity.erase("table_rows");json publication={{"format_version",1},{"status","published_prepared"},{"job_id",job.at("id")},{"local_record_id",job.at("local_record_id")},{"archive_sha256",archive_hash},{"source_manifest",source_identity},{"record",record},{"files",files}};
  export_write_json(stage/"import-publication.json",publication);export_write_json(jobdir/"publish_prepared.json",{{"job_id",job.at("id")},{"local_record_id",job.at("local_record_id")},{"final_path",utf8_path(final)},{"manifest_sha256",hash_file(stage/"import-publication.json",check)}});progress("publishing",95,actual);check();must(export_try_claim(jobdir/"commit.lock"),"cancelled","取消先于提交，记录未发布");publish_rename(stage,final);auto result=verify_published(final,job.at("id"),[]{});export_write_json(jobdir/"result.json",result);
}
int run(const fs::path& jobfile){auto job=export_read_json(jobfile);auto jobdir=jobfile.parent_path();auto id=job.at("id").get<std::string>();must(jobdir.filename()==from_utf8(id),"archive_ownership","归档作业目录身份不一致");archive_check_local_path(jobdir);auto stage=field(job,"staging_path"),final=field(job,"final_path");if(job.value("kind","")=="import"){auto root=field(job,"record_root");bool trusted_duplicate=job.value("duplicate",false)&&job.value("catalog_verified",false)&&job.contains("catalog_database");must(stage.parent_path()==root&&stage.filename()==from_utf8(".import-"+id)&&(final.parent_path()==root||trusted_duplicate)&&final.filename()==from_utf8(job.at("local_record_id")),"archive_ownership","导入暂存/发布路径身份不一致");}else must(stage.parent_path()==final.parent_path()&&stage.filename()==from_utf8(".perfcat-archive-"+id+".tmp"),"archive_ownership","归档暂存路径身份不一致");
  Check cancel=[&]{if(fs::exists(jobdir/"cancel.json"))throw Error("cancelled","归档作业已取消，源文件保持不变");};auto progress=[&](const char* status,int percentage,uint64_t bytes){cancel();export_write_json(jobdir/"progress.json",{{"status",status},{"progress",percentage},{"reserved_bytes",dec(bytes)}});};cancel();if(job.value("kind","")=="import")import_archive(job,jobdir,cancel,progress);else if(job.value("kind","")=="export")export_archive(job,jobdir,cancel,progress);else throw Error("archive_kind","未知归档作业类型");return 0;}
}
int archive_entry(const fs::path& jobfile){
#ifdef _WIN32
  SetPriorityClass(GetCurrentProcess(),BELOW_NORMAL_PRIORITY_CLASS);
#endif
  try{return run(jobfile);}catch(const RecoveryAvailable&error){try{export_write_json(jobfile.parent_path()/"result.json",{{"status","failed"},{"error",error.what()},{"code",error.code},{"recovery_preview",error.preview}});}catch(...){}return 1;}catch(const Error&error){try{export_write_json(jobfile.parent_path()/"result.json",{{"status","failed"},{"error",error.what()},{"code",error.code}});}catch(...){}return 1;}catch(const std::exception&error){try{export_write_json(jobfile.parent_path()/"result.json",{{"status","failed"},{"error",error.what()}});}catch(...){}return 1;}
}
#ifdef _WIN32
int wmain(int argc,wchar_t**argv){if(argc==2&&std::wstring(argv[1])==L"--component-contract"){std::cout<<component_contract;return 0;}if(argc!=3||std::wstring(argv[1])!=L"--job")return 64;return archive_entry(argv[2]);}
#else
int main(int argc,char**argv){if(argc==2&&std::string(argv[1])=="--component-contract"){std::cout<<component_contract;return 0;}if(argc!=3||std::string(argv[1])!="--job")return 64;return archive_entry(from_utf8(argv[2]));}
#endif
