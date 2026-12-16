#include "perfcat/adb.hpp"
#include "perfcat/wireless.hpp"
#include <algorithm>
#include <set>
#include <thread>

namespace perfcat {
namespace {
// Filter on the device. dumpsys adb also contains authorization records.
constexpr auto wifi_query = R"sh('echo "interface=$(getprop wifi.interface)"
ip -o -4 addr show scope global
echo "setting=$(settings get global adb_wifi_enabled)"
echo "property=$(getprop service.adb.tls.port)"
dumpsys adb | sed -n "/adb_wifi={/,/}/p" | grep -E "^[[:space:]]*(enabled|tls_port)="
exit 0')sh";

bool eligible_usb(const json& device) {
    return device.at("state") == "device" && device.at("transport") == "usb" &&
           !device.at("serial").get_ref<const std::string&>().starts_with("emulator-");
}

std::string read_usb_endpoint(const Adb& adb, const std::string& usb) {
    std::string output;
    try {
        output = adb.shell(usb, {"sh", "-c", wifi_query}, 2500);
    } catch (const Error&) {
        adb.check();
        throw Error("wifi_read_failed", "无法通过 USB 读取地址，请检查授权或手动填写无线调试地址");
    }
    return usb_wifi_endpoint(output);
}

// Keep IPv4 addresses of the station interface only. Never infer an endpoint
// from the default route, cellular, hotspot or VPN interfaces.
bool usable_ipv4(const std::string& value) {
    std::istringstream input(value);
    std::string part;
    for (int i = 0; i < 4; ++i) {
        if (!std::getline(input, part, '.') || part.empty() || part.size() > 3 ||
            (part.size() > 1 && part.front() == '0') ||
            part.find_first_not_of("0123456789") != std::string::npos) return false;
        const int n = std::stoi(part);
        if (n > 255 || (i == 0 && (n == 0 || n == 127 || n >= 224))) return false;
    }
    return input.eof();
}

bool is_wifi_online(const json& device) {
    return device.at("transport") == "wifi" && device.at("state") == "device";
}

json connected(const std::string& serial, const json& id, const json& expected, bool reused) {
    if (!expected.is_null() && !same_device(id, expected))
        throw Error("wifi_identity_mismatch", "无线设备与所选 USB 设备身份不一致，未切换。请检查设备和端口");
    return {{"connected", true}, {"serial", serial}, {"identity", id}, {"reused", reused},
            {"message", reused ? "已选用现有 Wi-Fi 连接" : "Wi-Fi 已连接"}};
}

// An ADB mDNS transport can be named <instance>._adb-tls-connect._tcp.
// It is selectable by serial even when no IP address was advertised.
std::string online_endpoint(const std::string& serial, const json& mdns) {
    if (serial.find(':') != std::string::npos) {
        try { return wireless_endpoint(serial); } catch (const Error&) {}
    }
    for (const auto& entry : mdns) {
        if (!entry.at("pairing").get<bool>() &&
            entry.value("name", "") + "." + entry.value("service", "") == serial)
            return entry.at("endpoint");
    }
    return {};
}
} // namespace

std::string usb_wifi_endpoint(const std::string& output) {
    std::istringstream lines(output);
    std::string line, iface, setting, enabled, port, property;
    std::vector<std::pair<std::string, std::string>> addresses;
    while (std::getline(lines, line)) {
        std::istringstream fields(line);
        std::string first, name, family, address;
        fields >> first;
        if (first.starts_with("interface=")) iface = first.substr(10);
        else if (first.starts_with("setting=")) setting = first.substr(8);
        else if (first.starts_with("enabled=")) enabled = first.substr(8);
        else if (first.starts_with("tls_port=")) port = first.substr(9);
        else if (first.starts_with("property=")) property = first.substr(9);
        else if (fields >> name >> family >> address && family == "inet") {
            address = address.substr(0, address.find('/'));
            if (usable_ipv4(address)) addresses.emplace_back(name, address);
        }
    }
    if (enabled == "false" || setting == "0")
        throw Error("wifi_disabled", "请在手机开发者选项中开启无线调试，再点击切换");
    if (port.empty()) port = property;
    if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos ||
        std::stoi(port) == 0 || std::stoi(port) > 65535)
        throw Error("wifi_port_missing", "未读到无线调试连接端口，请确认无线调试已开启，或手动输入主页面的地址和端口");
    std::set<std::string> ips;
    for (const auto& [name, ip] : addresses) {
        if (iface.empty() ? std::regex_match(name, std::regex("wlan[0-9]+")) : name == iface)
            ips.insert(ip);
    }
    if (ips.size() != 1)
        throw Error("wifi_address_missing", "未能确定唯一的 Wi-Fi 地址，请检查手机 Wi-Fi 或手动填写无线调试地址");
    return wireless_endpoint(*ips.begin() + ":" + port);
}

