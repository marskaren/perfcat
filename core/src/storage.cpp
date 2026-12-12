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
#include <sys/file.h>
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
void Storage::release_data_lock(){
#ifdef _WIN32
 if(data_lock_){CloseHandle(static_cast<HANDLE>(data_lock_));data_lock_=nullptr;}
#else
 if(data_lock_>=0){::close(data_lock_);data_lock_=-1;}
#endif
}
Storage::Storage(fs::path root):root_(std::move(root)){
 fs::create_directories(root_/"records");
 const auto lock_path=root_/".perfcat-core.lock";
#ifdef _WIN32
 HANDLE h=CreateFileW(lock_path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
 if(h==INVALID_HANDLE_VALUE)throw Error("data_dir_locked","数据目录正被另一个 PerfCat 采集核心占用，禁止并发恢复或写入");
 data_lock_=h;
#else
 int fd=::open(lock_path.c_str(),O_RDWR|O_CREAT,0600);
 if(fd<0||::flock(fd,LOCK_EX|LOCK_NB)!=0){if(fd>=0)::close(fd);throw Error("data_dir_locked","数据目录正被另一个 PerfCat 采集核心占用，禁止并发恢复或写入");}
 data_lock_=fd;
#endif
 try{
  catalog_=open(root_/"history.sqlite");
  exec(catalog_,"CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY,value TEXT NOT NULL); CREATE TABLE IF NOT EXISTS records(id TEXT PRIMARY KEY,json TEXT NOT NULL); CREATE TABLE IF NOT EXISTS operations(instance TEXT NOT NULL,id TEXT NOT NULL,json TEXT NOT NULL,created INTEGER NOT NULL,PRIMARY KEY(instance,id)); CREATE TABLE IF NOT EXISTS maintenance_jobs(id TEXT PRIMARY KEY,json TEXT NOT NULL); CREATE TABLE IF NOT EXISTS import_publications(job_id TEXT PRIMARY KEY,record_id TEXT NOT NULL);");
  recover();
 }catch(...){
  if(active_){sqlite3_close(active_);active_=nullptr;}
  if(catalog_){sqlite3_close(catalog_);catalog_=nullptr;}
  release_data_lock();
  throw;
 }
}
Storage::~Storage(){if(active_)sqlite3_close(active_);if(catalog_)sqlite3_close(catalog_);release_data_lock();}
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
json Storage::confirm_cleanup(const std::string&id,const std::string&task,bool all_op_deployments_confirmed){
 auto r=record(id);if(r.value("lifecycle","")!="ended")throw Error("record_active","清理回执只能独立更新已结束记录");
 if(!r.contains("cleanup_tasks")||!r["cleanup_tasks"].contains(task))throw Error("cleanup_identity","清理回执不属于该记录");
 const bool already_task_confirmed=r["cleanup_tasks"][task]=="confirmed";
 r["cleanup_tasks"][task]="confirmed";std::string state="confirmed";
 for(auto&item:r["cleanup_tasks"].items()){if(item.value()=="unconfirmed"){state="unconfirmed";break;}if(item.value()=="pending")state="pending";}
 if(state=="confirmed"&&!all_op_deployments_confirmed)state="unconfirmed";
 if(already_task_confirmed&&r.value("cleanup","")==state)return r;
 r["cleanup"]=state;r["metadata_revision"]=dec(number(r,"metadata_revision")+1);
 Db d(record_path(r)/"session.sqlite",false);store_meta(d.p,r);catalog_record(r);return r;
}
std::optional<json> Storage::confirm_record_cleanup_if_applicable(const std::string&id,const std::string&task,bool all_op_deployments_confirmed){
 if(!safe_id(id))return std::nullopt;
 json r;
 try{r=record(id);}catch(const Error&){return std::nullopt;}
 if(r.value("lifecycle","")!="ended")return std::nullopt;
 if(r.contains("cleanup_tasks")&&r["cleanup_tasks"].is_object()&&r["cleanup_tasks"].contains(task)){
  return confirm_cleanup(id,task,all_op_deployments_confirmed);
 }
 if(r.value("cleanup","")!="confirmed"&&all_op_deployments_confirmed){
  if(!r.contains("cleanup_tasks")||!r["cleanup_tasks"].is_object())r["cleanup_tasks"]=json::object();
  r["cleanup_tasks"][task]="confirmed";
  std::string state="confirmed";
  for(auto&item:r["cleanup_tasks"].items()){if(item.value()=="unconfirmed"){state="unconfirmed";break;}if(item.value()=="pending")state="pending";}
  r["cleanup"]=state;r["metadata_revision"]=dec(number(r,"metadata_revision")+1);
  Db d(record_path(r)/"session.sqlite",false);store_meta(d.p,r);catalog_record(r);return r;
 }
 return std::nullopt;
}
#include "storage_append.inc"
void Storage::marker(const json&m){if(!active_)throw Error("writer_closed","记录已封存");Stmt q(active_,"INSERT INTO markers(id,host_ns,json) VALUES(?1,?2,?3)");q.bind(1,m.at("id").get<std::string>());q.bind(2,static_cast<int64_t>(number(m,"host_time_ns")));q.bind(3,m.dump());q.step();}
void Storage::marker_with_conditions(const json&m,const json&r){if(!active_)throw Error("writer_closed","记录已封存");json event={{"sequence",dec(number(watermark_,"sequence")+1)},{"host_timestamp_ns",m.at("host_time_ns")},{"device_timestamp_ns",nullptr},{"metrics",json::object()},{"source","core_conditions_v1"},{"raw",{{"marker",m},{"conditions",m.at("conditions")}}}};append(event,&m,&r);}
void Storage::seal(json&r){if(!active_)return;r["persisted_watermark"]=watermark_;r["sealed_data_revision"]="1";store_meta(active_,r);exec(active_,"PRAGMA wal_checkpoint(TRUNCATE)");sqlite3_close(active_);active_=nullptr;active_id_.clear();blocks_.reset();catalog_record(r);}
void Storage::recover(){
 recover_maintenance();
 std::vector<fs::directory_entry>directories;std::set<std::string>seen_dirs;
 struct OwnedOpDir {std::string instance,op_id,record_id;json state;};
 std::map<std::string,OwnedOpDir> op_dirs;
 auto add_dir=[&](const fs::path&p){
  const auto norm=utf8_path(fs::absolute(p).lexically_normal());
  if(seen_dirs.insert(norm).second&&fs::exists(p))directories.emplace_back(p);
 };
 for(auto&e:fs::directory_iterator(root_/"records"))add_dir(e.path());
 {Stmt q(catalog_,"SELECT json FROM records WHERE json_extract(json,'$.lifecycle')!='ended'");while(q.step()==SQLITE_ROW)try{auto r=json::parse(q.str(0));add_dir(record_path(r));}catch(const std::exception&) {}}
 {Stmt q(catalog_,"SELECT instance,id,json FROM operations WHERE json_extract(json,'$.data_path') IS NOT NULL");while(q.step()==SQLITE_ROW)try{auto op=json::parse(q.str(2));if(op["data_path"].is_string()&&!op["data_path"].get<std::string>().empty()){const auto p=from_utf8(op["data_path"].get<std::string>());add_dir(p);const auto rec_id=op.contains("record_id")&&op["record_id"].is_string()?op["record_id"].get<std::string>():(op.contains("session_id")&&op["session_id"].is_string()?op["session_id"].get<std::string>():std::string());if(!rec_id.empty())op_dirs[utf8_path(fs::absolute(p).lexically_normal())]={q.str(0),q.str(1),rec_id,std::move(op)};}}catch(const std::exception&) {}}
 auto reclaim_half_init=[&](const fs::path&dir,const std::string&norm,const std::string&directory_id){
  auto it=op_dirs.find(norm);
  if(it==op_dirs.end()||it->second.record_id!=directory_id)return;
  if(fs::exists(dir/"import-publication.json"))return;
  try{(void)record(directory_id);return;}catch(const Error&){}
  std::error_code ec;
  for(auto entry:{"session.sqlite-wal","session.sqlite-shm","session.sqlite"})fs::remove(dir/entry,ec);
  fs::remove(dir/"blocks",ec);
  fs::remove(dir,ec);
  std::error_code ex_ec;
  const bool still_exists=fs::exists(dir,ex_ec);
  const bool removed=!ex_ec&&!still_exists;
  auto&owned=it->second;
  owned.state["status"]="failed";owned.state["phase"]="interrupted";owned.state["reason"]="core_interrupted";
  owned.state["recovered_at_utc"]=utc_timestamp();
  if(removed){owned.state["session_id"]=nullptr;owned.state["record_id"]=nullptr;owned.state["data_path"]=nullptr;}
  if(owned.state.value("cleanup","")!="confirmed")owned.state["cleanup"]="unconfirmed";
  save_operation(owned.instance,owned.op_id,owned.state);
 };
 for(auto&e:directories){
  const auto directory_id=utf8_path(e.path().filename());
  const auto norm=utf8_path(fs::absolute(e.path()).lexically_normal());
  if(!safe_id(directory_id)||!e.is_directory()||fs::is_symlink(e.symlink_status()))continue;
  if(!fs::exists(e.path()/"session.sqlite")){reclaim_half_init(e.path(),norm,directory_id);continue;}
  bool missing_metadata=false;
  try{
   std::optional<json> current;try{current=record(directory_id);}catch(const Error&){}
   if(fs::exists(e.path()/"import-publication.json")&&!current)continue;
   if(current&&(current->value("maintenance_state","")=="deleting"||fs::absolute(from_utf8(current->value("data_path",utf8_path(e.path())))).lexically_normal()!=fs::absolute(e.path()).lexically_normal()))continue;
   Db d(e.path()/"session.sqlite",false);
   bool has_meta_table=false;
   {Stmt mt(d.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='metadata'");has_meta_table=(mt.step()==SQLITE_ROW);}
   if(!has_meta_table){missing_metadata=true;}
   else{
    Stmt q(d.p,"SELECT json FROM metadata WHERE id=1");
    if(q.step()!=SQLITE_ROW){missing_metadata=true;}
    else{
     auto r=json::parse(q.str(0));if(r.value("id","")!=directory_id)continue;
     if(r.value("lifecycle","")!="ended"){
      try{auto manifest_path=e.path()/"attachments/manifest.json";if(fs::exists(manifest_path)&&fs::file_size(manifest_path)<=4*1024*1024){local_tree_path(manifest_path);std::ifstream input(manifest_path,std::ios::binary);auto manifest=json::parse(input);manifest["status"]="interrupted";manifest["interrupted_tail"]="仅承认已登记并通过校验的附件；未登记尾部可能不完整";r["attachment_manifest"]=manifest;}}catch(const std::exception&error){r["attachment_recovery_error"]=error.what();}
      r["lifecycle"]="ended";r["settlement"]="interrupted";r["persistence"]="recovered_partial";r["integrity"]="uncertain";r["stop_reason"]="core_interrupted";r["cleanup"]="unconfirmed";r["sealed_data_revision"]="1";
      uint64_t wm_seq=0;std::string wm_sha;bool has_wm_table=false;
      {Stmt wt(d.p,"SELECT 1 FROM sqlite_master WHERE type='table' AND name='committed_watermark'");has_wm_table=(wt.step()==SQLITE_ROW);}
      if(has_wm_table){
       Stmt w(d.p,"SELECT sequence,sha256 FROM committed_watermark WHERE id=1");
       if(w.step()==SQLITE_ROW){wm_seq=static_cast<uint64_t>(sqlite3_column_int64(w.p,0));wm_sha=w.str(1);}
       r["persisted_watermark"]={{"sequence",dec(wm_seq)},{"sha256",wm_sha}};
       Stmt n(d.p,"SELECT COUNT(*),COALESCE(MAX(host_ns),0) FROM samples WHERE sequence<=?1");n.bind(1,static_cast<int64_t>(wm_seq));
       if(n.step()==SQLITE_ROW){r["sample_count"]=sqlite3_column_int64(n.p,0);r["end_host_ns"]=dec(sqlite3_column_int64(n.p,1));}
      }else{
       Stmt n(d.p,"SELECT COUNT(*),COALESCE(MAX(host_ns),0) FROM samples");
       if(n.step()==SQLITE_ROW){r["sample_count"]=sqlite3_column_int64(n.p,0);r["end_host_ns"]=dec(sqlite3_column_int64(n.p,1));}
      }
      const bool measurement_started=r.value("measurement_started",!r["actual_start_host_ns"].is_null());
      if(!measurement_started){
       r["measurement_started"]=false;
       r["preparation_sample_count"]=r["sample_count"];
       uint64_t end_ns=number(r,"end_host_ns");
       if(!end_ns){end_ns=number(r,"requested_start_host_ns");r["end_host_ns"]=dec(end_ns);}
       r["actual_start_host_ns"]=dec(end_ns);
      }
      store_meta(d.p,r);
     }else if(current&&current->value("lifecycle","")=="ended")r=*current;
     catalog_record(r);
    }
   }
  }catch(const std::exception&){/* Corrupt or unpublished records are not presented as healthy. */}
  if(missing_metadata)reclaim_half_init(e.path(),norm,directory_id);
 }
 // Reconcile crash-split cleanup receipts per verified formal task_key ONLY when
 // every source/deployment detail in operations is confirmed/not_required. Legacy
 // operations that only recorded sources.<group>.probe_cleanup without a
 // formal task_key or attempt (i.e. prepare_<uuid> probe receipts) MUST NOT confirm
 // unrelated formal session cleanup_tasks.
 {
  struct ReconcileTarget { std::string rec_id; std::set<std::string> confirmed_keys; };
  std::vector<ReconcileTarget> reconcile_targets;
  Stmt q(catalog_,"SELECT json FROM operations WHERE json_extract(json,'$.cleanup')='confirmed'");
  while(q.step()==SQLITE_ROW)try{
   auto op=json::parse(q.str(0));
   bool all_details_clean=true;
   std::set<std::string> confirmed_keys;
   auto inspect_map=[&](const json&m){
    if(!m.is_object())return;
    for(const auto&[k,st]:m.items())if(st.is_object()){
     const auto s=st.value("probe_cleanup","not_required");
     if(s!="confirmed"&&s!="not_required"){all_details_clean=false;return;}
     if(s=="confirmed"){
      std::string tk=st.contains("task_key")&&st["task_key"].is_string()?st["task_key"].get<std::string>():std::string();
      if(tk.empty()&&st.contains("generation")&&st["generation"].is_string()&&st.contains("attempt")&&st["attempt"].is_string()){
       const auto gen=st["generation"].get<std::string>(),att=st["attempt"].get<std::string>();
       const auto grp=st.value("group",k);
       if(!gen.empty()&&!att.empty()&&!grp.empty())tk=gen+"/"+grp+"_a"+att;
      }
      if(!tk.empty())confirmed_keys.insert(std::move(tk));
     }
    }
   };
   if(op.contains("sources"))inspect_map(op["sources"]);
   if(all_details_clean&&op.contains("deployments"))inspect_map(op["deployments"]);
   if(!all_details_clean||confirmed_keys.empty())continue;
   const auto rec_id=op.contains("record_id")&&op["record_id"].is_string()?op["record_id"].get<std::string>():(op.contains("session_id")&&op["session_id"].is_string()?op["session_id"].get<std::string>():std::string());
   if(!rec_id.empty())reconcile_targets.push_back({rec_id,std::move(confirmed_keys)});
  }catch(const std::exception&){}
  for(const auto&target:reconcile_targets)try{
   auto r=record(target.rec_id);
   if(r.value("lifecycle","")!="ended"||r.value("cleanup","")=="confirmed")continue;
   if(!r.contains("cleanup_tasks")||!r["cleanup_tasks"].is_object()||r["cleanup_tasks"].empty())continue;
   bool matched=false,tasks_changed=false;
   for(auto&item:r["cleanup_tasks"].items()){
    if(target.confirmed_keys.contains(item.key())){
     matched=true;
     if(item.value()=="pending"||item.value()=="unconfirmed"){item.value()="confirmed";tasks_changed=true;}
    }
   }
   if(!matched)continue;
   std::string next_cleanup="confirmed";
   for(const auto&item:r["cleanup_tasks"].items()){
    if(item.value()=="unconfirmed"){next_cleanup="unconfirmed";break;}
    if(item.value()=="pending")next_cleanup="pending";
   }
   if(!tasks_changed&&next_cleanup==r.value("cleanup",""))continue;
   r["cleanup"]=next_cleanup;r["metadata_revision"]=dec(number(r,"metadata_revision")+1);
   auto db_path=record_path(r)/"session.sqlite";
   if(fs::exists(db_path)){Db d(db_path,false);store_meta(d.p,r);}
   catalog_record(r);
  }catch(const std::exception&){}
 }
}
json Storage::history(size_t offset,size_t limit,const std::string&query,const json&filters){
 if(query.size()>1000||!filters.is_object())throw Error("query_limit","搜索文字过长或筛选格式无效");
 std::string integrity=filters.value("integrity",""),from=filters.value("date_from",""),to=filters.value("date_to",""),tag=filters.value("tag",""),package=filters.value("package","");
 if(integrity.size()>80||tag.size()>200||package.size()>256||(!from.empty()&&(from.size()!=10||from.find_first_not_of("0123456789-")!=std::string::npos))||(!to.empty()&&(to.size()!=10||to.find_first_not_of("0123456789-")!=std::string::npos))||(!from.empty()&&!to.empty()&&from>to))throw Error("history_filter","记录筛选范围无效");
 // Page and count share a stable WAL snapshot, independent of the control writer.
 Db reader(root_/"history.sqlite");
 exec(reader.p,"BEGIN");
 limit=std::min<size_t>(limit,100);json records=json::array();
 const std::string where=" WHERE instr(lower(COALESCE(json_extract(json,'$.name'),'')||' '||COALESCE(json_extract(json,'$.target.package'),'')||' '||COALESCE(json_extract(json,'$.target.model'),'')||' '||COALESCE(json_extract(json,'$.target.version_name'),'')||' '||COALESCE(json_extract(json,'$.target.version_code'),'')||' '||COALESCE(json_extract(json,'$.created_at_utc'),'')||' '||COALESCE(json_extract(json,'$.tags'),'')),lower(?3))>0 AND (?4='' OR json_extract(json,'$.integrity')=?4) AND (?5='' OR substr(COALESCE(json_extract(json,'$.created_at_utc'),''),1,10)>=?5) AND (?6='' OR (COALESCE(json_extract(json,'$.created_at_utc'),'')!='' AND substr(json_extract(json,'$.created_at_utc'),1,10)<=?6)) AND (?7='' OR instr(lower(COALESCE(json_extract(json,'$.tags'),'')),lower(?7))>0) AND (?8='' OR json_extract(json,'$.target.package')=?8)";
 auto bind=[&](Stmt&q){q.bind(1,static_cast<int64_t>(limit));q.bind(2,static_cast<int64_t>(offset));q.bind(3,query);q.bind(4,integrity);q.bind(5,from);q.bind(6,to);q.bind(7,tag);q.bind(8,package);};
 auto sql="SELECT json FROM records"+where+" ORDER BY rowid DESC LIMIT ?1 OFFSET ?2";Stmt q(reader.p,sql.c_str());bind(q);while(q.step()==SQLITE_ROW){auto entry=json::parse(q.str(0));project_attachment_manifest(entry);records.push_back(std::move(entry));}
 auto count="SELECT COUNT(*) FROM records"+where;Stmt n(reader.p,count.c_str());bind(n);n.step();return {{"records",records},{"total",sqlite3_column_int64(n.p,0)}};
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
  while(q.step()==SQLITE_ROW){
   auto state=json::parse(q.str(2));
   const auto rec_id=state.contains("record_id")&&state["record_id"].is_string()?state["record_id"].get<std::string>():(state.contains("session_id")&&state["session_id"].is_string()?state["session_id"].get<std::string>():std::string());
   bool barrier_committed=false;json committed_rec;
   if(!rec_id.empty()){
    try{committed_rec=record(rec_id);barrier_committed=committed_rec.value("measurement_started",false);}catch(const Error&){}
   }
   if(barrier_committed){
    // Crash occurred AFTER session.sqlite committed measurement_started=true and
    // BEFORE operations.status="started" was written -> reconcile to "started".
    state["status"]="started";state["phase"]="ready";
    if(!state.contains("completed_host_ns")&&committed_rec.contains("actual_start_host_ns")&&committed_rec["actual_start_host_ns"].is_string())
     state["completed_host_ns"]=committed_rec["actual_start_host_ns"];
    state["recovered_at_utc"]=utc_timestamp();
    if(state.value("cleanup","")!="confirmed")state["cleanup"]="unconfirmed";
   }else{
    state["status"]="failed";state["phase"]="interrupted";state["reason"]="core_interrupted";state["recovered_at_utc"]=utc_timestamp();state["cleanup"]="unconfirmed";
   }
   interrupted.emplace_back(q.str(0),q.str(1),std::move(state));
  }}
 // Also reconcile cross-DB barrier crashes where operations marked 'started'
 // before session.sqlite committed measurement_started=true.
 {Stmt q(catalog_,"SELECT instance,id,json FROM operations WHERE json_extract(json,'$.status')='started'");
  while(q.step()==SQLITE_ROW){
   auto state=json::parse(q.str(2));
   const auto rec_id=state.contains("record_id")&&state["record_id"].is_string()?state["record_id"].get<std::string>():(state.contains("session_id")&&state["session_id"].is_string()?state["session_id"].get<std::string>():std::string());
   if(rec_id.empty())continue;
   try{
    auto rec=record(rec_id);
    if(rec.value("lifecycle","")=="ended"&&rec.value("stop_reason","")=="core_interrupted"&&rec.value("measurement_started",true)==false){
     state["status"]="failed";state["phase"]="interrupted";state["reason"]="core_interrupted";state["recovered_at_utc"]=utc_timestamp();
     if(state.value("cleanup","")!="confirmed")state["cleanup"]="unconfirmed";
     interrupted.emplace_back(q.str(0),q.str(1),std::move(state));
    }
   }catch(const Error&){}
  }}
 for(auto&[instance,operation,state]:interrupted)save_operation(instance,operation,state);
}
std::optional<json> Storage::operation(const std::string&i,const std::string&o){Stmt q(catalog_,"SELECT json FROM operations WHERE instance=?1 AND id=?2");q.bind(1,i);q.bind(2,o);if(q.step()==SQLITE_ROW)return json::parse(q.str(0));return std::nullopt;}
json Storage::pending_operation_cleanup(){
 json result=json::array();std::set<std::string>seen;
 Stmt q(catalog_,"SELECT instance,id,json FROM operations WHERE EXISTS (SELECT 1 FROM json_each(operations.json,'$.sources') WHERE json_extract(value,'$.probe_cleanup') IN ('pending','unconfirmed')) OR EXISTS (SELECT 1 FROM json_each(operations.json,'$.deployments') WHERE json_extract(value,'$.probe_cleanup') IN ('pending','unconfirmed'))");
 auto collect=[&](const std::string&inst,const std::string&op_id,const std::string&fallback_source,const json&state,const json&details){
  if(!details.is_object())return;
  auto cleanup=details.value("probe_cleanup","");if(cleanup!="pending"&&cleanup!="unconfirmed")return;
  if(!details.contains("deployment")||!details.contains("serial"))return;
  const auto dep=details.at("deployment").get<std::string>();
  if(!seen.insert(dep).second)return;
  const auto src=details.value("group",fallback_source);
  const auto gen=details.value("generation",std::string("0"));
  const auto attempt=details.value("attempt",std::string(""));
  const auto task_key=details.value("task_key",!attempt.empty()?(gen+"/"+src+"_a"+attempt):(gen+"/"+src));
  const auto rec_id=state.contains("record_id")&&state["record_id"].is_string()?state["record_id"].get<std::string>():(state.contains("session_id")&&state["session_id"].is_string()?state["session_id"].get<std::string>():std::string());
  bool expect_ft=details.value("expect_frametimeline",false);
  if(!details.contains("expect_frametimeline")&&src=="frame"&&details.contains("metrics")&&details["metrics"].is_array()){
   for(const auto&m:details["metrics"])if(m=="system_jank"){expect_ft=true;break;}
  }
  result.push_back({{"instance",inst},{"operation",op_id},{"record_id",rec_id},{"source",src},{"task_key",task_key},{"attempt",attempt},{"deployment",dep},{"serial",details.at("serial")},{"boot_id",details.value("boot_id",std::string())},{"hardware_serial",details.value("hardware_serial",std::string())},{"generation",gen},{"expect_frametimeline",expect_ft}});
 };
 while(q.step()==SQLITE_ROW){
  auto state=json::parse(q.str(2));
  const auto inst=q.str(0),op_id=q.str(1);
  if(state.contains("deployments")&&state["deployments"].is_object()){
   for(auto&[key,details]:state["deployments"].items())collect(inst,op_id,key,state,details);
  }
  if(state.contains("sources")&&state["sources"].is_object()){
   for(auto&[source,details]:state["sources"].items())collect(inst,op_id,source,state,details);
  }
 }
 return result;
}
}
