#pragma once
#include "common.hpp"
#include <cmath>
#include <string_view>

namespace perfcat {
// The helper reports every interface. Only recognized uplinks participate in
// totals: adding a tunnel, VLAN, tethering bridge or loopback can count bytes twice.
enum class NetworkLink { other, wifi, mobile, ethernet };
inline NetworkLink network_link(std::string_view name, int category) {
    auto numbered = [name](std::string_view prefix) {
        return name.starts_with(prefix) && name.size() > prefix.size()
            && name.find_first_not_of("0123456789", prefix.size()) == std::string_view::npos;
    };
    if ((category == 0 || category == 1) && numbered("wlan")) return NetworkLink::wifi;
    if ((category == 0 || category == 2) &&
        (numbered("rmnet") || numbered("rmnet_data") || numbered("ccmni"))) return NetworkLink::mobile;
    if (category == 0 && numbered("eth")) return NetworkLink::ethernet;
    return NetworkLink::other;
}

struct NetworkRate {
    const char* id;
    const char* label;
    NetworkLink link;
    bool download;
    bool includes(NetworkLink candidate) const {
        return candidate != NetworkLink::other && (link == NetworkLink::other || link == candidate);
    }
};
inline constexpr NetworkRate network_rates[] = {
    {"system_network.download", "网络下载速度", NetworkLink::other, true},
    {"system_network.upload", "网络上传速度", NetworkLink::other, false},
    {"system_network.wifi_download", "Wi-Fi 接收", NetworkLink::wifi, true},
    {"system_network.wifi_upload", "Wi-Fi 发送", NetworkLink::wifi, false},
    {"system_network.mobile_download", "移动网络接收", NetworkLink::mobile, true},
    {"system_network.mobile_upload", "移动网络发送", NetworkLink::mobile, false},
};
inline const NetworkRate* network_rate(std::string_view id) {
    for (const auto& rate : network_rates) if (id == rate.id) return &rate;
    return nullptr;
}

// Derive each point before downsampling, both for live snapshots and for
// archived samples. Keep the original per-interface observations unchanged.
inline void append_network_rates(json& details) {
    if (!details.is_array()) return;
    struct Sum {
        const json* first = nullptr;
        double value = 0;
        bool complete = true;
    };
    std::array<Sum, std::size(network_rates)> sums{};
    constexpr std::string_view prefix = "system_network.";
    for (const auto& detail : details) {
        if (!detail.contains("id") || !detail["id"].is_string()) continue;
        std::string_view id = detail["id"].get_ref<const std::string&>();
        if (!id.starts_with(prefix) || id.size() <= prefix.size()+3) continue;
        const bool rx = id.ends_with(".rx");
        if (!rx && !id.ends_with(".tx")) continue;
        auto name = id.substr(prefix.size(), id.size()-prefix.size()-3);
        auto link = network_link(name, detail.value("interface_class", 0));
        if (link == NetworkLink::other) continue;
        // Disappeared interfaces get a gap marker carrying the old counters.
        // Such markers cannot invalidate a new link after a handover.
        if (detail.value("reason", "") == "当前批次未取得此分项") continue;
        for (size_t i = 0; i < sums.size(); ++i) {
            const auto& rate = network_rates[i];
            if (rate.download != rx || !rate.includes(link)) continue;
            auto& sum = sums[i];
            if (!sum.first) sum.first = &detail;
            for (const char* key : {"interval_start_host_ns", "interval_end_host_ns",
                                    "aggregation_start_host_ns", "aggregation_end_host_ns"}) {
                if (sum.first->contains(key) != detail.contains(key) ||
                    (detail.contains(key) && detail[key] != sum.first->at(key))) sum.complete = false;
            }
            if (!detail.contains("value") || !detail["value"].is_number() ||
                detail.value("health", "valid") != "valid" || detail.value("unit", "B/s") != "B/s" ||
                detail["value"].get<double>() < 0) sum.complete = false;
            else sum.value += detail["value"].get<double>();
        }
    }
    json derived = json::array();
    for (size_t i = 0; i < sums.size(); ++i) {
        const auto& rate = network_rates[i];
        const auto& sum = sums[i];
        bool valid = sum.first && sum.complete && std::isfinite(sum.value);
        json point = {{"id",rate.id},{"label",rate.label},{"unit","B/s"},
                      {"value",valid ? json(sum.value) : json(nullptr)},
                      {"health",valid ? "valid" : "unknown"}};
        if (sum.first) for (const char* key : {"interval_start_host_ns","interval_end_host_ns",
             "aggregation_start_host_ns","aggregation_end_host_ns","observation_host_lower_ns",
             "observation_host_upper_ns","range_estimation","fresh_observation"})
            if (sum.first->contains(key)) point[key] = sum.first->at(key);
        derived.push_back(std::move(point));
    }
    for (auto& point : derived) details.push_back(std::move(point));
}
inline json snapshot_metrics(json metrics) {
    auto network = metrics.find("system_network");
    if (network != metrics.end() && network->contains("details")) append_network_rates((*network)["details"]);
    return metrics;
}
}