json discover_wireless_devices(const Adb& adb) {
    json mdns = json::array(), devices = json::array();
    std::string status = "unavailable";
    try {
        mdns = wireless_services(adb.command({"mdns", "services"}, 2000)).at("services");
        if (!mdns.empty()) status = "available";
        else {
            // Some versions return exit code 0 even when the daemon is missing.
            status = "unknown";
            const auto check = adb.command({"mdns", "check"}, 1200);
            if (check.find("ERROR") != std::string::npos || check.find("unavailable") != std::string::npos)
                status = "unavailable";
            else if (check.find("daemon version") != std::string::npos) status = "empty";
        }
    } catch (const Error&) { adb.check(); }
    try { devices = adb.logical_devices().at("devices"); }
    catch (const Error&) {
        adb.check();
        if (mdns.empty()) throw Error("wireless_failed", "无法读取 ADB 设备，请检查连接或手动输入地址");
    }

    json services = json::array();
    std::set<std::pair<std::string, bool>> seen;
    auto add = [&](json entry) {
        const auto key = entry.value("endpoint", "").empty() ? entry.value("serial", "") : entry.value("endpoint", "");
        if (services.size() < 64 && seen.emplace(key, entry.value("pairing", false)).second)
            services.push_back(std::move(entry));
    };
    // logical_devices groups transports only after comparing hardware and boot.
    // Put existing connections first, even if the mDNS list is already full.
    for (const auto& group : devices) {
        for (const auto& d : group.at("transports")) {
            if (!is_wifi_online(d)) continue;
            const auto serial = d.at("serial").get<std::string>();
            add({{"source","connected"}, {"name",d.at("model")}, {"serial",serial},
                 {"endpoint",online_endpoint(serial, mdns)}, {"pairing",false}});
            break;
        }
    }
    const auto until = host_now_ns() + 4000000000ULL;
    for (const auto& group : devices) {
        if (host_now_ns() >= until) break;
        const auto& transports = group.at("transports");
        if (std::any_of(transports.begin(), transports.end(), is_wifi_online)) continue;
        const auto usb = std::find_if(transports.begin(), transports.end(), eligible_usb);
        if (usb == transports.end()) continue;
        try {
            const auto endpoint = read_usb_endpoint(adb, usb->at("serial"));
            add({{"source","usb"}, {"name",usb->at("model")}, {"usb_serial",usb->at("serial")},
                 {"endpoint",endpoint}, {"pairing",false}});
        } catch (const Error&) { adb.check(); } // Manual entry remains available.
    }
    for (auto& entry : mdns) {
        entry["source"] = "mdns";
        add(std::move(entry));
    }
    return {{"services",std::move(services)}, {"manual_available",true}, {"mdns_status",status}};
}

json connect_wireless_device(const Adb& adb, const json& payload) {
    if (payload.count("usb_serial") + payload.count("connected_serial") + payload.count("endpoint") != 1)
        throw Error("invalid_endpoint", "请选择一种 Wi-Fi 连接方式");
    const auto devices = adb.devices().at("devices");
    std::string endpoint;
    json expected;
    if (payload.contains("usb_serial")) {
        const auto usb = payload.at("usb_serial").get<std::string>();
        Adb::validate_token(usb);
        if (std::none_of(devices.begin(), devices.end(), [&](const json& d) {
                return eligible_usb(d) && d.at("serial") == usb;
            })) throw Error("usb_required", "请连接并选择已授权的 USB 设备");
        expected = adb.identity(usb);
        if (expected.value("hardware_serial","").empty() || expected.at("hardware_serial") == "unknown")
            throw Error("device_identity", "无法确认 USB 设备的硬件序列号，请手动连接");
        for (const auto& d : devices) {
            if (!is_wifi_online(d)) continue;
            try {
                const auto id = adb.identity(d.at("serial"));
                if (same_device(expected, id)) return connected(d.at("serial"), id, expected, true);
            } catch (const Error&) { adb.check(); }
        }
        // Never trust an endpoint cached by the UI. Android can rotate the TLS
        // port without changing the IP, including between discovery and click.
        endpoint = read_usb_endpoint(adb, usb);
    } else if (payload.contains("connected_serial")) {
        const auto serial = payload.at("connected_serial").get<std::string>();
        if (std::none_of(devices.begin(), devices.end(), [&](const json& d) {
                return is_wifi_online(d) && d.at("serial") == serial;
            })) throw Error("wifi_offline", "该 Wi-Fi 连接已离线，请重新发现设备");
        return connected(serial, adb.identity(serial), nullptr, true);
    } else {
        endpoint = wireless_endpoint(payload.at("endpoint").get<std::string>());
    }
    for (const auto& d : devices) {
        if (is_wifi_online(d) && d.at("serial") == endpoint)
            return connected(endpoint, adb.identity(endpoint), expected, true);
    }
    const auto failure = [&]() {
        return Error("connect_failed", expected.is_null() ?
            "无法连接，请检查网络、配对状态及无线调试主页面的连接端口" :
            "未能切换到 Wi-Fi，请检查网络。首次使用请先选择 Android 11+ 配对码完成配对，再重试切换");
    };
    try {
        adb.command({"connect", endpoint}, 8000);
    } catch (const Error&) { adb.check(); throw failure(); }
    // A successful adb subprocess exit alone does not confirm a usable transport.
    const auto until = host_now_ns() + 2000000000ULL;
    do {
        const auto refreshed = adb.devices();
        for (const auto& d : refreshed.at("devices")) {
            if (is_wifi_online(d) && d.at("serial") == endpoint)
                return connected(endpoint, adb.identity(endpoint), expected, false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        adb.check();
    } while (host_now_ns() < until);
    throw failure();
}
} // namespace perfcat
