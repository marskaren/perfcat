#pragma once
#include "perfcat/common.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace perfcat::capture_policy {
// Use the same record snapshot for validation and analysis. A selection past
// the tail can be shortened, but it must overlap the recording.
using Interval = std::optional<std::pair<double, double>>;
inline Interval record_interval(const json& payload, const char* key, const json& record) {
    if (!payload.contains(key) || payload.at(key).is_null()) return std::nullopt;
    const auto& value = payload.at(key);
    if (!value.contains("from_ms") || !value.at("from_ms").is_number() ||
        !value.contains("to_ms") || !value.at("to_ms").is_number())
        throw Error("invalid_range", "分析区间需要数值起点和终点");
    const double from = value.at("from_ms"), to = value.at("to_ms");
    if (!std::isfinite(from) || !std::isfinite(to) || from < 0 || to <= from || to > 28800000)
        throw Error("invalid_range", "分析区间必须是0到8小时内的有限正区间");
    const auto start = number(record, "actual_start_host_ns"), end = number(record, "end_host_ns");
    const double duration = end > start ? (end - start) / 1e6 : 0;
    if (from >= duration) throw Error("invalid_range", "选区起点已超出记录范围");
    return {{from, std::min(to, duration)}};
}

inline json report_interval(const json& payload, const char* key, const json& record) {
    const auto range = record_interval(payload, key, record);
    if (!range) return nullptr;
    return {{"from_ms", range->first}, {"to_ms", range->second}};
}

// The IPC envelope guards command ordering. These fields also bind the user's
// confirmed choice, even when a newer snapshot reached the UI before submit.
inline void require_target(const json& expected, const json& actual) {
    for (const char* field : {"serial", "package", "pid", "process_start_ticks", "boot_id"}) {
        if (!expected.contains(field) || !actual.contains(field) ||
            expected.at(field).is_null() || expected.at(field) != actual.at(field))
            throw Error("target_changed", "设备、应用或进程已变化，请重新核实目标");
    }
}

inline void require_revisions(const json& payload, const json& a, const json& b) {
    auto check = [&](const char* side, const json& record) {
        if (!payload.contains(side)) return;
        const auto& expected = payload.at(side);
        for (const char* key : {"id", "sealed_data_revision", "analysis_revision", "metadata_revision"}) {
            if (expected.contains(key) && expected.at(key) != record.value(key, json(nullptr)))
                throw Error("comparison_changed", "比较记录已更新，请刷新后重新比较");
        }
    };
    check("expected_a", a);
    check("expected_b", b);
}
}
