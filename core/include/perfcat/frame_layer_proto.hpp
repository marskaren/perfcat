#pragma once
#include "frame_selection.hpp"
#include <functional>

namespace perfcat {
// SF LayersProto or a single LYRTRACE entry. WindowManager data is requested
// only when the selected content needs a verified parent-window endpoint.
FrameLayerObservation observe_proto_layers(const std::string& sf, const std::string& inventory,
                                          const std::string& wm, const json& target,
                                          const std::string& session_text = {});
struct FrameAdapterPreference {
 uint64_t retry_at{};
 std::string fallback_reason;
};
using FrameServiceRead=std::function<void(const std::string&,const std::string&)>;
FrameLayerObservation resolve_structured_layers(std::map<std::string,std::string>& inputs,const json& target,
                                               FrameAdapterPreference& preference,uint64_t now,json& batch,
                                               const FrameServiceRead& read);
std::string service_payload(std::string reply, const std::string& marker,std::string* rejected=nullptr);
}
