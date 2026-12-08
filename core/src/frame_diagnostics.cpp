#include "perfcat/frame_diagnostics.hpp"
#include "perfcat/frame_fast_context.hpp"
#include "perfcat/observations.hpp"
#include "perfcat/frame_layer_proto.hpp"
#include "perfcat/process.hpp"
#include "perfcat/report_selection.hpp"
#include <fstream>
#include <mutex>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace perfcat {
namespace {
constexpr size_t package_limit=16*1024*1024, manifest_limit=1024*1024, retain=10;
const std::vector<std::string> input_names={"clock_before","clock_after","activity","power_proto","power","process","layers","sf_proto","wm_proto","windows","metadata","latency","latency_clock_before","latency_clock_after"};
std::mutex disk;
bool plain(const fs::path& p) {
#ifdef _WIN32
 auto a=GetFileAttributesW(p.c_str());
 return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_REPARSE_POINT);
#else
 return !fs::is_symlink(fs::symlink_status(p));
#endif
}
void write(const fs::path& path,const std::string& value){
 std::ofstream stream(path,std::ios::binary|std::ios::trunc);stream.exceptions(std::ios::badbit|std::ios::failbit);
 stream.write(value.data(),value.size());stream.close();
}
std::string read(const fs::path& path,size_t limit){
 if(!fs::is_regular_file(path)||!plain(path))throw Error("missing_file","诊断文件缺失或类型无效");
 const auto size=fs::file_size(path);if(size>limit)throw Error("size_limit","诊断文件超限");
 std::ifstream s(path,std::ios::binary);s.exceptions(std::ios::badbit);
 std::string data(static_cast<size_t>(size),'\0');
 if(!s.read(data.data(),static_cast<std::streamsize>(size))||s.peek()!=std::char_traits<char>::eof())throw Error("size_limit","读取期间诊断文件大小发生变化");
 return data;
}
void publish_manifest(const fs::path& dir,const json& manifest){
 auto text=manifest.dump(2);if(text.size()>manifest_limit)throw Error("manifest_limit","诊断清单超限");
 auto temp=dir/("manifest-"+unique_id()+".tmp"),dest=dir/"manifest.json";
 try{write(temp,text);
#ifdef _WIN32
 if(!MoveFileExW(temp.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw Error("manifest_write","写入诊断清单失败");
#else
 fs::rename(temp,dest);
#endif
 }catch(...){std::error_code ec;fs::remove(temp,ec);throw;}
}
std::string file_name(size_t batch,const std::string& key){return std::to_string(batch)+"-"+key+((key=="sf_proto"||key=="wm_proto"||key=="power_proto")?".pb":".txt");}
void rotate(const fs::path& root){
 std::vector<fs::path> dirs;
 static const std::regex owned("frame-[a-f0-9]{32}");
 for(auto& p:fs::directory_iterator(root))if(p.is_directory()&&plain(p.path())&&std::regex_match(p.path().filename().string(),owned)&&fs::is_regular_file(p.path()/"manifest.json"))dirs.push_back(p.path());
 std::sort(dirs.begin(),dirs.end(),[](auto& a,auto& b){return fs::last_write_time(a/"manifest.json")>fs::last_write_time(b/"manifest.json");});
 for(size_t i=retain;i<dirs.size();++i){
  // Only remove files in directories created by this writer. Never traverse links or user subdirectories.
  bool own=true;for(auto& f:fs::directory_iterator(dirs[i]))if(!f.is_regular_file()||!plain(f.path()))own=false;
  if(own){for(auto& f:fs::directory_iterator(dirs[i]))fs::remove(f.path());fs::remove(dirs[i]);}
 }
}
}
json layer_details(const helper::LayerEvidence& e){
 return {{"layer_name",e.layer_name},{"layer_id",dec(e.layer_id)},{"eligible",e.owner_verified&&e.visible},{"owner_verified",e.owner_verified},{"visible",e.visible},{"reason_code",e.reason},{"reason",frame_target_reason(e.reason)},{"adapter",e.adapter},{"owner_evidence",e.owner_evidence}};
}
helper::FrameTarget frame_identity(const json&t,uint64_t generation,const helper::LayerEvidence&e){
 return {t.at("serial"),t.at("boot_id"),t.at("package"),t.at("version_code"),e.layer_name,static_cast<uint32_t>(number(t,"pid")),static_cast<uint32_t>(number(t,"uid")),number(t,"process_start_ticks"),generation,e.layer_id};
}
FrameDiagnostics::FrameDiagnostics(fs::path root,fs::path helper,json target,uint64_t gen,std::string op):
 root_(std::move(root)),helper_(std::move(helper)),target_(std::move(target)),generation_(gen),operation_(std::move(op)){}
FrameEvidenceBatch& FrameDiagnostics::begin(uint64_t start){
 if(!batches_.empty() && batches_.back().inputs.empty() && !batches_.back().meta.contains("selected"))batches_.pop_back();
 if(batches_.size()==2)batches_.pop_front();
 batches_.emplace_back();auto& batch=batches_.back();batch.meta={{"begin_ns",dec(start)},{"stage","context"},{"source","surfaceflinger_latency_experimental_v1"},{"read_order",json::array()}};
 return batch;
}
json FrameDiagnostics::failure(const std::string& stage,const std::string& cause) noexcept {
 if(root_.empty()||batches_.empty())return {{"status","unavailable"},{"reason",cause}};
 try{
  std::lock_guard lock(disk);
  fs::create_directories(root_);if(!plain(root_))throw Error("diagnostic_directory","诊断目录类型无效");
  auto& last=batches_.back().meta;
  const auto key=stage+"|"+cause+"|"+last.value("selected",json::object()).value("layer_id","");
  auto known=saved_.find(key);
  if(known!=saved_.end()&&fs::is_directory(known->second)&&plain(known->second)){
   auto m=json::parse(read(known->second/"manifest.json",manifest_limit));
   m["occurrences"]=m.at("occurrences").get<uint64_t>()+1;m["last_seen"]=utc_timestamp();publish_manifest(known->second,m);
   return {{"status","saved"},{"path",utf8_path(known->second)},{"occurrences",m["occurrences"]}};
  }
  auto id="frame-"+unique_id();auto dest=root_/id,temp=root_/("pending-"+id);
  if(!fs::create_directory(temp))throw Error("diagnostic_directory","无法建立唯一的诊断目录");
  try{
   json m={{"format",1},{"id",id},{"operation",operation_},{"target",target_},{"generation",dec(generation_)},{"selection",selected_frame_layer(target_).empty()?"automatic":"manual"},{"stage",stage},{"reason",cause},{"first_seen",utc_timestamp()},{"last_seen",utc_timestamp()},{"occurrences",1},{"core_sha256",sha256_file(module_path())},{"helper_sha256",helper_.empty()?"":sha256_file(helper_)},{"helper_wire_version",5},{"core_protocol_version",1},{"host_clock","monotonic_ns"},{"frame_clock","device_monotonic_ns"},{"batches",json::array()}};
   size_t used=manifest_limit,index=0;
   for(auto& batch:batches_){
    auto record=batch.meta;record["files"]=json::object();
    for(auto& name:input_names){
     auto it=batch.inputs.find(name);auto error=batch.inputs.find(name+":error");json file={{"status",error!=batch.inputs.end()?"failed":"not_requested"}};
     if(error!=batch.inputs.end())file["error"]=error->second.substr(0,512);
     if(it!=batch.inputs.end()){
      const auto& raw=it->second;file["bytes"]=raw.size();
      if(raw.size()>package_limit-used){file["status"]="omitted_limit";}
      else{auto filename=file_name(index,name);write(temp/filename,raw);used+=raw.size();
       file["status"]=error==batch.inputs.end()?"complete":"failed";file["path"]=filename;file["sha256"]=report::sha256(raw);}
     }
     record["files"][name]=std::move(file);
    }
    m["batches"].push_back(std::move(record));++index;
   }
   publish_manifest(temp,m);fs::rename(temp,dest);saved_[key]=dest;rotate(root_);
  }catch(...){std::error_code ec;fs::remove_all(temp,ec);throw;}
  return {{"status","saved"},{"path",utf8_path(dest)},{"occurrences",1}};
 }catch(const std::exception& e){return {{"status","write_failed"},{"reason",cause},{"message",e.what()}};}
}
json replay_frame_evidence(const fs::path& dir){
 if(!plain(dir))throw Error("missing_file","无法打开诊断目录");
 auto m=json::parse(read(dir/"manifest.json",manifest_limit));
 if(m.at("format")!=1||!m.at("batches").is_array()||m["batches"].empty()||m["batches"].size()>2)throw Error("invalid_manifest","未知诊断格式或批次数量");
 const auto& t=m.at("target");helper::SurfaceFlingerReference reference;FrameSelectionGuard guard;
 json out={{"id",m.at("id")},{"stage",m.at("stage")},{"expected_reason",m.at("reason")},{"batches",json::array()}};
 std::string cause;size_t index=0,used=manifest_limit;
 for(auto& b:m["batches"]){
  FrameInputs raw;
  for(auto& name:input_names){
   if(!b.at("files").contains(name)){
    if(name=="power_proto")continue;
    throw Error("invalid_manifest","缺少诊断文件条目 "+name);
   }
   const auto& f=b.at("files").at(name);auto status=f.at("status").get<std::string>();
   if(status=="omitted_limit")throw Error("evidence_incomplete","诊断输入因预算省略");
   if(status=="not_requested")continue;
   if(status!="complete"&&status!="failed")throw Error("invalid_manifest","未知文件状态");
   if(status=="failed")raw[name+":error"]=f.value("error","");
   if(!f.contains("path")){if(status=="complete")throw Error("missing_file","已登记的输入缺少文件");continue;}
   auto filename=file_name(index,name);if(f.at("path")!=filename)throw Error("invalid_manifest","诊断文件名无效");
   auto value=read(dir/filename,package_limit-used);used+=value.size();
   if(value.size()!=number(f,"bytes")||report::sha256(value)!=f.at("sha256").get<std::string>())throw Error("hash_mismatch","诊断文件校验失败 "+filename);
   raw[name]=std::move(value);
  }
  ++index;FrameLayerObservation observation;json item;cause.clear();
  try{
   guard.verify(t,{});
   const auto mode=b.value("mode","");
   if(mode.empty()&&index<m["batches"].size()&&m.at("stage")=="selection"){
    item["status"]="conditions_only";out["batches"].push_back(std::move(item));continue;
   }
   if(mode=="proto"){
    if(!raw.contains("sf_proto"))throw Error("evidence_incomplete","缺少结构化读取结果");
    observation=observe_proto_layers(raw.at("sf_proto"),raw["layers"],raw["wm_proto"],t,raw["windows"]);
   }else if(mode=="fast"){
    auto p=b.at("previous");helper::LayerEvidence prev;prev.layer_name=p.at("layer_name");prev.layer_id=number(p,"layer_id");prev.adapter=p.at("adapter");prev.owner_evidence=p.at("owner_evidence");
    auto fresh=fast_frame_evidence(raw["metadata"],t,prev);if(!fresh)throw Error("evidence_incomplete","快速路径无完整身份依据");
    observation.selected=*fresh;observation.candidates.push_back(*fresh);
   }else if(mode=="text")observation=observe_frame_layers(raw,t);
   else throw Error("evidence_incomplete","未取得可重放的选层输入");
   auto& e=observation.selected;item["selected"]=layer_details(e);item["candidates"]=json::array();
   for(auto& c:observation.candidates)item["candidates"].push_back(layer_details(c));
   guard.verify(t,e);
   if(b.contains("selected") && (b.at("selected").at("layer_id")!=dec(e.layer_id)||b.at("selected").at("layer_name")!=e.layer_name))throw Error("replay_mismatch","选中实例与清单不一致");
   if(!e.owner_verified||!e.visible)cause=e.reason;
   else if(raw.contains("latency")&&b.contains("end_ns")){
    auto conditions=frame_context_conditions(raw,t,number(b,"begin_ns"));conditions["owner_verified"]=e.owner_verified;conditions["visible"]=e.visible;
    const bool verified=frame_conditions_observed(conditions);
    if(b.at("conditions_verified")!=verified)throw Error("evidence_incomplete","无法重现当时的进程与前台条件");
    auto r=reference.accept(frame_identity(t,number(m,"generation"),e),e,raw.at("latency"),number(b,"begin_ns"),number(b,"end_ns"),verified);
    cause=r.reason;item["raw_new_frames"]=r.raw_new_presented_ns.size();item["gap"]=r.gap;item["verified_windows"]=json::array();
    for(auto& run:r.runs)if(run.presented_ns.size()>1)item["verified_windows"].push_back({dec(run.presented_ns.front()),dec(run.presented_ns.back())});
   }else throw Error("evidence_incomplete","缺少独立重放此阶段所需输入");
  }catch(const Error& e){if(e.code=="evidence_incomplete"||e.code=="replay_mismatch")throw;cause=e.code;}
  item["reason"]=cause;out["batches"].push_back(std::move(item));
 }
 out["reason"]=cause;out["reproduced"]=cause==m.at("reason").get<std::string>();return out;
}
} // namespace perfcat
