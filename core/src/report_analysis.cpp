#include "perfcat/report_analysis.hpp"
#include <algorithm>
#include <cmath>

namespace perfcat::report {
void ResourceColumns::resize(size_t n) {
    if (n > 7000000) throw Failure("fact_budget", "资源事实超过预算");
    begin.resize(n);end.resize(n);observed.resize(n);value.resize(n);weight.resize(n);metric.resize(n);flags.resize(n);
}
void* ResourceColumns::column(unsigned index) {
    switch (static_cast<ResourceColumn>(index)) {
    case ResourceColumn::Begin:return begin.data();
    case ResourceColumn::End:return end.data();
    case ResourceColumn::Observed:return observed.data();
    case ResourceColumn::Value:return value.data();
    case ResourceColumn::Weight:return weight.data();
    case ResourceColumn::Metric:return metric.data();
    case ResourceColumn::Flags:return flags.data();
    default:throw Failure("column_id", "不支持的数据列");
    }
}
void ResourceColumns::validate(const json& metadata) const {
    const auto& definitions = metadata.at("metrics");
    if (!definitions.is_array() || definitions.size() > 1024) throw Failure("metric_budget", "指标定义无效或超过预算");
    std::map<uint32_t, uint64_t> previous;
    for (size_t i=0;i<size();++i) {
        if (end[i] <= begin[i] || metric[i] >= definitions.size() || flags[i] > 15 ||
            ((flags[i]&Valid) && (flags[i]&(NotApplicable|Unknown))) ||
            !std::isfinite(value[i]) || !std::isfinite(weight[i]) || weight[i] < 0)
            throw Failure("invalid_fact", "资源事实包含非法范围、状态或数值");
        if (previous.contains(metric[i]) && begin[i] < previous.at(metric[i])) throw Failure("overlapping_fact", "同指标资源事实重叠或乱序");
        previous[metric[i]]=end[i];
    }
}
ResourceTask::ResourceTask(const ResourceColumns& facts, const json& metadata, const json& spec)
    : facts_(facts), metadata_(metadata), selection_(resolve(metadata,spec)) {}
bool ResourceTask::step(size_t budget) {
    budget=std::min<size_t>(budget,8192);
    const auto through=std::min(facts_.size(),cursor_+budget);
    for (;cursor_<through;++cursor_) {
        const auto i=cursor_;
        const auto ns=overlap(selection_.ranges,facts_.begin[i],facts_.end[i]);
        if (!ns) continue;
        auto& m=metrics_[facts_.metric[i]];
        const auto flags=facts_.flags[i];
        if (flags&NotApplicable) {m.excluded+=ns;continue;}
        if (flags&Unknown) {m.unknown+=ns;continue;}
        if (!(flags&Valid)) continue;
        m.effective+=ns;
        const auto value=facts_.value[i];
        const auto weight=facts_.weight[i]*(double(ns)/double(facts_.end[i]-facts_.begin[i]));
        m.weight+=weight;m.sum+=value*weight;
        if (!m.has_value) m.minimum=m.maximum=value;
        m.minimum=std::min(m.minimum,value);m.maximum=std::max(m.maximum,value);m.has_value=true;
        if ((flags&Fresh)&&contains(selection_.ranges,facts_.observed[i])) ++m.count;
    }
    return cursor_==facts_.size();
}
json ResourceTask::finish() const {
    if (cursor_!=facts_.size()) throw Failure("analysis_pending", "统计尚未完成");
    auto result=selection_.result(metadata_);
    result["metrics"]=json::object();
    const auto total=duration(selection_.ranges);
    for (size_t index=0;index<metadata_.at("metrics").size();++index) {
        const auto& definition=metadata_.at("metrics")[index];
        const auto found=metrics_.find(static_cast<uint32_t>(index));
        const auto m=found==metrics_.end()?WeightedMetric{}:found->second;
        const auto applicable=total-m.excluded;
        result["metrics"][definition.at("id").get<std::string>()]={
            {"mean",m.weight>0?json(m.sum/m.weight):json(nullptr)},
            {"min",m.has_value?json(m.minimum):json(nullptr)}, {"max",m.has_value?json(m.maximum):json(nullptr)},
            {"count",m.count},{"aggregation_weight",m.weight},{"effective_time_ns",std::to_string(m.effective)},
            {"applicable_time_ns",std::to_string(applicable)},{"not_applicable_time_ns",std::to_string(m.excluded)},
            {"unknown_time_ns",std::to_string(m.unknown)},{"coverage",applicable?json(100.0*m.effective/applicable):json(nullptr)},
            {"status",!total?"empty_selection":m.weight>0?"available":"unavailable"},
            {"unit",definition.value("unit","")}, {"aggregation",definition.value("aggregation","")}};
    }
    return result;
}
}
