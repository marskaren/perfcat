#pragma once
#include "frame_selection.hpp"
#include "perfcat/pc_frame_reference.hpp"
#include <deque>

namespace perfcat {
using FrameInputs = std::map<std::string,std::string>;
struct FrameEvidenceBatch {
 FrameInputs inputs;
 json meta=json::object();
};
json layer_details(const helper::LayerEvidence& layer);
helper::FrameTarget frame_identity(const json& target,uint64_t generation,const helper::LayerEvidence& layer);

class FrameDiagnostics {
 fs::path root_,helper_;
 json target_;
 uint64_t generation_;
 std::string operation_;
 std::deque<FrameEvidenceBatch> batches_;
 std::map<std::string,fs::path> saved_;
public:
 FrameDiagnostics(fs::path root,fs::path helper,json target,uint64_t generation,std::string operation);
 FrameEvidenceBatch& begin(uint64_t start);
 FrameEvidenceBatch& current(){return batches_.back();}
 json failure(const std::string& stage,const std::string& cause) noexcept;
};
json replay_frame_evidence(const fs::path& directory);
}
