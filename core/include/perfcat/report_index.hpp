#pragma once
#include "report_dataset.hpp"
#include <functional>
namespace perfcat::report {
// Build from the original reducer contributions. Replaces resource JSON with
// sufficient statistics on immutable Label boundaries and raw plot points.
void build_resource_index(Dataset&data,std::function<void()>checkpoint={});
void cache_label_results(Dataset&data,const std::vector<json>&results,std::function<void()>checkpoint={});
std::optional<json> cached_label_result(const Dataset&data,const Selection&selection);
class ResourceIndexQuery {
    const Dataset&data_;Selection selection_;const json&header_;json summary_,qualities_;
    std::vector<size_t> selected_atoms_;
    uint64_t fps_frames_{},fps_effective_{};
    size_t atom_{},frame_{},exclusion_{};
    std::vector<json> totals_;
public:
    ResourceIndexQuery(const Dataset&,const Selection&);
    bool step(size_t budget=32);
    std::pair<json,json>finish();
};
const json& index_header(const Dataset&data);
void validate_resource_index(const Dataset&data,bool cached_results=true);
// Validate one result packet and retain only displayable scalar cells.
json validated_row_metrics(const Dataset&data,size_t packet_index);
}
