#include "perfcat/frame_layer_proto.hpp"
#include "proto_fields.hpp"
#include <charconv>
#include <cstring>
#include <set>

namespace perfcat {
namespace {
using namespace proto_wire;
using Fields = std::vector<Field>;
using Bytes = std::span<const uint8_t>;
using namespace helper::surface_layers;
constexpr size_t input_limit = 1024 * 1024;
Bytes bytes(const std::string& s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }
const Field* one(const Fields& f, unsigned id, unsigned wire) {
    const Field* out = nullptr;
    for (const auto& v : f) if (v.id == id) {
        if (out || v.wire != wire) throw Error("proto_structure", "重复字段或错误的 protobuf 类型");
        out = &v;
    }
    return out;
}
std::optional<uint32_t> uint32(const Fields& f, unsigned id) {
    const auto* v = one(f, id, 0);
    if (!v) return {};
    if (v->value > UINT32_MAX) throw Error("proto_structure", "整数超出范围");
    return static_cast<uint32_t>(v->value);
}
std::string str(const Fields& f, unsigned id) {
    auto* v = one(f,id,2);
    if (!v) return {};
    if (v->bytes.size() > 4096) throw Error("proto_structure", "图层名称过长");
    return {reinterpret_cast<const char*>(v->bytes.data()),v->bytes.size()};
}
bool positive_region(Bytes value) {
    bool visible = false;
    for (const auto& rect : fields(value)) if (rect.id == 2) {
        if (rect.wire != 2) throw Error("proto_structure","可见区域数据不完整");
        const auto r = fields(rect.bytes);
        const auto coord = [&](unsigned id) { return static_cast<int32_t>(integer(r,id)); };
        visible |= coord(3) > coord(1) && coord(4) > coord(2);
    }
    return visible;
}
struct Surface {
    uint32_t id{};
    std::optional<uint32_t> parent, uid, session_uid, session_pid;
    std::string name;
    bool buffer{}, visible{}, conflict{};
};
using Surfaces = std::map<uint32_t,Surface>;

// AOSP LayersProto (Android 14/17): Layer.metadata[1,6] are raw native int32
// Parcel values from WindowSurfaceController, not decimal strings. Field 53
// is the layer owner UID; a WindowManager-created container may belong to system.
Surfaces surfaces(const std::string& raw) {
    if (raw.empty() || raw.size()>input_limit) throw Error("proto_size","SF 快照为空或超限");
    auto root=fields(bytes(raw));
    if (!root.empty() && root.front().id==1 && root.front().wire==1) {
        if (std::memcmp(root.front().bytes.data(),"LYRTRACE",8)!=0) throw Error("proto_structure","未知 SF 快照封装");
        auto entry=one(root,2,2);
        if (!entry) throw Error("proto_structure","缺少 SF 单帧快照");
        auto snapshot=fields(entry->bytes);
        auto layers=one(snapshot,3,2);
        if (!layers||integer(snapshot,5)) throw Error("proto_composition_missing","SF 快照缺少合成信息");
        root=fields(layers->bytes);
    }
    Surfaces out;
    for (const auto& entry : root) if (entry.id==1) {
        if (entry.wire!=2||out.size()>=8192) throw Error("proto_structure","SF 图层列表无效");
        const auto f=fields(entry.bytes);
        const auto id=uint32(f,1);
        if (!id) throw Error("proto_structure","SF 图层实例 ID 缺失");
        Surface s; s.id=*id; s.name=str(f,2); s.uid=uint32(f,53);
        if (auto p=one(f,25,0);p && p->value<=INT32_MAX) s.parent=static_cast<uint32_t>(p->value);
        if (auto b=one(f,27,2)) {
            auto size=fields(b->bytes);
            s.buffer=integer(size,1)>0 && integer(size,2)>0;
        }
        if (auto r=one(f,7,2)) s.visible=positive_region(r->bytes) && !(integer(f,22)&1);
        for (const auto& m:f) if (m.id==42 && m.wire==2) {
            const auto item=fields(m.bytes); auto key=uint32(item,1);
            if (key!=1U && key!=6U) continue;
            const auto* value=one(item,2,2);
            if (!value || value->bytes.size()!=4) continue;
            uint32_t n=0;
            for(unsigned j=0;j<4;++j) n|=uint32_t(value->bytes[j])<<(8*j);
            auto& owner=key==1U?s.session_uid:s.session_pid;
            if(owner && *owner!=n) s.conflict=true;
            owner=n;
        }
        if(!out.emplace(s.id,std::move(s)).second) throw Error("proto_identity_conflict","SF 快照内图层 ID 重复");
    }
    if(out.empty()) throw Error("proto_structure","未知 SF 图层快照格式");
    return out;
}
struct WmWindow { std::string token,title; std::optional<uint32_t> layer; bool ready{}; };
enum class Node { service,root,container,child,display,area,task,fragment,activity,token,window,legacy_stack,legacy_task };
std::optional<Node> child_type(Node type,unsigned id) {
    using N=Node;
    switch(type) {
    case N::service: if(id==2)return N::root; break;
    case N::root: if(id==1)return N::container;if(id==2)return N::display;if(id==4)return N::window;break;
    case N::container: if(id==5)return N::child;break;
    case N::child: {
        static constexpr N children[]={N::container,N::display,N::area,N::task,N::activity,N::token,N::window,N::fragment};
        if(id>=2&&id<=9)return children[id-2];break;
    }
    case N::display:
        if(id==21)return N::area;
        if(id==1)return N::container;
        // Android 10 DisplayContent.stacks (field 3) was reserved in later schemas.
        if(id==3)return N::legacy_stack;
        break;
    case N::legacy_stack: if(id==3)return N::legacy_task;break;
    case N::legacy_task: if(id==3)return N::activity;break; // AppWindowToken.window_token = 2
    case N::task: if(id==31)return N::fragment;if(id==1)return N::container;break;
    case N::activity: if(id==2)return N::token;break;
    case N::token: if(id==3)return N::window;if(id==1)return N::container;break;
    case N::window: if(id==15)return N::window;[[fallthrough]];
    case N::area: case N::fragment: if(id==1)return N::container;break;
    }
    return {};
}
void collect_windows(Bytes data,Node type,unsigned depth,size_t& count,std::vector<WmWindow>& out) {
    if(depth>64||++count>32768) throw Error("proto_structure","WM 层级超过读取限制");
    const auto f=fields(data);
    if(type==Node::window) {
        auto wc=one(f,1,2);const auto c=wc?fields(wc->bytes):Fields{};
        auto ident=one(c,6,2);if(!ident)ident=one(f,2,2);
        if(ident){
            const auto i=fields(ident->bytes);WmWindow w;w.title=str(i,3);
            if(auto h=one(i,1,0)){
                char token[9];auto end=std::to_chars(token,token+8,static_cast<uint32_t>(h->value),16);
                w.token.assign(token,end.ptr);
            }
            if(auto sc=one(c,7,2))w.layer=uint32(fields(sc->bytes),3);
            w.ready=integer(f,22)==1&&integer(f,23)==1&&!integer(f,35)&&!integer(f,36);
            if(!w.title.empty()&&!w.token.empty())out.push_back(std::move(w));
        }
    }
    for(const auto& v:f)if(auto next=child_type(type,v.id)){
        if(v.wire!=2)throw Error("proto_structure","WM 层级字段无效");
        collect_windows(v.bytes,*next,depth+1,count,out);
    }
}
std::string parent_owner(const Surface& child,const Surfaces& all,const std::vector<WmWindow>& wm,
                         const std::vector<Window>& sessions,uint32_t pid,uint32_t uid) {
    std::set<uint32_t> visited;
    auto current=&child;
    while(current&&visited.size()<64){
        if(!visited.insert(current->id).second||current->conflict)return "layer_evidence_conflict";
        const auto raw=list_name(current->name);
        std::string basename=current->name;
        if(raw&&raw->has_id)basename.resize(basename.rfind('#'));
        if(wm.empty()&&!sessions.empty()){
            const auto sp=basename.find(' ');
            if(sp!=std::string::npos&&sp>0&&sp+1<basename.size()){
                const auto tok=basename.substr(0,sp),title=basename.substr(sp+1);
                const Window* endpoint=nullptr;
                for(const auto& s:sessions)if(s.token==tok&&component(s.component)==component(title)){
                    if(endpoint||s.conflict)return "layer_evidence_conflict";
                    endpoint=&s;
                }
                if(endpoint){
                    if(current->session_pid&&*current->session_pid!=pid)return "owner_pid_uid_conflict";
                    if(current->session_uid&&*current->session_uid!=uid)return "owner_pid_uid_conflict";
                    if(endpoint->pid!=pid||endpoint->uid!=uid)return "owner_pid_uid_conflict";
                    if(!endpoint->surface||!endpoint->ready)return "target_visibility_not_verified";
                    return "surface_proto_parent_and_wm_text_session";
                }
            }
        }
        const WmWindow* match=nullptr;
        for(const auto& w:wm){
            if((w.layer && *w.layer!=current->id)||basename!=w.token+" "+w.title)continue;
            if(match)return "layer_evidence_conflict";
            match=&w;
        }
        if(match){
            if(!match->ready)return "target_visibility_not_verified";
            if(current->session_pid&&*current->session_pid!=pid)return "owner_pid_uid_conflict";
            if(current->session_uid&&*current->session_uid!=uid)return "owner_pid_uid_conflict";
            if(current->session_pid==pid&&current->session_uid==uid)return "surface_proto_parent_and_wm_session";
            const Window* endpoint=nullptr;
            for(const auto& s:sessions)if(s.token==match->token&&component(s.component)==component(match->title)){
                if(endpoint||s.conflict)return "layer_evidence_conflict";
                endpoint=&s;
            }
            if(!endpoint)return "proto_wm_session_required";
            if(endpoint->pid!=pid||endpoint->uid!=uid)return "owner_pid_uid_conflict";
            if(!endpoint->surface||!endpoint->ready)return "target_visibility_not_verified";
            return "surface_proto_parent_and_wm_text_session";
        }
        if((current->uid&&current->uid!=uid)||(current->session_pid&&current->session_pid!=pid)||
           (current->session_uid&&current->session_uid!=uid))return "owner_pid_uid_conflict";
        if(!current->parent)break;
        auto it=all.find(*current->parent);
        current=it==all.end()?nullptr:&it->second;
    }
    return "owner_pid_uid_not_verified";
}
} // namespace

FrameLayerObservation observe_proto_layers(const std::string& sf,const std::string& inventory,
                                          const std::string& wm,const json& target,const std::string& session_text) {
    auto all=surfaces(sf);
    if(wm.size()>input_limit)throw Error("proto_size","WM 快照超限");
    std::vector<WmWindow> windows_by_layer;size_t count=0;
    if(!wm.empty())collect_windows(bytes(wm),Node::service,0,count,windows_by_layer);
    const auto sessions=windows(session_text);
    const auto pid=static_cast<uint32_t>(number(target,"pid")),uid=static_cast<uint32_t>(number(target,"uid"));
    const auto pkg=target.at("package").get<std::string>(),manual=selected_frame_layer(target);
    std::map<std::string,Name> names;
    std::map<uint32_t,Name> ids;
    for(const auto& line:lines(inventory)){
        if(trim(line).empty())continue;
        auto name=list_name(line);
        if(!name||!names.emplace(name->raw,*name).second)throw Error("proto_inventory","图层清单不完整或名称重复");
        // Only RequestedLayerState documents that its suffix is an actual ID.
        if(line.starts_with("RequestedLayerState{")&&name->has_id){
            if(name->id>UINT32_MAX||!ids.emplace(static_cast<uint32_t>(name->id),*name).second)
                throw Error("proto_identity_conflict","图层清单内实例 ID 重复");
        }
    }
    if(names.empty())throw Error("proto_inventory","缺少图层原始查询名");
    FrameLayerObservation out;std::set<std::string> represented;
    bool manual_present=false,manual_id_present=false;
    auto manual_id=target.contains("frame_selection")?number(target.at("frame_selection"),"layer_id"):0;
    for(auto& [id,s]:all){
        if(!manual.empty()&&id==manual_id)manual_id_present=true;
        const auto found=ids.find(id);
        if(s.name.empty()&&found!=ids.end())s.name=found->second.raw;
        const bool hint=package_hint(s.name,pkg)||s.name==manual;
        const bool ours=s.session_pid==pid||s.uid==uid||s.session_uid==uid;
        if(!hint&&!ours&&!(s.buffer&&s.visible))continue;
        if(found!=ids.end()&&(found->second.raw!=s.name||
           (s.parent&&found->second.parent_id&&s.parent!=found->second.parent_id))){
            if(hint||ours)throw Error("proto_identity_conflict","SF 与图层清单的名称或父实例发生变化");
            continue;
        }
        if(!names.contains(s.name)){
            if(hint||ours)throw Error("proto_identity_conflict","SF 目标实例与当前图层清单不一致");
            continue;
        }
        if(!represented.insert(s.name).second)throw Error("proto_identity_conflict","多个实例共用同一原始查询名");
        manual_present|=!manual.empty()&&s.name==manual;
        helper::LayerEvidence e;e.adapter="sf_layers_proto_v1";e.layer_name=s.name;e.layer_id=id;e.visible=s.visible;
        if(s.conflict)e.reason="layer_evidence_conflict";
        else if(!s.buffer)e.reason="target_buffer_not_verified";
        else if(!s.visible)e.reason="target_visibility_not_verified";
        else if((s.uid&&s.uid!=uid)||(s.session_uid&&s.session_uid!=uid)||(s.session_pid&&s.session_pid!=pid))e.reason="owner_pid_uid_conflict";
        else if(s.session_pid==pid&&(s.uid==uid||s.session_uid==uid))e.owner_evidence="direct_layer_pid_uid";
        else if(wm.empty()&&sessions.empty())e.reason="proto_window_required";
        else {
            auto proof=parent_owner(s,all,windows_by_layer,sessions,pid,uid);
            if(proof.starts_with("surface_proto_"))e.owner_evidence=proof;else e.reason=proof;
        }
        if(!e.owner_evidence.empty()){e.owner_verified=true;e.reason="owner_and_visibility_verified";}
        if(!hint&&!ours&&!e.owner_verified){
            if(manual.empty()&&s.buffer&&s.visible&&!s.uid&&!s.session_uid&&!s.session_pid&&(e.reason=="proto_window_required"||e.reason=="proto_wm_session_required"))out.missing_evidence=e.reason;
            continue;
        }
        if((manual.empty()||manual==s.name)&&s.buffer&&s.visible&&!e.owner_verified&&
           (e.reason=="proto_window_required"||e.reason=="proto_wm_session_required"||e.reason=="owner_pid_uid_not_verified")){
            out.missing_evidence=e.reason;
        }
        out.candidates.push_back(std::move(e));
    }
    for(const auto& [name,entry]:names)if((package_hint(name,pkg)||name==manual)&&!represented.contains(name)){
        if(!manual.empty()&&name!=manual)continue;
        // Some inventories include offscreen layers excluded by the dump. A
        // missing possible game renderer must be checked with the full path.
        if(name==manual||strip_instance(name).starts_with("SurfaceView"))out.missing_evidence="proto_inventory_incomplete";
    }
    out.selected=helper::select_layer(out.candidates,manual,!manual.empty()&&!manual_present&&!manual_id_present&&!names.contains(manual));
    if(!out.selected.owner_verified && out.missing_evidence.empty() && (out.selected.reason=="no_verified_target_surface"||
       out.selected.reason=="target_surface_missing"||out.selected.reason=="target_visibility_not_verified"||
       out.selected.reason=="target_buffer_not_verified"))out.missing_evidence="proto_target_evidence_missing";
    if(!out.selected.owner_verified)for(const auto& e:out.candidates)
        if((manual.empty()||e.layer_name==manual)&&(e.reason=="owner_pid_uid_conflict"||e.reason=="layer_evidence_conflict")&&e.visible){
            out.selected=e;out.missing_evidence.clear();break;
        }
    return out;
}
FrameLayerObservation resolve_structured_layers(std::map<std::string,std::string>& inputs,const json& target,
                                               FrameAdapterPreference& preference,uint64_t now,json& batch,
                                               const FrameServiceRead& read) {
    const auto input=[&](const std::string& key)->const std::string&{
        static const std::string empty;
        const auto it=inputs.find(key);
        return it==inputs.end()||inputs.contains(key+":error")?empty:it->second;
    };
    auto inspect=[&](){return observe_proto_layers(input("sf_proto"),input("layers"),input("wm_proto"),target,input("windows"));};
    FrameLayerObservation result;
    std::string fallback;
    try {
        if(inputs.contains("layers:error"))throw Error("frame_layer_read_failed","图层清单读取不完整");
        read("sf_proto","SurfaceFlinger --proto");
        result=inspect();
        if(result.missing_evidence=="proto_window_required"){read("wm_proto","window --proto");result=inspect();}
        if(result.missing_evidence=="proto_wm_session_required"){read("windows","window windows");result=inspect();}
        if(!result.missing_evidence.empty()&&input("wm_proto").empty()&&!input("windows").empty()){read("wm_proto","window --proto");result=inspect();}
        fallback=result.missing_evidence;
    }catch(const Error& e){
        if(e.code=="proto_identity_conflict"||e.code=="frame_stop_timeout"||e.code=="operation_cancelled"||e.code=="helper_protocol"||e.code=="pfcs_worker_unreaped")throw;
        fallback=e.code.starts_with("frametimeline_")?"proto_malformed":e.code;
    }
    preference.fallback_reason=fallback;
    if(fallback.empty())return result;
    batch["mode"]="text";batch["fallback_reason"]=fallback;
    const bool transient=fallback=="frame_query_timeout"||fallback=="frame_query"||fallback=="proto_read_incomplete";
    const bool unsupported=fallback=="proto_command_failed"||fallback=="proto_permission_denied"||fallback=="proto_structure";
    preference.retry_at=unsupported?UINT64_MAX:now+(transient?1000000000ULL:5000000000ULL);
    read("metadata","SurfaceFlinger");
    if(input("windows").empty())try{read("windows","window windows");}catch(const Error& e){
        if(e.code=="operation_cancelled"||e.code=="frame_stop_timeout"||e.code=="helper_protocol"||e.code=="pfcs_worker_unreaped")throw;
    }
    return observe_frame_layers(inputs,target);
}
std::string service_payload(std::string reply,const std::string& marker,std::string* rejected){
    auto pos=reply.rfind(marker);
    if(pos==std::string::npos){if(rejected&&reply.size()<=input_limit)*rejected=std::move(reply);throw Error("proto_read_incomplete","系统快照缺少命令结束状态");}
    auto status=reply.substr(pos+marker.size());reply.resize(pos);
    if(status!="0"){if(rejected&&reply.size()<=input_limit)*rejected=std::move(reply);throw Error("proto_command_failed","系统快照命令失败，状态 "+status.substr(0,32));}
    if(reply.size()>input_limit)throw Error("proto_size","单次快照超过 1 MiB");
    return reply;
}
} // namespace perfcat
