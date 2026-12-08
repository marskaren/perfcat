#pragma once
#include "perfcat/helper.hpp"
#include "perfcat/pc_surface_layers.hpp"
#include <algorithm>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <cctype>

namespace perfcat::helper {
struct FrameTarget {
    std::string serial, boot_id, package, version, layer_name;
    std::uint32_t pid{}, uid{};
    std::uint64_t start_ticks{}, generation{}, layer_id{};
    bool operator==(const FrameTarget&) const = default;
};
struct FrameWindow {
    std::uint64_t start_ns{}, end_ns{}; // [start,end), device MONOTONIC
    bool complete{};
};
struct FramePollResult {
    std::uint64_t refresh_ns{};
    std::vector<std::uint64_t> raw_new_presented_ns;
    std::optional<FrameWindow> window;
    bool context_baseline{}, gap{}, healthy_empty_observation{};
    std::string reason;
    std::vector<LatencyRun> runs;
    std::uint64_t query_duration_ns{}, completion_gap_ns{}, delay_warning_ns{};
    std::size_t invalid_rows{},zero_rows{},pending_max_rows{},duplicate_rows{};
    bool query_delayed{}, poll_delayed{};
};
class SurfaceFlingerReference {
public:
    // Scheduling/transport latency is an operational warning, never proof of
    // history loss. Continuity is determined from the retained frame records.
    explicit SurfaceFlingerReference(std::uint64_t delay_warning_ns = 750'000'000ULL)
        : delay_warning_ns_(delay_warning_ns) {}
    FramePollResult accept(const FrameTarget& target, const LayerEvidence& evidence,
                           std::string_view raw_latency, std::uint64_t read_start_host_ns,
                           std::uint64_t read_end_host_ns, bool condition_evidence_fresh) {
        FramePollResult result;
        result.delay_warning_ns = delay_warning_ns_;
        if (read_end_host_ns < read_start_host_ns || (previous_ && read_start_host_ns < previous_end_ns_)) {
            reset(); result.gap = true; result.reason = "invalid_query_time_order"; return result;
        }
        result.query_duration_ns = read_end_host_ns - read_start_host_ns;
        result.completion_gap_ns = previous_ ? read_end_host_ns - previous_end_ns_ : 0;
        result.query_delayed = result.query_duration_ns > delay_warning_ns_;
        result.poll_delayed = previous_ && result.completion_gap_ns > delay_warning_ns_;
        if (!evidence.owner_verified || !evidence.visible || evidence.layer_name != target.layer_name || !condition_evidence_fresh) {
            reset(); result.gap = true; result.reason = "target_conditions_not_verified"; return result;
        }
        auto batch = parse_surfaceflinger_latency(raw_latency);
        if (!batch) { reset(); result.gap = true; result.reason = "unrecognized_latency_format"; return result; }
        result.refresh_ns=batch->refresh_ns;
        result.invalid_rows=batch->invalid_rows;result.zero_rows=batch->zero_rows;result.pending_max_rows=batch->pending_max_rows;result.duplicate_rows=batch->duplicate_rows;
        if (!previous_ || !target_ || *target_ != target || previous_->presented_ns.empty()) {
            result.context_baseline = true;
            result.reason = "baseline_required";
            // Only one preceding frame is required as interval context. Do not
            // import all pre-session history as measured session performance.
            if (!batch->presented_ns.empty()) result.raw_new_presented_ns.push_back(batch->presented_ns.back());
        } else {
            if (batch->presented_ns.empty() || batch->presented_ns.back() < previous_->presented_ns.back()) {
                reset(); result.gap = true; result.reason = "frame_history_empty_or_regressed"; return result;
            }
            auto delta = match_latency_batches(*previous_, *batch, true);
            result.raw_new_presented_ns = std::move(delta.new_presented_ns);
            result.gap = !delta.continuity_proven;
            result.reason = std::move(delta.reason);
            result.runs = std::move(delta.runs);
            if (delta.continuity_proven) {
                const auto begin = previous_->presented_ns.back(), end = batch->presented_ns.back();
                if (end > begin) result.window = FrameWindow{begin, end, true};
                // Repeated historical rows prove no history overwrite, but do
                // not prove live empty observation. Without fresh device-time
                // coverage evidence, do not synthesize 0 FPS or renew health.
                else result.reason = "no_new_frame_live_window_unproven";
            }
            // A gap with no new context cannot seed the downstream classifier.
            if (result.gap && result.raw_new_presented_ns.empty()) { reset(); return result; }
        }
        previous_ = std::move(batch);
        target_ = target;
        previous_end_ns_ = read_end_host_ns;
        return result;
    }
    void reset() { previous_.reset(); target_.reset(); previous_end_ns_ = 0; }
private:
    std::uint64_t delay_warning_ns_, previous_end_ns_{};
    std::optional<LatencyBatch> previous_;
    std::optional<FrameTarget> target_;
};
} // namespace perfcat::helper
