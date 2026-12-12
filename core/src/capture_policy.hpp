#pragma once
#include "perfcat/common.hpp"

namespace perfcat::capture_policy {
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
