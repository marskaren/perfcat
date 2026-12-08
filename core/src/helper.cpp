#include "perfcat/helper_client.hpp"
#include "perfcat/power.hpp"
#include "perfcat/helper.hpp"
#include <set>
#include <future>
#include "perfcat/observations.hpp"
namespace perfcat {
namespace {uint16_t u16(const uint8_t*p){return p[0]|uint16_t(p[1])<<8;}uint32_t u32(const uint8_t*p){return u16(p)|uint32_t(u16(p+2))<<16;}uint64_t u64(const uint8_t*p){return u32(p)|uint64_t(u32(p+4))<<32;}void put(std::vector<uint8_t>&b,uint64_t n,size_t bytes){for(size_t i=0;i<bytes;i++)b.push_back(static_cast<uint8_t>(n>>(8*i)));}void need(bool b){if(!b)throw Error("helper_protocol","手机采集协议无效");}}
std::vector<HelperMessage> HelperDecoder::feed(const std::vector<uint8_t>&bytes){if(buffer_.size()+bytes.size()>131072)throw Error("helper_limit","手机消息缓存超限");buffer_.insert(buffer_.end(),bytes.begin(),bytes.end());std::vector<HelperMessage>out;while(buffer_.size()>=24){auto*p=buffer_.data();need(p[0]=='P'&&p[1]=='F'&&p[2]=='H'&&p[3]=='1'&&(u16(p+4)==1||u16(p+4)==2||u16(p+4)==3||u16(p+4)==4||u16(p+4)==5)&&u32(p+12)==0);auto len=u32(p+8);need(len<=65536);if(buffer_.size()<24+len)break;auto seq=u64(p+16);need(seq>sequence_);sequence_=seq;auto kind=u16(p+6),version=u16(p+4);p+=24;json data;if(kind==1){need(len>=60&&u16(p+58)==0);auto sl=u16(p+52),pl=u16(p+54),bl=u16(p+56);need(60U+sl+pl+bl==len);data={{"boot_ns",dec(u64(p))},{"mono_ns",dec(u64(p+8))},{"clock_ticks",dec(u64(p+16))},{"start_ticks",dec(u64(p+24))},{"pid",dec(u32(p+32))},{"mask",u32(p+36)},{"period_ms",u32(p+40)},{"lease_ms",u32(p+44)},{"hard_limit_seconds",u32(p+48)},{"session",std::string(reinterpret_cast<const char*>(p+60),sl)},{"package",std::string(reinterpret_cast<const char*>(p+60+sl),pl)},{"boot_id",std::string(reinterpret_cast<const char*>(p+60+sl+pl),bl)}};
 }else if(kind==2||kind==5){need(kind!=5||version>=3);need(len>=36);data={{"boot_ns",dec(u64(p))},{"mono_ns",dec(u64(p+8))},{"start_ticks",dec(u64(p+16))},{"pid",dec(u32(p+24))},{"mask",u32(p+28)},{"fields",json::object()}};auto n=u32(p+32);need(n<=16);size_t off=36;std::set<uint16_t>seen;for(uint32_t i=0;i<n;i++){need(off+8<=len);auto tag=u16(p+off),status=u16(p+off+2);auto size=u32(p+off+4);off+=8;need(off+size<=len&&tag>=1&&tag<=16&&status<=5&&seen.insert(tag).second);json field={{"status",status}};if(status!=0)need(size==0);else if(tag==1){need(size==16);field["utime"]=dec(u64(p+off));field["stime"]=dec(u64(p+off+8));}else if(tag==2){need(size==64);field["ticks"]=json::array();for(size_t k=0;k<8;k++)field["ticks"].push_back(dec(u64(p+off+k*8)));}else if(tag==3||tag==5||tag==6||tag==11||tag==13){need(size==8);field["value"]=dec(u64(p+off));}else if(tag==7){need(size==8);field["value"]=std::to_string(static_cast<int64_t>(u64(p+off)));
}else if(tag==14||tag==15||tag==16){need(version>=4&&size>0&&size<=32768);field["observation"]=json::parse(std::string(reinterpret_cast<const char*>(p+off),size));need(field["observation"].is_object()&&field["observation"].value("schema",0)==1);
}else if(tag==12){need(size>0&&size%36==0);field["times"]=json::object();for(size_t k=0;k<size;k+=36){auto q=p+off+k;auto key=std::to_string(u16(q));need(u16(q)>=1&&u16(q)<=16&&u16(q)!=12&&u16(q+2)==0&&!field["times"].contains(key));field["times"][key]={{"boot_begin_ns",dec(u64(q+4))},{"mono_begin_ns",dec(u64(q+12))},{"boot_end_ns",dec(u64(q+20))},{"mono_end_ns",dec(u64(q+28))}};need(u64(q+20)>=u64(q+4)&&u64(q+28)>=u64(q+12));}
}else if(tag==9){need(size>=4);auto count=u32(p+off);need(count<=1024&&size==4+count*16);field["cores"]=json::array();for(uint32_t k=0;k<count;k++){auto*item=p+off+4+k*16;field["cores"].push_back({{"cpu",u32(item)},{"status",u16(item+4)},{"online",u16(item+6)},{"khz",dec(u64(item+8))}});}
}else if(tag==10){need(size>=4);auto count=u32(p+off);need(count<=256);field["interfaces"]=json::array();size_t cursor=4;for(uint32_t k=0;k<count;k++){need(cursor+20<=size);auto*item=p+off+cursor;auto name_len=u16(item);need(name_len>0&&name_len<=128&&cursor+20+name_len<=size);field["interfaces"].push_back({{"name",std::string(reinterpret_cast<const char*>(item+20),name_len)},{"class",u16(item+2)},{"rx_bytes",dec(u64(item+4))},{"tx_bytes",dec(u64(item+12))}});cursor+=20+name_len;}need(cursor==size);
}else{need(size>0&&size<4096);field["value"]=std::string(reinterpret_cast<const char*>(p+off),size);}data["fields"][std::to_string(tag)]=field;off+=size;}need(off==len);if(data["fields"].contains("12")){for(auto it=data["fields"]["12"]["times"].begin();it!=data["fields"]["12"]["times"].end();++it){need(data["fields"].contains(it.key()));data["fields"][it.key()]["read_time"]=it.value();}data["fields"].erase("12");}
 }else if(kind==3){need(len==16&&u32(p+12)==0);data={{"boot_ns",dec(u64(p))},{"reason",u32(p+8)}};}else if(kind==4){need(len==16);data={{"boot_ns",dec(u64(p))},{"mono_ns",dec(u64(p+8))}};}else throw Error("helper_kind","未知手机消息类型");data["wire_protocol_version"]=version;if(kind==5)data["stop_read_kind"]="boundary_closure";out.push_back({kind,seq,data});buffer_.erase(buffer_.begin(),buffer_.begin()+24+len);}return out;}
std::vector<uint8_t> helper_control(uint16_t kind,uint64_t sequence,const std::string&session){std::vector<uint8_t>b={'P','F','H','1'};put(b,2,2);put(b,kind,2);put(b,session.size(),4);put(b,0,4);put(b,sequence,8);b.insert(b.end(),session.begin(),session.end());return b;}
std::vector<uint8_t> helper_finalize_control(uint64_t sequence,const std::string&session,uint64_t target){
 need(target>0&&!session.empty()&&session.size()<=80);
 std::vector<uint8_t>b={'P','F','H','1'};put(b,3,2);put(b,102,2);put(b,session.size()+8,4);put(b,0,4);put(b,sequence,8);put(b,target,8);b.insert(b.end(),session.begin(),session.end());return b;
}
std::optional<uint64_t> helper_terminal_target(const json&clock,uint64_t cutoff){
 try{auto lo=std::stoll(clock.at("offset_lower_ns").get<std::string>()),hi=std::stoll(clock.at("offset_upper_ns").get<std::string>());if(hi<lo)return {};
  if(lo>=0){if(cutoff<=static_cast<uint64_t>(lo))return {};return cutoff-static_cast<uint64_t>(lo);}
  auto add=static_cast<uint64_t>(-(lo+1))+1;if(cutoff>UINT64_MAX-add)return {};return cutoff+add;
 }catch(const std::exception&){return {};}
}
namespace {
std::shared_ptr<std::timed_mutex> caps_probe_mutex(const std::string& key){
 static std::mutex mu;
 static std::map<std::string,std::weak_ptr<std::timed_mutex>> locks;
 std::lock_guard guard(mu);
 auto v=locks[key].lock();
 if(!v){v=std::make_shared<std::timed_mutex>();locks[key]=v;}
 return v;
}
}
HelperCapabilities probe_helper_capabilities(const Adb&adb,const std::string&serial,const std::string&deployed_path,const std::string&boot_id,const std::string&helper_sha256){
 adb.check();
 const std::string cache_key=(!boot_id.empty()&&!helper_sha256.empty())?(utf8_path(adb.executable())+"/"+serial+"/"+boot_id+"/"+helper_sha256):"";
 auto cache=adb.task()?adb.task()->deployment:nullptr;
 auto lookup_cache=[&]()->std::optional<HelperCapabilities>{
  if(!cache||cache_key.empty())return std::nullopt;
  std::lock_guard lock(cache->mutex);
  if(auto it=cache->helper_capabilities.find(cache_key);it!=cache->helper_capabilities.end()){
   adb.cost("helper_capabilities_cache_hits");
   HelperCapabilities caps;caps.legacy=it->second.value("legacy",false);
   for(const auto&f:it->second.value("features",json::array()))if(f.is_string())caps.features.insert(f.get<std::string>());
   return caps;
  }
  return std::nullopt;
 };
 if(auto hit=lookup_cache())return *hit;
 std::shared_ptr<std::timed_mutex> key_mu;
 std::unique_lock<std::timed_mutex> key_guard;
 if(cache&&!cache_key.empty()){
  key_mu=caps_probe_mutex(cache_key);
  key_guard=std::unique_lock<std::timed_mutex>(*key_mu,std::defer_lock);
  while(!key_guard.try_lock_for(std::chrono::milliseconds(20)))adb.check();
  if(auto hit=lookup_cache())return *hit;
 }
 adb.cost("helper_capabilities_probes");
 auto res=adb.shell_detailed(serial,{deployed_path,"--capabilities","v1"},2000);
 HelperCapabilities caps;
 if(res.exit_code==0){
  json parsed;
  try{parsed=json::parse(res.out);}catch(const std::exception&){throw Error("helper_protocol","手机采集组件能力声明格式无效");}
  if(!parsed.is_object()||parsed.value("contract","")!="perfcat-helper-caps-v1"||!parsed.contains("features")||!parsed["features"].is_array())
   throw Error("helper_protocol","手机采集组件能力声明协议不兼容");
  for(const auto&f:parsed["features"]){
   if(!f.is_string())throw Error("helper_protocol","手机采集组件能力项格式无效");
   caps.features.insert(f.get<std::string>());
  }
 }else{
  const bool exact_legacy_err=res.err=="perfcat-helper: unknown option\n"||(!res.used_smart_socket&&res.err=="perfcat-helper: unknown option\r\n");
  if(res.out.empty()&&res.exit_code==2&&exact_legacy_err){
   caps.legacy=true;
   adb.cost("helper_legacy_capability_fallbacks");
  }else{
   throw Error("helper_protocol","手机采集组件能力探测返回异常");
  }
 }
 if(cache&&!cache_key.empty()){
  json entry={{"legacy",caps.legacy},{"features",json::array()}};
  for(const auto&f:caps.features)entry["features"].push_back(f);
  std::lock_guard lock(cache->mutex);
  cache->helper_capabilities[cache_key]=std::move(entry);
 }
 return caps;
}
static json read_clock_map(const std::string&serial,const std::string&path,const Adb*adb,uint16_t server_port=0){
 const uint16_t port=server_port?server_port:(adb?adb->stream_port():Adb::default_adb_server_port());
 const std::string host=adb?adb->stream_host():Adb::default_adb_endpoint().host;
 if(adb){adb->check();adb->cost("clock_requests");adb->cost("requests");adb->cost("adb_smart_socket_requests");}auto requested=host_now_ns();AdbStream stream(serial,{path,"--clock"},2000,[adb]{return adb&&adb->cancelled();},port,host);HelperDecoder decoder;std::vector<uint8_t>bytes;while(host_now_ns()-requested<2000000000ULL){if(adb)adb->check();if(stream.read(bytes,20))for(auto&message:decoder.feed(bytes))if(message.kind==4){auto received=host_now_ns();if(received-requested>500000000ULL)throw Error("clock_uncertain","设备时钟映射往返超过500ms");auto mono=number(message.data,"mono_ns");return {{"host_request_ns",dec(requested)},{"host_response_ns",dec(received)},{"device_mono_ns",dec(mono)},{"device_boot_ns",message.data.at("boot_ns")},{"offset_lower_ns",std::to_string(static_cast<int64_t>(requested)-static_cast<int64_t>(mono)-16000000)},{"offset_upper_ns",std::to_string(static_cast<int64_t>(received)-static_cast<int64_t>(mono)+16000000)},{"clock_resolution_allowance_ns","16000000"}};}if(stream.exited()){if(decoder.has_buffered_bytes())throw Error("helper_protocol","设备时钟映射协议流在完整帧前意外截断");break;}}throw Error("clock_unavailable","无法建立手机采集时钟映射");
}
json helper_clock_map(const std::string&serial,const std::string&path,const Adb*adb,bool force,const std::string&boot_id,uint16_t server_port){
 const uint16_t port=server_port?server_port:(adb?adb->stream_port():Adb::default_adb_server_port());
 if(!adb||!adb->task())return read_clock_map(serial,path,adb,port);
 auto cache=adb->task()->clocks;
 const auto key=boot_id.empty()?serial:(serial+"/"+boot_id);
 uint64_t my_epoch=0,my_key_epoch=0;
 {
  std::lock_guard lock(cache->mutex);
  adb->check();
  my_epoch=cache->epoch.load(std::memory_order_acquire);
  if(force){
   cache->mappings.erase(key);
   my_key_epoch=++cache->key_epochs[key];
  }else{
   if(auto ke=cache->key_epochs.find(key);ke!=cache->key_epochs.end())my_key_epoch=ke->second;
   auto it=cache->mappings.find(key);
   const auto now=host_now_ns();
   if(it!=cache->mappings.end()){
    const auto response=number(it->second,"host_response_ns");
    if(response&&now>=response&&now<response+30000000000ULL){adb->cost("clock_cache_hits");return it->second;}
   }
  }
 }
 auto value=read_clock_map(serial,path,adb,port);
 {
  std::lock_guard lock(cache->mutex);
  auto ke=cache->key_epochs.find(key);
  const uint64_t current_key_epoch=ke==cache->key_epochs.end()?0:ke->second;
  if(cache->epoch.load(std::memory_order_acquire)==my_epoch&&current_key_epoch==my_key_epoch)cache->mappings[key]=value;
 }
 return value;
}
std::vector<uint8_t> helper_api_control(uint64_t sequence,const std::string&session,const json&api){
 auto token=api.at("token").get<std::string>();need(token.size()==32);
 std::vector<uint8_t>b={'P','F','H','1'};put(b,5,2);put(b,103,2);put(b,session.size()+36,4);put(b,0,4);put(b,sequence,8);put(b,api.at("port").get<unsigned>(),4);b.insert(b.end(),token.begin(),token.end());b.insert(b.end(),session.begin(),session.end());return b;
}
bool refresh_collection_clock(bool wifi,bool rebase,uint64_t mapping_age,const std::function<void(bool)>& refresh){
 try{refresh(rebase);return true;}catch(const Error& e){if(!wifi||rebase||e.code!="clock_uncertain")throw;}
 try{refresh(true);return true;}catch(const Error& e){if(e.code!="clock_uncertain"||mapping_age>60000000000ULL)throw;}
 return false;
}
bool clock_requires_remap(const json&clock,uint64_t boot,uint64_t mono){
 if(!clock.is_object()||!clock.contains("device_boot_ns")||!clock.contains("device_mono_ns"))return true;
 auto old=static_cast<int64_t>(number(clock,"device_boot_ns"))-static_cast<int64_t>(number(clock,"device_mono_ns"));
 auto current=static_cast<int64_t>(boot)-static_cast<int64_t>(mono);return std::llabs(current-old)>50000000LL;
}
json map_helper_sample(json sample,const json&clock){
 sample["clock_mapping"]=clock;
 auto bounds=[&](json&destination,uint64_t begin,uint64_t end){auto lower=static_cast<int64_t>(begin)+std::stoll(clock.at("offset_lower_ns").get<std::string>()),upper=static_cast<int64_t>(end)+std::stoll(clock.at("offset_upper_ns").get<std::string>());if(lower<0||upper<lower)throw Error("clock_range","资源时钟映射无效");destination["source_host_lower_ns"]=dec(lower);destination["source_host_upper_ns"]=dec(upper);};
 if(clock_requires_remap(clock,number(sample,"boot_ns"),number(sample,"mono_ns")))throw Error("clock_epoch","资源观测跨越休眠时钟段，不能使用旧映射");
 bounds(sample,number(sample,"mono_ns"),number(sample,"mono_ns"));
 for(auto&field:sample["fields"]){
  if(!field.contains("read_time"))continue;const auto&t=field["read_time"];auto begin=number(t,"mono_begin_ns"),end=number(t,"mono_end_ns");
  auto boot_begin=number(t,"boot_begin_ns"),boot_end=number(t,"boot_end_ns");
  bool good=end>=begin&&boot_end>=boot_begin&&!clock_requires_remap(clock,boot_begin,begin)&&!clock_requires_remap(clock,boot_end,end);
  field["clock_valid"]=good;
  if(good){bounds(field,begin,end);field["mono_ns"]=dec(begin+(end-begin)/2);field["boot_ns"]=dec(boot_begin+(boot_end-boot_begin)/2);}
 }
 return sample;
}
CpuReading cpu_reading(const json&s,const json&h){
 CpuReading r;r.boot_ns=number(s,"boot_ns");r.mono_ns=number(s,"mono_ns");r.pid=number(s,"pid");r.start_ticks=number(s,"start_ticks");r.clock_ticks=number(h,"clock_ticks");auto&f=s.at("fields");
 auto valid=[&](const char*tag){return f.contains(tag)&&f[tag].value("status",1)==0&&f[tag].value("clock_valid",true);};
 if(valid("1")){r.app_valid=true;r.user=number(f["1"],"utime");r.system=number(f["1"],"stime");r.mono_ns=number(f["1"],"mono_ns",r.mono_ns);r.boot_ns=number(f["1"],"boot_ns",r.boot_ns);}
 if(valid("2")){r.system_valid=true;for(size_t i=0;i<8;i++)r.total[i]=std::stoull(f["2"]["ticks"][i].get<std::string>());}
 if(valid("4")){r.online_valid=true;r.online=f["4"]["value"].get<std::string>();}return r;
}
HelperRun::HelperRun(const Adb&adb,fs::path helper,json target,std::string session,std::vector<std::string>metrics,Callback cb,bool probe,unsigned period_ms,unsigned initial_baseline_ms){
 worker_=std::thread([this,adb,helper=std::move(helper),target=std::move(target),session=std::move(session),metrics=std::move(metrics),cb=std::move(cb),probe,period_ms,initial_baseline_ms]{
  bool remote_touched=false,clean=false;json receipt=json::object();auto setup=adb.interruptible([this]{return stop_.load();});
  const auto boot_id=target.value("boot_id",std::string()),hw_serial=target.value("hardware_serial",std::string());
  try{
   auto serial=target.at("serial").get<std::string>();
   setup.check();if(!fs::is_regular_file(helper))throw Error("helper_missing","手机采集组件缺失，请修复安装");
   remote_touched=true;
   auto path=setup.deploy(serial,session,helper,boot_id);if(stop_)throw Error("cancelled","启动已取消");
   std::set<std::string>deps;for(auto&m:metrics)deps.insert(m=="app_cpu_normalized"?"app_cpu":power_metric(m)?"battery_power":m);
   unsigned power_fields=0;for(const auto&m:metrics)power_fields|=helper::power_fields(m);
   unsigned applied_initial_baseline_ms=0;
   const bool has_diff=deps.contains("app_cpu")||deps.contains("system_cpu")||deps.contains("system_network");
   if(!probe&&initial_baseline_ms>0&&has_diff){
    std::string helper_sha=target.value("helper_sha256",std::string());
    if(helper_sha.empty()){try{helper_sha=setup.component_hash(helper);}catch(...){}}
    auto caps=probe_helper_capabilities(setup,serial,path,target.value("boot_id",""),helper_sha);
    if(caps.features.contains("initial_baseline_ms"))applied_initial_baseline_ms=initial_baseline_ms;
    else adb.cost("helper_initial_baseline_omitted");
   }
   bool api_enabled=false;std::string api_port,api_token;
   std::future<json> api_future;
   struct CancelApiOnExit{std::atomic<bool>&stop;~CancelApiOnExit(){stop=true;}} cancel_api{stop_};
   if(power_fields&(helper::current|helper::energy|helper::charge)){
    auto api_task=adb.task()?adb.task()->child("battery_api",host_now_ns()+10000000000ULL):std::make_shared<CollectionTask>();
    if(adb.task()&&adb.task()->deadline_ns.load())api_task->deadline_ns=adb.task()->deadline_ns.load();
    api_future=std::async(std::launch::async,[check=adb.scoped(api_task).interruptible([this]{return stop_.load();}),serial,helper]{
     check.stage("api","begin");
     try{
      const auto api=check.battery_api(serial,helper.parent_path()/"perfcat-battery.apk",false,{});
      if(!api.value("compatible",false)){check.cost(api.value("installed",false)?"api_incompatible":"api_not_installed");check.stage("api","unavailable");return json(nullptr);}
      check.check();check.shell(serial,{"am","start-foreground-service","-n","com.perfcat.battery/.BatteryLeaseService"},4000);
      auto token=unique_id();auto opened=check.shell(serial,{"content","call","--uri","content://com.perfcat.battery.telemetry","--method","open","--arg",token},5000);std::smatch match;
      if(opened.find("perfcat-battery-api-v1")!=std::string::npos&&std::regex_search(opened,match,std::regex("\"port\":([0-9]+)"))){check.check();check.stage("api","ready");return json{{"port",std::stoul(match[1])},{"token",token}};}
     }catch(const std::exception&){}
     check.stage("api","unavailable");return json(nullptr);
    });
    // An explicit battery capability check may wait for its own optional API;
    // normal collection opens its sysfs stream immediately and attaches later.
    if(probe){auto api=api_future.get();if(api.is_object()){api_enabled=true;api_port=dec(api.at("port").get<unsigned>());api_token=api.at("token");}}
   }
   std::string csv;for(auto&m:deps){if(!csv.empty())csv+=',';csv+=m;}
   std::vector<std::string>args={path,"--session",session,"--package",target.at("package").get<std::string>(),"--pid",target.at("pid").get<std::string>(),"--start-ticks",target.at("process_start_ticks").get<std::string>(),"--metrics",csv,"--period-ms",std::to_string(period_ms)};
   if(applied_initial_baseline_ms>0){args.push_back("--initial-baseline-ms");args.push_back(std::to_string(applied_initial_baseline_ms));}
   if(deps.contains("battery")||power_fields){args.push_back("--power-fields");args.push_back(dec(power_fields));}if(probe)args.push_back("--probe");if(api_enabled){args.push_back("--battery-api");args.push_back("--battery-api-port");args.push_back(api_port);args.push_back("--battery-api-token");args.push_back(api_token);}
    auto clock=helper_clock_map(serial,path,&setup,false,target.value("boot_id",""));auto clock_at=number(clock,"host_response_ns",host_now_ns());setup.check();adb.cost("requests");adb.cost("adb_smart_socket_requests");adb.stage("stream","opening");
    // Cancellation interrupts connection setup. Once connected, the supervisor
    // still needs its bounded control channel to finalize/stop the owned lease.
    bool opening=true;AdbStream p(serial,args,3000,[&]{return opening&&setup.cancelled();},setup.stream_port(),setup.stream_host());opening=false;HelperDecoder decoder;
   uint64_t control=1,last_lease=0,stop_at=0,clock_segment=0;uint16_t peer_version=0;json closure=json::object();uint64_t terminal_samples=0;bool got_exit=false,forced=false;uint64_t samples_received=0,cpu_samples=0,net_samples=0;
   bool api_pending=!probe&&api_future.valid(),api_attached=false;
   std::vector<uint8_t>bytes;
   while(true){
    auto now=host_now_ns();if(adb.cancelled())stop_=true;
    if(!stop_&&peer_version>=5&&api_future.valid()&&api_future.wait_for(std::chrono::milliseconds(0))==std::future_status::ready){
     auto api=api_future.get();
     if(api.is_object()){
      setup.check();
      const bool sent=p.write(helper_api_control(control++,session,api));
      adb.stage("api",sent?"attached":"unavailable");
      if(sent){api_attached=true;}
      else{api_pending=false;cb("helper_api_status",{{"available",false},{"reason","电池组件挂接失败"}});}
     }else{
      api_pending=false;
      cb("helper_api_status",{{"available",false},{"reason","可选电池组件不可用"}});
     }
    }
    if(stop_&&!stop_at){
     auto cutoff=stop_cutoff_.load();auto target_mono=helper_terminal_target(clock,cutoff);
     closure={{"requested",cutoff>0},{"cutoff_host_ns",dec(cutoff)},{"observations",json::object()}};
     if(cutoff&&peer_version>=3&&target_mono){
      closure["target_mono_ns"]=dec(*target_mono);closure["clock_mapping"]=clock;closure["status"]="requested";
      if(!p.write(helper_finalize_control(control++,session,*target_mono)))closure["status"]="control_write_failed";
     }else{closure["status"]=cutoff?"unsupported_or_unmapped":"not_requested";p.write(helper_control(101,control++,session));}
     stop_at=now;
    }
    if(!probe&&!stop_at&&now-last_lease>=2000000000ULL){if(!p.write(helper_control(100,control++,session)))break;last_lease=now;}
    if(p.read(bytes,50))for(auto&message:decoder.feed(bytes)){
     auto&m=message.data;m["wire_sequence"]=dec(message.sequence);
     if(message.kind==1){need(m.value("period_ms",0U)==period_ms&&m.value("session","")==session&&m.value("package","")==target.value("package","")&&m.value("boot_id","")==target.value("boot_id","")&&m.value("pid","")==target.value("pid","")&&m.value("start_ticks","")==target.value("process_start_ticks",""));peer_version=m.value("wire_protocol_version",0);if(peer_version!=5)throw Error("helper_version","手机采集组件版本不匹配，需要协议 v5");cb("helper_hello",m);}
     else if(message.kind==2||message.kind==5){
      ++samples_received;
      auto retain_unmapped=[&]{auto raw=m;raw["clock_mapping"]=nullptr;raw["clock_discontinuity"]=true;raw["clock_mapping_valid"]=false;raw["source_host_lower_ns"]=raw["source_host_upper_ns"]=dec(host_now_ns());for(auto&field:raw["fields"])field["clock_valid"]=false;cb("helper_sample",std::move(raw));};
      bool rebase=clock_requires_remap(clock,number(m,"boot_ns"),number(m,"mono_ns"));
      if(rebase||(!stop_at&&host_now_ns()-clock_at>30000000000ULL)){
       // Recalibrate before accepting any values in the new awake segment.
       // Failure emits an explicit gap; the next sample retries calibration.
       try{
        bool fresh=refresh_collection_clock(target.value("transport","")=="wifi",rebase,host_now_ns()-number(clock,"host_response_ns"),[&](bool force){clock=helper_clock_map(serial,path,&adb,force,target.value("boot_id",""));});
        if(fresh)clock_at=number(clock,"host_response_ns",host_now_ns());
        else{m["clock_refresh_delayed"]=true;adb.cost("clock_refresh_delayed");clock_at=host_now_ns()-25000000000ULL;}
        if(rebase)++clock_segment;
       }
       catch(const Error&e){retain_unmapped();cb("helper_error",{{"code",e.code},{"message",e.what()}});continue;}
      }
      try{m=map_helper_sample(m,clock);m["clock_segment"]=dec(clock_segment);m["clock_discontinuity"]=rebase;m["resource_session"]=session;m["boot_id"]=boot_id;
       if(api_pending&&m["fields"].contains("14")){
        const auto&f14=m["fields"]["14"];
        const bool has_api_attempt=f14.contains("observation")&&f14["observation"].is_object()&&
         (f14["observation"].contains("api_status")||f14["observation"].contains("api")||
          f14["observation"].value("source_costs",json::object()).value("api_reads",0)>0);
        if(api_attached&&has_api_attempt)api_pending=false;
        if(api_pending)m["battery_api_pending"]=true;
       }
       if(applied_initial_baseline_ms>0){
        bool is_initial_baseline=false;
        if(m["fields"].contains("1")||m["fields"].contains("2")){if(++cpu_samples==2)is_initial_baseline=true;}
        if(m["fields"].contains("10")){if(++net_samples==2)is_initial_baseline=true;}
        if(is_initial_baseline){m["sample_purpose"]="initial_baseline";m["initial_baseline_ms"]=applied_initial_baseline_ms;}
       }
       if(message.kind==5)++terminal_samples;
       if(stop_at){
        m["stop_read_kind"]=message.kind==5?"boundary_closure":"in_flight";m["resource_stop_cutoff_host_ns"]=dec(stop_cutoff_.load());
        for(auto tag:{"1","2","10"})if(m["fields"].contains(tag)){auto&f=m["fields"][tag];closure["observations"][tag]={{"valid",f.value("status",1)==0&&f.value("clock_valid",false)&&!rebase},{"source_status",f.value("status",1)},{"lower_host_ns",f.value("source_host_lower_ns",std::string("0"))},{"wire_sequence",m["wire_sequence"]}};}
       }
       cb("helper_sample",std::move(m));}
      catch(const Error&e){retain_unmapped();cb("helper_error",{{"code",e.code},{"message",e.what()}});}
     }else if(message.kind==3){got_exit=true;cb("helper_exit",m);}
    }else if(p.exited())break;
    if(stop_at&&host_now_ns()-stop_at>3000000000ULL){forced=true;p.terminate();break;}
   }
   closure["unresolved_sources"]=json::array();
   if(closure.value("requested",false))for(auto [metric,tag]:std::vector<std::pair<std::string,std::string>>{{"app_cpu","1"},{"system_cpu","2"},{"system_network","10"}})if(deps.contains(metric)){
    auto observation=closure["observations"].value(tag,json::object());std::string reason;
    if(observation.empty())reason="no_final_observation_within_stop_budget";
    else if(!observation.value("valid",false))reason="invalid_source_or_clock";
    else if(number(observation,"lower_host_ns")<stop_cutoff_.load())reason="endpoint_before_cutoff";
    if(!reason.empty())closure["unresolved_sources"].push_back({{"metric",metric},{"reason",reason}});
   }
   closure["observation_status"]=closure.value("requested",false)?(closure["unresolved_sources"].empty()?"complete":"incomplete"):"not_requested";
   closure["terminal_sample_count"]=terminal_samples;closure["note"]="source endpoints only; final metric quality remains authoritative";receipt={{"resource_closure",closure},{"stop_requested_host_ns",dec(stop_at)},{"samples_received",samples_received},{"exit_received",got_exit},{"forced_termination",forced},{"completed_host_ns",dec(host_now_ns())}};
   const bool truncated_eof=!got_exit&&decoder.has_buffered_bytes();
   clean=got_exit&&p.exited()&&!truncated_eof;
   if(truncated_eof)cb("helper_error",{{"code","helper_protocol"},{"message","手机采集协议流在完整帧前意外截断"}});
   else if(!got_exit&&!stop_)cb("helper_error",{{"code","helper_exited"},{"message",p.error_text().empty()?"手机采集任务已退出":p.error_text()}});
   if(clean){try{adb.cleanup_scope().cleanup(serial,session,false,boot_id,hw_serial);}catch(const std::exception&){clean=false;}}
  }catch(const Error&e){cb("helper_error",{{"code",e.code},{"message",e.what()}});}catch(const std::exception&e){cb("helper_error",{{"code","helper_failed"},{"message",e.what()}});}
  if(remote_touched&&!clean)try{clean=adb.cleanup_scope().cleanup_if_inactive(target.at("serial"),session,false,boot_id,hw_serial);}catch(...){}
  receipt["cleanup"]=!remote_touched?"not_required":clean?"confirmed":"unconfirmed";cb("helper_finished",std::move(receipt));
 });
}
HelperRun::~HelperRun(){stop_=true;if(worker_.joinable())worker_.join();}
}
