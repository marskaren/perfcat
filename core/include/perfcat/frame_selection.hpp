#pragma once
#include "common.hpp"
#include "perfcat/pc_surface_layers.hpp"
namespace perfcat {
inline std::string selected_frame_layer(const json& target) {
 return target.value("frame_selection",json::object()).value("layer_name","");
}
inline json bind_frame_selection(const json& target,const std::string& name,const std::string& layer_id="") {
 const auto parsed=helper::surface_layers::list_name(name);
 json selection={{"layer_name",name},{"layer_id",layer_id.empty()?dec(parsed?parsed->id:0):layer_id},{"mode","manual"}};
 for(auto key:{"serial","package","boot_id","pid","uid","process_start_ticks"})selection[key]=target.at(key);
 return selection;
}
inline json preserve_frame_selection(const json& previous,json current) {
 if(previous.is_object()&&previous.contains("frame_selection")&&previous.value("serial","")==current.value("serial","")&&previous.value("package","")==current.value("package",""))current["frame_selection"]=previous["frame_selection"];
 return current;
}
// Loss of a manually selected instance is terminal for that capture. A later
// name match, PID reuse, or another verified surface must not change user intent.
class FrameSelectionGuard {
 bool lost_{};
public:
 void verify(const json& target,const helper::LayerEvidence& evidence) {
  if(selected_frame_layer(target).empty())return;
  const auto& selection=target.at("frame_selection");
  lost_|=selection.value("lost",false);
  if(evidence.owner_verified&&selection.value("layer_id","")!=dec(evidence.layer_id))lost_=true;
  for(auto key:{"serial","package","boot_id","pid","uid","process_start_ticks"})
   if(!selection.contains(key)||!target.contains(key)||selection[key]!=target[key])lost_=true;
  if(evidence.absence_verified||evidence.reason=="owner_pid_uid_conflict")lost_=true;
  if(lost_)throw Error("selected_surface_lost","手动选择的窗口实例已失效；帧指标保持未知，请结束测试后重新选择窗口");
 }
};
inline std::string frame_target_reason(std::string_view reason) {
 if(reason=="ambiguous_target_surfaces")return "无法唯一确定采集窗口，请手动选择";
 if(reason=="selected_surface_missing")return "手动选择的窗口已不存在，请重新选择窗口";
 if(reason=="selected_surface_unobserved")return "本次未能确认所选窗口，保留选择并等待重新读取";
 if(reason=="surface_inventory_unverified")return "图层列表读取不完整或格式未确认，等待重新读取";
 if(reason=="layer_evidence_conflict")return "图层证据存在冲突，本批数据未知，等待重新读取";
 if(reason=="target_visibility_not_verified")return "目标窗口当前不可见或可见性证据不足";
 if(reason=="owner_pid_uid_conflict")return "窗口归属与目标进程不一致";
 if(reason=="owner_pid_uid_not_verified")return "缺少可验证的窗口归属证据";
 if(reason=="target_layer_metadata_missing")return "缺少该图层的元数据";
 if(reason=="target_layer_identity_unverified")return "缺少可验证的图层实例编号";
 if(reason=="target_buffer_not_verified")return "该图层未证实具有内容缓冲";
 if(reason=="owner_and_visibility_verified")return "归属与可见性通过验证";
 if(reason=="no_verified_target_surface")return "尚无窗口同时通过归属、内容缓冲和可见性验证";
 if(reason=="target_surface_missing")return "未发现目标应用的窗口候选";
 return std::string(reason);
}
struct FrameLayerObservation {
 std::vector<helper::LayerEvidence> candidates;
 helper::LayerEvidence selected;
 std::string missing_evidence;
};
// A failed/partial query cannot certify disappearance. Probe and collection
// share this boundary so they cannot disagree about the meaning of empty text.
inline FrameLayerObservation observe_frame_layers(const std::map<std::string,std::string>&context,const json&target) {
 for(const auto key:{"layers","metadata"}){
  auto it=context.find(key);
  if(context.contains(std::string(key)+":error")||it==context.end()||helper::surface_layers::trim(it->second).empty()||helper::surface_layers::dump_failed(it->second))
   throw Error("frame_layer_read_failed",std::string("临时读取图层失败（")+key+"）；本批帧数据未知，保留窗口选择并重试");
 }
 const auto wm=context.find("windows");
 const auto wm_text=wm==context.end()||context.contains("windows:error")||helper::surface_layers::dump_failed(wm->second)?"":wm->second;
 std::optional<uint64_t> selected_id;
 if(target.contains("frame_selection")&&target["frame_selection"].contains("layer_id"))selected_id=number(target["frame_selection"],"layer_id");
 auto inspection=helper::inspect_layers(context.at("layers"),context.at("metadata"),target.at("package").get<std::string>(),static_cast<uint32_t>(number(target,"pid")),static_cast<uint32_t>(number(target,"uid")),wm_text,selected_frame_layer(target),selected_id,true);
 if(!inspection.list_verified)throw Error("frame_layer_read_failed",frame_target_reason("surface_inventory_unverified"));
 auto selected=helper::select_layer(inspection.candidates,selected_frame_layer(target),inspection.absence_verified);
 return {std::move(inspection.candidates),std::move(selected)};
}
}
