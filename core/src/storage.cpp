#include "perfcat/storage.hpp"
#include "perfcat/attachments.hpp"
#include "perfcat/report_source.hpp"
#include "perfcat/scene_labels.hpp"
#include "perfcat/frame_projection.hpp"
#include "perfcat/process.hpp"
#include "perfcat/quality.hpp"
#include "perfcat/components.hpp"
#include "perfcat/jank.hpp"
#include "perfcat/analysis_thresholds.hpp"
#include "perfcat/stability.hpp"
#include "report_frames_sql.hpp"
#include "perfcat/report_dataset.hpp"
#ifdef PERFCAT_BUILD_EXPORT
#include "perfcat/archive_jobs.hpp"
#endif
#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
namespace perfcat {
static void local_tree_path(const fs::path&path);
static void sync_record_file(const fs::path&path);
namespace {
void check(int rc,sqlite3* db){if(rc!=SQLITE_OK&&rc!=SQLITE_DONE&&rc!=SQLITE_ROW)throw Error("storage_error",std::string("本地数据写入或读取失败: ")+sqlite3_errmsg(db));}
void exec(sqlite3*db,const char*sql){check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr),db);}
struct Stmt {sqlite3_stmt*p{};sqlite3*db{};Stmt(sqlite3*d,const char*s):db(d){check(sqlite3_prepare_v2(d,s,-1,&p,nullptr),d);}~Stmt(){sqlite3_finalize(p);}void bind(int i,const std::string&s){check(sqlite3_bind_text(p,i,s.data(),static_cast<int>(s.size()),SQLITE_TRANSIENT),db);}void bind(int i,int64_t n){check(sqlite3_bind_int64(p,i,n),db);}int step(){int r=sqlite3_step(p);check(r,db);return r;}std::string str(int i){auto t=sqlite3_column_text(p,i);return t?reinterpret_cast<const char*>(t):"";}};
sqlite3* open(const fs::path&p,bool read=false){sqlite3*d=nullptr;auto s=utf8_path(p);int rc=sqlite3_open_v2(s.c_str(),&d,read?SQLITE_OPEN_READONLY:SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr);if(rc!=SQLITE_OK){std::string m=d?sqlite3_errmsg(d):"无法打开数据库";sqlite3_close(d);throw Error("storage_error",m);}sqlite3_busy_timeout(d,1500);if(!read)try{exec(d,"PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;");}catch(...){sqlite3_close(d);throw;}return d;}
struct Db {sqlite3*p;explicit Db(const fs::path&path,bool readonly=true):p(open(path,readonly)){}~Db(){sqlite3_close(p);}};
void store_meta(sqlite3*d,const json&r){Stmt s(d,"INSERT INTO metadata(id,json) VALUES(1,?1) ON CONFLICT(id) DO UPDATE SET json=excluded.json");s.bind(1,r.dump());s.step();}
bool safe_id(const std::string&id){return !id.empty()&&id.size()<=80&&std::all_of(id.begin(),id.end(),[](unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-';});}
}
static void create_record_schema(sqlite3*db,int version=2){if(version!=1&&version!=2)throw Error("data_version","数据版本不支持");std::string sql=R"SQL(CREATE TABLE raw_blocks(sequence INTEGER PRIMARY KEY,relative_path TEXT NOT NULL,bytes INTEGER NOT NULL,sha256 TEXT NOT NULL,previous_sha256 TEXT NOT NULL); CREATE TABLE committed_watermark(id INTEGER PRIMARY KEY CHECK(id=1),sequence INTEGER NOT NULL,sha256 TEXT NOT NULL); CREATE TABLE metadata(id INTEGER PRIMARY KEY CHECK(id=1),json TEXT NOT NULL); CREATE TABLE samples(sequence INTEGER PRIMARY KEY,host_ns INTEGER NOT NULL,json TEXT NOT NULL); CREATE INDEX samples_time ON samples(host_ns,sequence); CREATE TABLE markers(id TEXT PRIMARY KEY,host_ns INTEGER NOT NULL,json TEXT NOT NULL); CREATE TABLE frames(sequence INTEGER NOT NULL,host_ns INTEGER NOT NULL,timestamp_ns INTEGER NOT NULL,interval_ns INTEGER,slow INTEGER,segment TEXT NOT NULL,host_lower_ns INTEGER NOT NULL,host_upper_ns INTEGER NOT NULL,interval_valid INTEGER NOT NULL,budget_boundary INTEGER NOT NULL DEFAULT 0,condition_id TEXT NOT NULL DEFAULT '',jank INTEGER,jank_evidence TEXT,tool_jank INTEGER,tool_big_jank INTEGER,tool_jank_epoch TEXT,tool_jank_status TEXT,tool_jank_prev3_sum_ns INTEGER); CREATE INDEX frames_time ON frames(host_ns);
CREATE INDEX frames_by_sequence ON frames(sequence);
CREATE INDEX frames_by_segment ON frames(segment,timestamp_ns);
CREATE TABLE frame_batches(sequence INTEGER PRIMARY KEY,begin_ns INTEGER NOT NULL,end_ns INTEGER NOT NULL,first_host_ns INTEGER NOT NULL);
CREATE INDEX frame_batches_end ON frame_batches(end_ns);
CREATE INDEX frame_batches_span ON frame_batches(end_ns-begin_ns);
PRAGMA user_version=2;)SQL";if(version==1){auto from=sql.find(",tool_jank INTEGER");auto to=sql.find("); CREATE INDEX",from);sql.erase(from,to-from);sql.replace(sql.find("user_version=2"),14,"user_version=1");}exec(db,sql.c_str());}
#include "storage_insert.inc"
Storage::Storage(fs::path root):root_(std::move(root)){fs::create_directories(root_/"records");catalog_=open(root_/"history.sqlite");exec(catalog_,"CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY,value TEXT NOT NULL); CREATE TABLE IF NOT EXISTS records(id TEXT PRIMARY KEY,json TEXT NOT NULL); CREATE TABLE IF NOT EXISTS operations(instance TEXT NOT NULL,id TEXT NOT NULL,json TEXT NOT NULL,created INTEGER NOT NULL,PRIMARY KEY(instance,id)); CREATE TABLE IF NOT EXISTS maintenance_jobs(id TEXT PRIMARY KEY,json TEXT NOT NULL); CREATE TABLE IF NOT EXISTS import_publications(job_id TEXT PRIMARY KEY,record_id TEXT NOT NULL);");recover();}
Storage::~Storage(){if(active_)sqlite3_close(active_);if(catalog_)sqlite3_close(catalog_);}
static json catalog_state(const json& r){
 return {r.at("id"),r.value("lifecycle",""),r.value("integrity",""),r.value("persistence",""),r.value("stop_reason",json(nullptr)),r.value("metadata_revision",json(nullptr)),r.value("current_conditions",json(nullptr))};
}
void Storage::catalog_record(const json&r){Stmt s(catalog_,"INSERT INTO records(id,json) VALUES(?1,?2) ON CONFLICT(id) DO UPDATE SET json=excluded.json");s.bind(1,r.at("id").get<std::string>());s.bind(2,r.dump());s.step();last_catalog_state_=catalog_state(r);last_catalog_ns_=host_now_ns();}
void Storage::begin(json&r){if(active_)throw Error("writer_busy","已有测试正在写入");auto id=r.at("id").get<std::string>();if(!safe_id(id))throw Error("invalid_id","记录标识无效");auto dir=save_directory()/id;local_tree_path(dir);if(fs::exists(dir))throw Error("record_exists","记录目录已存在");auto space=fs::space(dir.parent_path());if(space.available<2ULL*1024*1024*1024)throw Error("disk_space","开始测试至少需要2GiB可用空间");if(!fs::create_directory(dir))throw Error("record_exists","记录目录已存在");
 try{
  Db created(dir/"session.sqlite",false);create_record_schema(created.p);
  auto blocks=std::make_unique<RawBlockStore>(dir/"blocks",id);
  json watermark={{"sequence","0"},{"sha256",""}};
  r["data_schema_version"]=2;r["data_path"]=utf8_path(dir);r["persisted_watermark"]=watermark;
  store_meta(created.p,r);catalog_record(r);
  active_id_=id;watermark_=std::move(watermark);blocks_=std::move(blocks);active_=created.p;created.p=nullptr;
 }catch(...){
  // Only files belonging to the empty directory created by this start are eligible.
  std::error_code ec;
  for(auto entry:{"session.sqlite-wal","session.sqlite-shm","session.sqlite","blocks"})fs::remove(dir/entry,ec);
  fs::remove(dir,ec);throw;
 }
}
void Storage::update(const json&r){auto stamped=r;if(active_&&r.value("id","")==active_id_){stamped["persisted_watermark"]=watermark_;store_meta(active_,stamped);}catalog_record(stamped);}
json Storage::confirm_cleanup(const std::string&id,const std::string&task){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","清理回执只能独立更新已结束记录");
 if(!r.contains("cleanup_tasks")||!r["cleanup_tasks"].contains(task))throw Error("cleanup_identity","清理回执不属于该记录");
 r["cleanup_tasks"][task]="confirmed";std::string state="confirmed";
 for(auto&item:r["cleanup_tasks"].items()){if(item.value()=="unconfirmed"){state="unconfirmed";break;}if(item.value()=="pending")state="pending";}
 r["cleanup"]=state;r["metadata_revision"]=dec(number(r,"metadata_revision")+1);
 Db d(record_path(r)/"session.sqlite",false);store_meta(d.p,r);catalog_record(r);return r;
}
#include "storage_append.inc"
void Storage::marker(const json&m){if(!active_)throw Error("writer_closed","记录已封存");Stmt q(active_,"INSERT INTO markers(id,host_ns,json) VALUES(?1,?2,?3)");q.bind(1,m.at("id").get<std::string>());q.bind(2,static_cast<int64_t>(number(m,"host_time_ns")));q.bind(3,m.dump());q.step();}
void Storage::marker_with_conditions(const json&m,const json&r){if(!active_)throw Error("writer_closed","记录已封存");json event={{"sequence",dec(number(watermark_,"sequence")+1)},{"host_timestamp_ns",m.at("host_time_ns")},{"device_timestamp_ns",nullptr},{"metrics",json::object()},{"source","core_conditions_v1"},{"raw",{{"marker",m},{"conditions",m.at("conditions")}}}};append(event,&m,&r);}
void Storage::seal(json&r){if(!active_)return;r["persisted_watermark"]=watermark_;r["sealed_data_revision"]="1";store_meta(active_,r);exec(active_,"PRAGMA wal_checkpoint(TRUNCATE)");sqlite3_close(active_);active_=nullptr;active_id_.clear();blocks_.reset();catalog_record(r);}
void Storage::recover(){
 recover_maintenance();
 std::vector<fs::directory_entry>directories;for(auto&e:fs::directory_iterator(root_/"records"))directories.push_back(e);
 {Stmt q(catalog_,"SELECT json FROM records WHERE json_extract(json,'$.lifecycle')!='ended'");while(q.step()==SQLITE_ROW)try{auto r=json::parse(q.str(0));auto path=record_path(r);if(path.parent_path()!=fs::absolute(root_/"records").lexically_normal()&&fs::exists(path))directories.emplace_back(path);}catch(const std::exception&) {}}
 for(auto&e:directories){
  const auto directory_id=utf8_path(e.path().filename());
  if(!safe_id(directory_id)||!e.is_directory()||fs::is_symlink(e.symlink_status())||!fs::exists(e.path()/"session.sqlite"))continue;
  try{
   std::optional<json> current;try{current=record(directory_id);}catch(const Error&){}
   if(fs::exists(e.path()/"import-publication.json")&&!current)continue;
   if(current&&(current->value("maintenance_state","")=="deleting"||fs::absolute(from_utf8(current->value("data_path",utf8_path(e.path())))).lexically_normal()!=fs::absolute(e.path()).lexically_normal()))continue;
   Db d(e.path()/"session.sqlite",false);Stmt q(d.p,"SELECT json FROM metadata WHERE id=1");if(q.step()!=SQLITE_ROW)continue;
   auto r=json::parse(q.str(0));if(r.value("id","")!=directory_id)continue;
   if(r.value("lifecycle","")!="ended"){
    try{auto manifest_path=e.path()/"attachments/manifest.json";if(fs::exists(manifest_path)&&fs::file_size(manifest_path)<=4*1024*1024){local_tree_path(manifest_path);std::ifstream input(manifest_path,std::ios::binary);auto manifest=json::parse(input);manifest["status"]="interrupted";manifest["interrupted_tail"]="仅承认已登记并通过校验的附件；未登记尾部可能不完整";r["attachment_manifest"]=manifest;}}catch(const std::exception&error){r["attachment_recovery_error"]=error.what();}
    r["lifecycle"]="ended";r["settlement"]="interrupted";r["persistence"]="recovered_partial";r["integrity"]="uncertain";r["stop_reason"]="core_interrupted";r["cleanup"]="unconfirmed";r["sealed_data_revision"]="1";
    Stmt n(d.p,"SELECT COUNT(*),MAX(host_ns) FROM samples");if(n.step()==SQLITE_ROW){r["sample_count"]=sqlite3_column_int64(n.p,0);r["end_host_ns"]=dec(sqlite3_column_int64(n.p,1));}store_meta(d.p,r);
   }else if(current&&current->value("lifecycle","")=="ended")r=*current;
   catalog_record(r);
  }catch(const std::exception&){/* Corrupt or unpublished records are not presented as healthy. */}
 }
}
json Storage::history(size_t offset,size_t limit,const std::string&query,const json&filters){
 if(query.size()>1000||!filters.is_object())throw Error("query_limit","搜索文字过长或筛选格式无效");
 std::string integrity=filters.value("integrity",""),from=filters.value("date_from",""),to=filters.value("date_to",""),tag=filters.value("tag",""),package=filters.value("package","");
 if(integrity.size()>80||tag.size()>200||package.size()>256||(!from.empty()&&(from.size()!=10||from.find_first_not_of("0123456789-")!=std::string::npos))||(!to.empty()&&(to.size()!=10||to.find_first_not_of("0123456789-")!=std::string::npos))||(!from.empty()&&!to.empty()&&from>to))throw Error("history_filter","记录筛选范围无效");
 limit=std::min<size_t>(limit,100);json records=json::array();
 const std::string where=" WHERE instr(lower(COALESCE(json_extract(json,'$.name'),'')||' '||COALESCE(json_extract(json,'$.target.package'),'')||' '||COALESCE(json_extract(json,'$.target.model'),'')||' '||COALESCE(json_extract(json,'$.target.version_name'),'')||' '||COALESCE(json_extract(json,'$.target.version_code'),'')||' '||COALESCE(json_extract(json,'$.created_at_utc'),'')||' '||COALESCE(json_extract(json,'$.tags'),'')),lower(?3))>0 AND (?4='' OR json_extract(json,'$.integrity')=?4) AND (?5='' OR substr(COALESCE(json_extract(json,'$.created_at_utc'),''),1,10)>=?5) AND (?6='' OR (COALESCE(json_extract(json,'$.created_at_utc'),'')!='' AND substr(json_extract(json,'$.created_at_utc'),1,10)<=?6)) AND (?7='' OR instr(lower(COALESCE(json_extract(json,'$.tags'),'')),lower(?7))>0) AND (?8='' OR json_extract(json,'$.target.package')=?8)";
 auto bind=[&](Stmt&q){q.bind(1,static_cast<int64_t>(limit));q.bind(2,static_cast<int64_t>(offset));q.bind(3,query);q.bind(4,integrity);q.bind(5,from);q.bind(6,to);q.bind(7,tag);q.bind(8,package);};
 auto sql="SELECT json FROM records"+where+" ORDER BY rowid DESC LIMIT ?1 OFFSET ?2";Stmt q(catalog_,sql.c_str());bind(q);while(q.step()==SQLITE_ROW){auto entry=json::parse(q.str(0));project_attachment_manifest(entry);records.push_back(std::move(entry));}
 auto count="SELECT COUNT(*) FROM records"+where;Stmt n(catalog_,count.c_str());bind(n);n.step();return {{"records",records},{"total",sqlite3_column_int64(n.p,0)}};
}
json Storage::record(const std::string&id){if(!safe_id(id))throw Error("invalid_id","记录标识无效");Stmt q(catalog_,"SELECT json FROM records WHERE id=?1");q.bind(1,id);if(q.step()!=SQLITE_ROW)throw Error("record_missing","找不到这条记录");return json::parse(q.str(0));}
#include "storage_labels.inc"
#include "storage_report.inc"
#include "storage_query.inc"
#include "storage_timeline.inc"
#include "storage_maintenance.inc"
#include "storage_recovery.inc"
void Storage::save_operation(const std::string&i,const std::string&o,const json&s){Stmt q(catalog_,"INSERT INTO operations(instance,id,json,created) VALUES(?1,?2,?3,?4) ON CONFLICT(instance,id) DO UPDATE SET json=excluded.json");q.bind(1,i);q.bind(2,o);q.bind(3,s.dump());q.bind(4,static_cast<int64_t>(host_now_ns()));q.step();/* Never evict barriers within this core instance. Capacity is enforced by coordinator. */}
void Storage::interrupt_start_operations(){
 // Called by the owning Core at startup, never by a read/export worker. The
 // exact crash time is unknown, so preserve recorded timings without inventing
 // a measurement origin or a completed_host_ns timestamp.
 std::vector<std::tuple<std::string,std::string,json>> interrupted;
 {Stmt q(catalog_,"SELECT instance,id,json FROM operations WHERE json_extract(json,'$.status') IN ('accepted','preparing','cancelling')");
  while(q.step()==SQLITE_ROW){auto state=json::parse(q.str(2));state["status"]="failed";state["phase"]="interrupted";state["reason"]="core_interrupted";state["recovered_at_utc"]=utc_timestamp();state["cleanup"]="unconfirmed";interrupted.emplace_back(q.str(0),q.str(1),std::move(state));}}
 for(auto&[instance,operation,state]:interrupted)save_operation(instance,operation,state);
}
std::optional<json> Storage::operation(const std::string&i,const std::string&o){Stmt q(catalog_,"SELECT json FROM operations WHERE instance=?1 AND id=?2");q.bind(1,i);q.bind(2,o);if(q.step()==SQLITE_ROW)return json::parse(q.str(0));return std::nullopt;}
json Storage::pending_operation_cleanup(){
 json result=json::array();Stmt q(catalog_,"SELECT instance,id,json FROM operations WHERE EXISTS (SELECT 1 FROM json_each(operations.json,'$.sources') WHERE json_extract(value,'$.probe_cleanup') IN ('pending','unconfirmed'))");
 while(q.step()==SQLITE_ROW){auto state=json::parse(q.str(2));for(auto&[source,details]:state.at("sources").items()){
  auto cleanup=details.value("probe_cleanup","");if(cleanup!="pending"&&cleanup!="unconfirmed")continue;
  if(!details.contains("deployment")||!details.contains("serial"))continue;
  result.push_back({{"instance",q.str(0)},{"operation",q.str(1)},{"source",source},{"deployment",details.at("deployment")},{"serial",details.at("serial")},{"generation",details.value("generation",std::string("0"))}});
 }}return result;
}
}
