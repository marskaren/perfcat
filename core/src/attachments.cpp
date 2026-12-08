#include "perfcat/attachments.hpp"
#include "sqlite3.h"
#include <atomic>
#include <fstream>
#include <sstream>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#endif
namespace perfcat {
namespace {
void write_manifest(const fs::path&dir,const json&value){auto temp=dir/"manifest.pending";{std::ofstream out(temp,std::ios::binary|std::ios::trunc);out<<value.dump(2);out.flush();if(!out)throw Error("attachment_write","附件清单写入失败");}
#ifdef _WIN32
 auto handle=CreateFileW(temp.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(handle==INVALID_HANDLE_VALUE)throw Error("attachment_write","附件清单无法同步");auto flushed=FlushFileBuffers(handle);CloseHandle(handle);if(!flushed)throw Error("attachment_write","附件清单同步失败");auto final=dir/"manifest.json";auto deadline=GetTickCount64()+250;for(;;){if(ReplaceFileW(final.c_str(),temp.c_str(),nullptr,0,nullptr,nullptr))break;auto code=GetLastError();if(code==ERROR_FILE_NOT_FOUND&&MoveFileExW(temp.c_str(),final.c_str(),MOVEFILE_WRITE_THROUGH))break;if((code==ERROR_SHARING_VIOLATION||code==ERROR_UNABLE_TO_REMOVE_REPLACED)&&GetTickCount64()<deadline){std::this_thread::sleep_for(std::chrono::milliseconds(10));continue;}throw Error("attachment_write","附件清单发布失败");}
#else
 fs::rename(temp,dir/"manifest.json");
#endif
}
json manifest(const fs::path&dir){auto empty=[](){return json{{"format_version",1},{"enabled",false},{"files",json::array()},{"events",json::array()}};};
#ifdef _WIN32
 auto file=dir/"manifest.json";auto handle=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);if(handle==INVALID_HANDLE_VALUE){if(GetLastError()==ERROR_FILE_NOT_FOUND||GetLastError()==ERROR_PATH_NOT_FOUND)return empty();throw Error("attachment_read","附件清单不可读");}try{LARGE_INTEGER size{};if(!GetFileSizeEx(handle,&size)||size.QuadPart<0||size.QuadPart>8*1024*1024)throw Error("attachment_manifest","附件清单超过预算");std::string bytes(static_cast<size_t>(size.QuadPart),'\0');DWORD used=0;if(!ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&used,nullptr)||used!=bytes.size())throw Error("attachment_read","附件清单读取不完整");CloseHandle(handle);handle=INVALID_HANDLE_VALUE;return json::parse(bytes);}catch(...){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);throw;}
#else
 std::ifstream input(dir/"manifest.json",std::ios::binary);if(!input)return empty();if(fs::file_size(dir/"manifest.json")>8*1024*1024)throw Error("attachment_manifest","附件清单超过预算");return json::parse(input);
#endif
}
void low_priority(){
#ifdef _WIN32
 SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
#endif
}
void sql(sqlite3*db,const char*text){if(sqlite3_exec(db,text,nullptr,nullptr,nullptr)!=SQLITE_OK)throw Error("log_index",sqlite3_errmsg(db));}
struct LogDb{sqlite3*db{};~LogDb(){if(db)sqlite3_close(db);}};
}
json attachment_config(const json&p){
 auto c=p.value("attachments",json::object());if(!c.is_object())throw Error("attachment_config","附件配置无效");auto mode=c.value("screenshots","off"),logs=c.value("logs","off");auto period=c.value("screenshot_period_seconds",5U);
 if((mode!="off"&&mode!="manual"&&mode!="periodic")||(logs!="off"&&logs!="target"&&logs!="device")||(period!=2&&period!=5&&period!=10))throw Error("attachment_config","截图与日志配置无效");
 return {{"screenshots",mode},{"logs",logs},{"screenshot_period_seconds",period},{"screenshot_budget_bytes",512ULL*1024*1024},{"log_budget_bytes",256ULL*1024*1024},{"time_policy","host_capture_interval_and_log_receipt_v1"}};
}
struct AttachmentRun::Impl{
 Adb adb;json target,config,state;fs::path dir;std::function<void(json)>event;mutable std::mutex mutex;std::atomic_bool stopping=false,requested=false;std::atomic_int workers=0;std::thread shots,logs;
 Impl(Adb a,json t,fs::path d,json c,std::function<void(json)>e):adb(std::move(a)),target(std::move(t)),config(std::move(c)),dir(std::move(d)),event(std::move(e)){
  fs::create_directories(dir);state={{"format_version",1},{"enabled",true},{"config",config},{"files",json::array()},{"events",json::array()},{"screenshot_bytes","0"},{"log_bytes","0"},{"status","recording"},{"time_mapping",{{"logs","host receipt; device monotonic timestamp retained; mapping error unknown"},{"screenshots","host capture start/end; no exact rendered-frame claim"}}}};persist();
  if(config["screenshots"]!="off"){++workers;shots=std::thread([this]{shot_loop();--workers;});}if(config["logs"]!="off"){++workers;logs=std::thread([this]{log_loop();--workers;});}
 }
 void persist(){write_manifest(dir,state);}
 json current_target(){std::lock_guard lock(mutex);return target;}
 void report(const std::string&code,const std::string&reason){std::lock_guard lock(mutex);json value={{"code",code},{"reason",reason.substr(0,2000)},{"host_time_ns",dec(host_now_ns())}};if(state["events"].size()<1000)state["events"].push_back(value);try{persist();}catch(...){}try{event(value);}catch(...){} }
 void add_file(json value,uint64_t bytes,const char*key){std::lock_guard lock(mutex);state["files"].push_back(std::move(value));state[key]=dec(number(state,key)+bytes);persist();}
 bool enough(uint64_t bytes){try{return fs::space(dir).available>1024ULL*1024*1024+bytes;}catch(...){return false;}}
 void shot_loop(){low_priority();uint64_t next=host_now_ns(),total=0;bool disabled=false;while(!stopping){auto now=host_now_ns();bool timed=config["screenshots"]=="periodic"&&now>=next;if(!disabled&&(requested.exchange(false)||timed)){
   next=now+number(config,"screenshot_period_seconds",5)*1000000000ULL;
   try{if(!enough(32*1024*1024)){report("screenshot_space","截图已停止：可用空间不足，指标采集优先");disabled=true;continue;}
    {std::lock_guard lock(mutex);if(state["files"].size()>=4000){disabled=true;}}if(disabled){report("screenshot_count_budget","截图已达到4000张上限，已停止新增");continue;}auto t=current_target();auto begin=host_now_ns();auto result=run_process(adb.executable(),adb.with_endpoint_args({"-s",t.at("serial"),"exec-out","screencap","-p"}),5000,32*1024*1024,[this]{return stopping.load();});auto end=host_now_ns();
    if(result.timed_out||result.exit_code||result.out.size()<8||result.out.compare(0,8,std::string("\x89PNG\r\n\x1a\n",8)))throw Error("screenshot_failed",result.err.empty()?"设备未返回完整PNG截图":result.err);
    if(result.out.size()>number(config,"screenshot_budget_bytes")-total){report("screenshot_budget","达到512MiB截图预算，已停止新增截图");disabled=true;continue;}
    auto id=unique_id(),relative="screenshots/"+id+".png";fs::create_directories(dir/"screenshots");auto path=dir/from_utf8(relative);{std::ofstream out(path,std::ios::binary);out.write(result.out.data(),result.out.size());out.flush();if(!out)throw Error("screenshot_write","截图写入失败");}total+=result.out.size();add_file({{"id",id},{"kind","screenshot"},{"path",relative},{"bytes",dec(result.out.size())},{"sha256",sha256_file(path)},{"capture_start_host_ns",dec(begin)},{"capture_end_host_ns",dec(end)},{"device_time_ns",nullptr},{"mapping_error_ns",nullptr}},result.out.size(),"screenshot_bytes");event({{"code","screenshot_saved"},{"id",id}});
   }catch(const std::exception&e){if(!stopping)report("screenshot_failed",e.what());}
  }std::this_thread::sleep_for(std::chrono::milliseconds(50));}}
 void log_loop(){low_priority();try{
  fs::create_directories(dir/"logs");LogDb db;if(sqlite3_open(utf8_path(dir/"log-index.sqlite").c_str(),&db.db)!=SQLITE_OK)throw Error("log_index","无法创建日志索引");sqlite3_busy_timeout(db.db,1000);sql(db.db,"PRAGMA journal_mode=WAL; CREATE TABLE logs(id INTEGER PRIMARY KEY,host_ns INTEGER,device_time TEXT,pid TEXT,level TEXT,tag TEXT,message TEXT,raw TEXT); CREATE INDEX log_time ON logs(host_ns);");
  sqlite3_stmt*row{};if(sqlite3_prepare_v2(db.db,"INSERT INTO logs(host_ns,device_time,pid,level,tag,message,raw) VALUES(?1,?2,?3,?4,?5,?6,?7)",-1,&row,nullptr)!=SQLITE_OK)throw Error("log_index",sqlite3_errmsg(db.db));
  std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> insert(row,sqlite3_finalize);
  uint64_t total=0,part_bytes=0,part_begin=0;size_t part=0;std::ofstream out;std::string relative,pending;std::unique_ptr<Process>process;std::string identity;uint64_t retry_at=0;bool saw_line=false;
  auto close_part=[&]{if(!out.is_open())return;out.flush();out.close();if(part_bytes)add_file({{"id","log-"+std::to_string(part)},{"kind","device_log"},{"path",relative},{"bytes",dec(part_bytes)},{"sha256",sha256_file(dir/from_utf8(relative))},{"capture_start_host_ns",dec(part_begin)},{"capture_end_host_ns",dec(host_now_ns())}},part_bytes,"log_bytes");};
  bool quota=false;while(!stopping&&total<number(config,"log_budget_bytes")){
   uint64_t index_bytes=fs::file_size(dir/"log-index.sqlite");if(fs::exists(dir/"log-index.sqlite-wal"))index_bytes+=fs::file_size(dir/"log-index.sqlite-wal");if(total+index_bytes+8*1024*1024>=number(config,"log_budget_bytes")){quota=true;break;}
   if(!enough(4*1024*1024)){report("log_space","设备日志已停止：可用空间不足");break;}
   auto t=current_target();auto next_identity=t.value("pid",json(nullptr)).dump()+"/"+t.value("process_start_ticks",json(nullptr)).dump();
   if(identity!=next_identity){if(process)process->terminate();process.reset();close_part();pending.clear();if(!identity.empty())report("log_pid_rebind","目标PID或进程代次变化，已开启新的日志边界");identity=next_identity;retry_at=0;}
   if(!process){if(host_now_ns()<retry_at){std::this_thread::sleep_for(std::chrono::milliseconds(100));continue;}auto pid=t.value("pid",json(nullptr));if(config["logs"]=="target"&&!pid.is_number_integer()&&!pid.is_string()){report("log_waiting_pid","目标进程不可读，等待重新绑定");retry_at=host_now_ns()+5000000000ULL;continue;}
    std::vector<std::string>args{"-s",t.at("serial"),"exec-out","logcat","-v","monotonic","-v","usec","-T","1"};if(config["logs"]=="target")args.push_back("--pid="+(pid.is_string()?pid.get<std::string>():pid.dump()));process=std::make_unique<Process>(adb.executable(),adb.with_endpoint_args(std::move(args)));++part;relative="logs/log-"+std::to_string(part)+".log";part_bytes=0;part_begin=host_now_ns();out.open(dir/from_utf8(relative),std::ios::binary);if(!out)throw Error("log_write","无法写入设备日志");
   }
   std::vector<uint8_t>bytes;if(process->read(bytes,100)){
    auto remaining=number(config,"log_budget_bytes")-total;if(bytes.size()>remaining)bytes.resize(static_cast<size_t>(remaining));out.write(reinterpret_cast<char*>(bytes.data()),bytes.size());if(!out)throw Error("log_write","设备日志写入失败");total+=bytes.size();part_bytes+=bytes.size();pending.append(reinterpret_cast<char*>(bytes.data()),bytes.size());
    sql(db.db,"BEGIN");try{size_t newline;while((newline=pending.find('\n'))!=std::string::npos){auto line=pending.substr(0,newline);pending.erase(0,newline+1);if(line.size()>16384)line.resize(16384);std::istringstream input(line);std::string time,pid,tid,level,tag,message;input>>time>>pid>>tid>>level;std::getline(input,tag,':');std::getline(input,message);if(time.empty()||time[0]<'0'||time[0]>'9'){if(line.find("denied")!=std::string::npos||line.find("lost")!=std::string::npos||line.find("dropped")!=std::string::npos)report("log_source_notice",line);continue;}saw_line=true;
      sqlite3_reset(row);sqlite3_clear_bindings(row);sqlite3_bind_int64(row,1,static_cast<sqlite3_int64>(host_now_ns()));int col=2;for(auto&value:{time,pid,level,tag,message,line})sqlite3_bind_text(row,col++,value.c_str(),static_cast<int>(value.size()),SQLITE_TRANSIENT);auto result=sqlite3_step(row);if(result!=SQLITE_DONE)throw Error("log_index",sqlite3_errmsg(db.db));}
     if(pending.size()>65536){pending.clear();report("log_line_limit","单行日志超过64KiB，原始文件保留，界面索引已截断");}sql(db.db,"COMMIT");}catch(...){sqlite3_exec(db.db,"ROLLBACK",nullptr,nullptr,nullptr);throw;}
   }
   if(process->exited()){report("log_disconnected",process->error_text().empty()?"日志流结束或设备断开，等待重连":process->error_text());process.reset();close_part();retry_at=host_now_ns()+5000000000ULL;}
   else if(part_bytes>=4*1024*1024){close_part();++part;relative="logs/log-"+std::to_string(part)+".log";part_bytes=0;part_begin=host_now_ns();out.open(dir/from_utf8(relative),std::ios::binary);}
  }
  if(process)process->terminate();close_part();if(quota||total>=number(config,"log_budget_bytes"))report("log_budget","达到256MiB日志预算，已停止新增日志");if(!saw_line)report("log_no_output","未收到可解析日志；不能据此推断应用没有崩溃");sql(db.db,"PRAGMA wal_checkpoint(TRUNCATE)");
  add_file({{"id","log-index"},{"kind","log_index"},{"path","log-index.sqlite"},{"bytes",dec(fs::file_size(dir/"log-index.sqlite"))},{"sha256",sha256_file(dir/"log-index.sqlite")}},0,"log_bytes");
 }catch(const std::exception&e){report("log_failed",e.what());}}
};
AttachmentRun::AttachmentRun(Adb adb,json target,fs::path directory,json config,std::function<void(json)>event):impl_(std::make_unique<Impl>(std::move(adb),std::move(target),std::move(directory),std::move(config),std::move(event))){}
AttachmentRun::~AttachmentRun(){stop();if(impl_->shots.joinable())impl_->shots.join();if(impl_->logs.joinable())impl_->logs.join();try{std::lock_guard lock(impl_->mutex);impl_->state["status"]="ended";impl_->persist();}catch(...) {}}
void AttachmentRun::request_screenshot(){if(impl_->config["screenshots"]=="off")throw Error("screenshot_disabled","本次未启用截图");if(impl_->requested.exchange(true))throw Error("screenshot_pending","已有待处理截图，未增加队列");}
void AttachmentRun::rebind(json target){std::lock_guard lock(impl_->mutex);impl_->target=std::move(target);}
void AttachmentRun::stop(){impl_->stopping=true;}
bool AttachmentRun::finished()const{return impl_->workers==0;}
json AttachmentRun::snapshot()const{std::lock_guard lock(impl_->mutex);auto result=impl_->state;result.erase("files");result.erase("events");return result;}
json list_attachments(const fs::path&dir,const json&p){
 auto m=manifest(dir);auto files=m.value("files",json::array());auto kind=p.value("kind","");json filtered=json::array(),counts=json::object();
 for(auto&file:files){auto type=file.value("kind","");counts[type]=counts.value(type,0U)+1;if(kind.empty()||kind==type)filtered.push_back(file);}
 size_t offset=p.value("offset",0U),limit=std::min<size_t>(50,p.value("limit",50U));json page=json::array();for(size_t i=offset;i<filtered.size()&&page.size()<limit;++i)page.push_back(filtered[i]);
 if(m.contains("events")){
  auto events=std::move(m["events"]);auto first=p.contains("event_offset")?std::min<size_t>(p.value("event_offset",0U),events.size()):events.size()-std::min<size_t>(50,events.size());
  auto end=first+std::min<size_t>(50,events.size()-first);
  m["events"]=json::array();for(auto i=first;i<end;++i)m["events"].push_back(std::move(events[i]));
  m["event_count"]=events.size();m["next_event_offset"]=end;
 }
 m["files"]=page;m["counts"]=counts;m["total"]=filtered.size();m["next_offset"]=std::min(offset,filtered.size())+page.size();return m;
}
json resolve_attachment(const fs::path&dir,const std::string&id){auto listing=manifest(dir);for(auto&f:listing.at("files")){if(f.at("id")!=id)continue;auto path=from_utf8(f.at("path"));if(path.is_absolute()||path.lexically_normal()!=path||utf8_path(path).find("..")!=std::string::npos)throw Error("attachment_path","附件路径无效");auto absolute=fs::canonical(dir/path);auto relative=absolute.lexically_relative(fs::canonical(dir));if(relative.empty()||relative.is_absolute()||*relative.begin()=="..")throw Error("attachment_path","附件目录不属于当前记录");if(sha256_file(absolute)!=f.at("sha256").get<std::string>())throw Error("attachment_checksum","附件校验失败");auto result=f;result["local_path"]=utf8_path(absolute);return result;}throw Error("attachment_missing","附件不存在或尚未完成");}
json query_device_logs(const fs::path&dir,const json&p,uint64_t origin){if(!fs::exists(dir/"log-index.sqlite"))return {{"rows",json::array()},{"enabled",fs::exists(dir/"manifest.json")},{"time_mapping","host_receipt_unknown_error"}};LogDb db;if(sqlite3_open_v2(utf8_path(dir/"log-index.sqlite").c_str(),&db.db,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)throw Error("log_index","日志索引不可读");sqlite3_busy_timeout(db.db,1000);auto from=p.value("from_ms",0.0),to=p.value("to_ms",28800000.0);if(!std::isfinite(from)||!std::isfinite(to)||from<0||to<from||to>28800000)throw Error("invalid_range","日志时间范围无效");auto cursor=p.value("cursor",0ULL);sqlite3_stmt*q{};const char*text="SELECT id,host_ns,device_time,pid,level,tag,message,raw FROM logs WHERE id>?1 AND host_ns>=?2 AND host_ns<=?3 AND (?4='' OR level=?4) AND instr(tag,?5)>0 AND instr(message,?6)>0 ORDER BY id LIMIT 200";if(sqlite3_prepare_v2(db.db,text,-1,&q,nullptr)!=SQLITE_OK)throw Error("log_index",sqlite3_errmsg(db.db));sqlite3_bind_int64(q,1,cursor);sqlite3_bind_int64(q,2,origin+static_cast<uint64_t>(from*1e6));sqlite3_bind_int64(q,3,origin+static_cast<uint64_t>(to*1e6));int col=4;for(auto key:{"level","tag","query"}){auto value=p.value(key,"");if(value.size()>1000){sqlite3_finalize(q);throw Error("log_filter","日志筛选过长");}sqlite3_bind_text(q,col++,value.c_str(),static_cast<int>(value.size()),SQLITE_TRANSIENT);}json rows=json::array();while(sqlite3_step(q)==SQLITE_ROW){json row={{"id",sqlite3_column_int64(q,0)},{"host_time_ns",dec(static_cast<uint64_t>(sqlite3_column_int64(q,1)))},{"at_ms",(sqlite3_column_int64(q,1)-static_cast<int64_t>(origin))/1e6}};for(auto[key,index]:std::vector<std::pair<std::string,int>>{{"device_time",2},{"pid",3},{"level",4},{"tag",5},{"message",6},{"raw",7}}){auto value=sqlite3_column_text(q,index);row[key]=value?reinterpret_cast<const char*>(value):"";}cursor=sqlite3_column_int64(q,0);rows.push_back(row);}sqlite3_finalize(q);return {{"rows",rows},{"next_cursor",cursor},{"has_more",rows.size()==200},{"time_mapping","host_receipt_unknown_error"}};}
}
