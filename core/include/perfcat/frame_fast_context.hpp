#pragma once
#include "frame_selection.hpp"
namespace perfcat {
// This path uses a *new* SF composition/hierarchy dump for every poll. A saved
// name is only a speculative latency query key; ownership is never cached.
inline std::optional<helper::LayerEvidence> fast_frame_evidence(const std::string&dump,const json&target,const helper::LayerEvidence&previous){
 if(previous.adapter!="sf_flat_tree_v1"||previous.owner_evidence!="direct_layer_pid_uid"||
    dump.find("Composition list (top to bottom)")==std::string::npos||dump.find("Layer Hierarchy")==std::string::npos||helper::surface_layers::dump_failed(dump))return {};
 const auto data=helper::surface_layers::metadata(dump);std::string names;
 for(const auto&[id,layer]:data.flat){
  if(layer.name.empty())continue;
  auto name=helper::surface_layers::list_name(layer.name);
  if(!name||!name->has_id||name->id!=id||layer.conflict)return {};
  names+=layer.name+'\n';
 }
 if(names.empty())return {};
 try{
  auto observed=observe_frame_layers({{"layers",names},{"metadata",dump}},target);
  const auto&value=observed.selected;
  if(!value.owner_verified||!value.visible||value.owner_evidence!="direct_layer_pid_uid"||value.layer_id!=previous.layer_id||value.layer_name!=previous.layer_name)return {};
  // An unverified visible target candidate requires the independent inventory
  // and WM parent-chain path; do not resolve ambiguity by omitting that source.
  for(const auto&candidate:observed.candidates)if(candidate.visible&&!candidate.owner_verified&&helper::surface_layers::package_hint(candidate.layer_name,target.at("package").get<std::string>())){
   auto layer=data.flat.find(candidate.layer_id);
   if(layer!=data.flat.end()&&layer->second.buffer_known&&!layer->second.buffer)continue;
   return {};
  }
  return value;
 }catch(const std::exception&){return {};}
}
}
