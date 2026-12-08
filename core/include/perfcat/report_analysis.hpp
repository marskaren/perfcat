#pragma once
#include "report_selection.hpp"
#include <map>

namespace perfcat::report {
// Column indices and binary widths form a versioned ABI. Integer columns are
// transferred as bytes and never round-trip through JavaScript Number.
enum class ResourceColumn : unsigned { Begin, End, Observed, Value, Weight, Metric, Flags, Count };
enum ResourceFlag : uint32_t { Valid = 1, Fresh = 2, NotApplicable = 4, Unknown = 8 };
struct ResourceColumns {
    std::vector<uint64_t> begin, end, observed;
    std::vector<double> value, weight;
    std::vector<uint32_t> metric, flags;
    void resize(size_t count);
    void* column(unsigned index);
    size_t size() const { return begin.size(); }
    void validate(const json& metadata) const;
};
struct WeightedMetric {
    double sum{}, weight{}, minimum{}, maximum{};
    uint64_t effective{}, excluded{}, unknown{}, count{};
    bool has_value{};
};
class ResourceTask {
    const ResourceColumns& facts_;
    const json& metadata_;
    Selection selection_;
    size_t cursor_{};
    std::map<uint32_t, WeightedMetric> metrics_;
public:
    ResourceTask(const ResourceColumns& facts, const json& metadata, const json& spec);
    bool step(size_t budget = 4096);
    json finish() const;
};
}
