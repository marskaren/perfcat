#pragma once
#include "report_frames.hpp"
#include "sample_statistics.hpp"
#include "quality.hpp"
#include <memory>

namespace perfcat::report {
struct FrameColumns {
    std::array<std::vector<uint64_t>,7> times;
    std::array<std::vector<uint32_t>,3> categories;
    void resize(size_t count);
    void* column(unsigned index);
    size_t size()const{return times[0].size();}
    FrameFact at(size_t index)const;
    void append(const FrameFact& frame);
};
// Variable-length UTF-8 columns contain resource events and state/quality
// evidence. Per-frame facts and presentation timestamps use integer columns.
struct Dataset {
    json metadata;
    FrameColumns frames;
    std::vector<uint32_t> event_offsets;
    std::vector<char> event_utf8;
    std::vector<uint64_t> presentations;
    mutable std::vector<Range> frame_blocks;
    mutable json resource_header;
    mutable Ranges resource_atoms;
    void allocate(const json& counts);
    void* column(unsigned index);
    void validate(bool cached_results=true)const;
    void append_event(json event);
    json event(size_t index,bool reconstruct_presentations=true)const;
};
class ResourceIndexQuery;
class AnalysisTask {
    const Dataset& data_;
    Selection selection_;
    SampleAccumulator samples_;
    QualityAccumulator quality_;
    std::unique_ptr<FrameSummary> frames_;
    std::shared_ptr<ResourceIndexQuery> index_;
    json condition_metadata_;
    bool collect_conditions_{};
    size_t event_cursor_{},frame_cursor_{};
    std::optional<json> completed_;
public:
    AnalysisTask(const Dataset& data,const json& selection);
    bool step(size_t budget=4096);
    json finish();
};
}
