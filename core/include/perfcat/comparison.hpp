#pragma once
#include "common.hpp"

namespace perfcat {
// Pure policy shared by history/UI/report comparison. Inputs are Storage::read
// results; this function consumes the existing full-data summaries, never chart
// samples. Unknown metadata is retained and cannot become an equality proof.
json compare_records(const json& a_result, const json& b_result,
                     const json& options = json::object());

// Non-overlapping half-open evidence intervals. Missing intervals and unknown
// object/source states remain in the conservative applicable denominator.
// Every N exclusion requires a nonempty evidence field. This changes analysis
// only; callers retain the original source intervals and analysis revision.
json applicability_summary(const std::string& metric_id, const json& intervals,
                           uint64_t from_ns, uint64_t to_ns);
}
