#include "perfcat/report_selection.hpp"
#include <algorithm>
#include <limits>
#include <set>

namespace perfcat::report {
uint64_t integer(const json& value) {
    if (!value.is_string()) throw Failure("integer_encoding", "纳秒时间必须使用十进制字符串");
    const auto& text = value.get_ref<const std::string&>();
    if (text.empty() || text.size() > 20 || (text.size() > 1 && text[0] == '0'))
        throw Failure("integer_encoding", "无效整数编码");
    uint64_t n = 0;
    for (char c : text) {
        if (c < '0' || c > '9' || n > (UINT64_MAX - (c - '0')) / 10)
            throw Failure("integer_encoding", "整数越界或含非数字字符");
        n = n * 10 + (c - '0');
    }
    return n;
}
Ranges normalize(Ranges ranges) {
    for (const auto r : ranges) if (r.end < r.begin) throw Failure("invalid_range", "区间结束早于开始");
    std::sort(ranges.begin(), ranges.end(), [](auto a, auto b) { return a.begin < b.begin || (a.begin == b.begin && a.end < b.end); });
    Ranges out;
    for (const auto r : ranges) {
        if (r.end == r.begin) continue;
        if (!out.empty() && r.begin <= out.back().end) out.back().end = std::max(out.back().end, r.end);
        else out.push_back(r);
    }
    return out;
}
Ranges intersection(const Ranges& a, const Ranges& b) {
    Ranges out;
    if(a.empty()||b.empty())return out;
    size_t i=std::lower_bound(a.begin(),a.end(),b.front().begin,[](auto r,auto t){return r.end<=t;})-a.begin();
    size_t j=std::lower_bound(b.begin(),b.end(),a.front().begin,[](auto r,auto t){return r.end<=t;})-b.begin();
    while (i < a.size() && j < b.size()) {
        auto lo = std::max(a[i].begin, b[j].begin), hi = std::min(a[i].end, b[j].end);
        if (hi > lo) out.push_back({lo, hi});
        if (a[i].end < b[j].end) ++i; else ++j;
    }
    return out;
}
Ranges subtract(const Ranges& a, const Ranges& b) {
    Ranges out;
    size_t j = 0;
    for (auto r : a) {
        auto cursor = r.begin;
        while (j < b.size() && b[j].end <= cursor) ++j;
        for (size_t k = j; k < b.size() && b[k].begin < r.end; ++k) {
            if (b[k].begin > cursor) out.push_back({cursor, b[k].begin});
            cursor = std::max(cursor, b[k].end);
        }
        if (cursor < r.end) out.push_back({cursor, r.end});
    }
    return out;
}
uint64_t duration(const Ranges& ranges) {
    uint64_t sum = 0;
    for (auto r : ranges) {
        if (r.end < r.begin || UINT64_MAX - sum < r.end - r.begin) throw Failure("invalid_range", "区间总时长溢出");
        sum += r.end - r.begin;
    }
    return sum;
}
uint64_t overlap(const Ranges& ranges, uint64_t begin, uint64_t end) {
    if (end <= begin) return 0;
    auto it = std::lower_bound(ranges.begin(), ranges.end(), begin, [](auto r, auto t) { return r.end <= t; });
    uint64_t sum = 0;
    for (; it != ranges.end() && it->begin < end; ++it) sum += std::min(end, it->end) - std::max(begin, it->begin);
    return sum;
}
bool contains(const Ranges& ranges, uint64_t point) {
    auto it = std::upper_bound(ranges.begin(), ranges.end(), point, [](auto t, auto r) { return t < r.begin; });
    return it != ranges.begin() && point < std::prev(it)->end;
}
bool encloses(const Ranges& ranges, uint64_t begin, uint64_t end) {
    if (end < begin) return false;
    auto it = std::upper_bound(ranges.begin(), ranges.end(), begin, [](auto t, auto r) { return t < r.begin; });
    return it != ranges.begin() && end <= std::prev(it)->end;
}
json encode(const Ranges& ranges) {
    auto out = json::array();
    for (auto r : ranges) out.push_back(json::array({std::to_string(r.begin), std::to_string(r.end)}));
    return out;
}
Ranges decode_ranges(const json& value) {
    if (!value.is_array() || value.size() > 4096) throw Failure("range_budget", "区间列表无效或超过上限");
    Ranges out;
    for (const auto& r : value) {
        if (!r.is_array() || r.size() != 2) throw Failure("invalid_range", "区间需要两个端点");
        out.push_back({integer(r[0]), integer(r[1])});
    }
    return normalize(std::move(out));
}
Selection resolve(const json& meta, const json& spec) {
    if (!spec.is_object() || spec.value("selection_version", 0) != 1) throw Failure("selection_version", "不支持的选择版本");
    for (const auto& key : {"interval", "ranges", "from_ns", "to_ns"})
        if (spec.contains(key)) throw Failure("selection_bounds", "Label 选择不能同时指定时间区间");
    if (spec.at("record_ref") != meta.at("record_ref")) throw Failure("record_revision", "记录身份或修订不一致");
    auto available = decode_ranges(meta.at("available_ranges"));
    auto record = decode_ranges(json::array({meta.at("record_range")}));
    if (available != intersection(available, record)) throw Failure("available_range", "可用范围超出原记录");
    const auto mode = spec.value("mode", "");
    const auto ids = spec.value("label_ids", json::array());
    if (!ids.is_array() || ids.size() > 4096) throw Failure("label_budget", "Label 列表无效或超过上限");
    if (mode == "all" && (!ids.empty() || spec.value("include_unlabeled", false))) throw Failure("selection_mode", "全程不能同时传 Label 或未标记选择");
    if (mode != "all" && mode != "labels") throw Failure("selection_mode", "未知选择模式");
    std::set<std::string> selected;
    for (const auto& id : ids) {
        if (!id.is_string()) throw Failure("label_id", "Label ID 必须是字符串");
        selected.insert(id.get<std::string>());
    }
    Selection out;
    Ranges tagged;
    std::set<std::string> known;
    for (const auto& source_label : meta.at("labels")) {
        const auto& label=source_label;
        const auto id = label.at("id").get<std::string>();
        if (!known.insert(id).second) throw Failure("duplicate_label", "源数据包含重复 Label ID");
        auto original = decode_ranges(json::array({label.at("range")}));
        auto clipped = intersection(original, available);
        tagged.insert(tagged.end(), clipped.begin(), clipped.end());
        if (mode == "all" || selected.contains(id)) {
            auto selected_label=label;
            selected_label["available_ranges"] = encode(clipped);
            selected_label["clipped"] = clipped != original;
            out.labels.push_back(std::move(selected_label));
            out.ranges.insert(out.ranges.end(), clipped.begin(), clipped.end());
        }
    }
    for (const auto& id : selected) if (!known.contains(id)) throw Failure("unknown_label", "不存在的 Label ID: " + id);
    if (mode == "all") out.ranges = available;
    else if (spec.value("include_unlabeled", false)) {
        auto unlabeled = subtract(available, normalize(std::move(tagged)));
        out.ranges.insert(out.ranges.end(), unlabeled.begin(), unlabeled.end());
    }
    out.ranges = normalize(std::move(out.ranges));
    auto identity = json{{"record_ref", meta.at("record_ref")}, {"algorithm", analysis_version}, {"ranges", encode(out.ranges)}};
    out.identity = sha256(identity.dump());
    return out;
}
json Selection::result(const json& metadata) const {
    return {{"selection_hash", identity}, {"ranges", encode(ranges)}, {"labels", labels},
            {"duration_ns", std::to_string(duration(ranges))}, {"available_ranges", metadata.at("available_ranges")},
            {"record_ref", metadata.at("record_ref")}, {"analysis_version", analysis_version}};
}
}
