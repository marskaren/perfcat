#pragma once
#include "perfcat/helper.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace perfcat::helper {
struct LayerEvidence {
    std::string layer_name;
    std::uint64_t layer_id{};
    bool owner_verified{}, visible{};
    std::string reason;
    std::string adapter, owner_evidence;
    bool absence_verified{};
};
namespace surface_layers {
inline std::string trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    return std::string(value);
}
inline std::vector<std::string> lines(std::string_view value) {
    std::vector<std::string> result;
    while (!value.empty()) {
        auto end = value.find('\n');
        auto line = value.substr(0, end);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        result.emplace_back(line);
        if (end == std::string_view::npos) break;
        value.remove_prefix(end + 1);
    }
    return result;
}
// dumpsys can return success after an internal failure or a partial timeout.
// These diagnostics are transport evidence, never layer identities.
inline bool dump_failed(std::string_view value) {
    static const std::regex diagnostic(R"(^(?:\*{3}\s*)?(?:DUMP TIMEOUT\b|DUMP FAILED\b|Permission Denial:|Permission denied\b|Can't find service:|Error dumping service|Exception occurred while dumping|FAILED_TRANSACTION\b|DEAD_OBJECT\b|Service .+ does not exist))", std::regex::icase);
    for (const auto& raw : lines(value)) if (std::regex_search(trim(raw), diagnostic)) return true;
    return false;
}
inline bool hex(std::string_view value) {
    return !value.empty() && value.size() <= 16 && std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}
inline std::string strip_instance(std::string value) {
    auto space = value.find(' ');
    if (space != std::string::npos && hex(std::string_view(value).substr(0, space))) value.erase(0, space + 1);
    return value;
}
struct Name {
    std::string raw;
    std::uint64_t id{};
    bool has_id{};
    std::optional<std::uint64_t> parent_id;
};
// Names are opaque query keys, not an ownership or buffer-type grammar. Only
// decode the known list envelope; never normalize the enclosed SF query key.
inline std::optional<Name> list_name(std::string raw) {
    Name result;
    if (raw.starts_with("RequestedLayerState{")) {
        if (!raw.ends_with('}')) return {};
        raw = raw.substr(20, raw.size() - 21);
        static const std::regex envelope(R"(^(.*?#[0-9]+)(?: ([A-Za-z][A-Za-z0-9_]*=[^\r\n]*))?$)");
        std::smatch match;
        if (!std::regex_match(raw, match, envelope)) return {};
        std::istringstream attributes(match[2].str()); std::string attribute;
        bool parent_seen = false, parent_valid = true;
        while (attributes >> attribute) if (attribute.starts_with("parentId=")) {
            std::uint64_t parent{};
            if (parent_seen || !parse_u64(std::string_view(attribute).substr(9), parent)) parent_valid = false;
            else result.parent_id = parent;
            parent_seen = true;
        }
        if (!parent_valid) result.parent_id.reset();
        raw = match[1];
    }
    if (trim(raw).empty() || raw.size() > 4096 || std::any_of(raw.begin(), raw.end(), [](unsigned char c) { return c < 32 || c == 127; })) return {};
    result.raw = raw;
    auto hash = raw.rfind('#');
    if (hash != std::string::npos) result.has_id = parse_u64(std::string_view(raw).substr(hash + 1), result.id);
    return result;
}
inline bool package_hint(std::string_view raw, std::string_view package) {
    if (package.empty()) return false;
    auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '.'; };
    for (auto at = raw.find(package); at != std::string_view::npos; at = raw.find(package, at + 1)) {
        auto end = at + package.size();
        if ((at == 0 || !word(raw[at - 1])) && (end == raw.size() || !word(raw[end]))) return true;
    }
    return false;
}
struct Layer {
    std::string name, parent, format;
    std::uint64_t id{};
    std::optional<std::uint64_t> pid, uid;
    bool visible{}, hidden{}, buffer_known{}, buffer{}, conflict{};
};
inline void owner(std::optional<std::uint64_t>& field, std::uint64_t value, bool& conflict) {
    if (field && *field != value) conflict = true;
    field = value;
}
struct Metadata {
    std::map<std::string, Layer> blocks;
    std::map<std::uint64_t, Layer> flat;
};
inline Metadata metadata(std::string_view dump) {
    Metadata result;
    static const std::regex block_header(R"(^\+ ([A-Za-z][A-Za-z0-9_]*Layer|Layer) \((.*)\)(?: (.*))?$)");
    static const std::regex flat_header(R"(^Layer \[([0-9]+)\] (.+)$)");
    static const std::regex tree_id(R"(#([0-9]+)(?: |$))");
    static const std::regex pid(R"((?:^|[ ,{])(?:pid=|ownerPID:)([0-9]+)(?:[ ,}]|$))");
    static const std::regex uid(R"((?:^|[ ,{])(?:uid=|ownerUID:)([0-9]+)(?:[ ,}]|$))");
    static const std::regex buffer(R"(activeBuffer=\[\s*([0-9]+)x\s*([0-9]+):)");
    static const std::regex rect(R"(^\[\s*(-?[0-9]+),\s*(-?[0-9]+),\s*(-?[0-9]+),\s*(-?[0-9]+)\]$)");
    static const std::regex region_header(R"(^Region VisibleRegion \(this=[^ ]+ count=([0-9]+)\)$)");
    Layer* current = nullptr;
    bool region = false;
    std::uint64_t expected_rects = 0, seen_rects = 0;
    bool positive_rect = false;
    for (const auto& raw : lines(dump)) {
        auto line = trim(raw); std::smatch match, field;
        if (std::regex_match(line, match, block_header)) {
            auto key = match[2].str(); auto [it, inserted] = result.blocks.try_emplace(key);
            current = &it->second; current->conflict |= !inserted;
            current->name = key; current->format = "sf_layer_block_v1";
            auto hash = key.rfind('#');
            if (hash != std::string::npos) parse_u64(std::string_view(key).substr(hash + 1), current->id);
            const auto attributes = match[3].str();
            if (std::regex_search(attributes, field, pid)) owner(current->pid, std::stoull(field[1]), current->conflict);
            if (std::regex_search(attributes, field, uid)) owner(current->uid, std::stoull(field[1]), current->conflict);
            auto type = match[1].str();
            if (type == "BufferQueueLayer" || type == "BufferStateLayer") { current->buffer_known = true; current->buffer = true; }
            else if (type == "ContainerLayer" || type == "EffectLayer") current->buffer_known = true;
            region = false;
            continue;
        }
        if (std::regex_match(line, match, flat_header)) {
            auto id = std::stoull(match[1]); auto& entry = result.flat[id];
            if (!entry.name.empty() && entry.name != match[2]) entry.conflict = true;
            entry.id = id; entry.name = match[2]; entry.format = "sf_flat_tree_v1";
            current = &entry; region = false;
            continue;
        }
        if (line.starts_with("+ ")) { current = nullptr; region = false; continue; }
        // Hierarchy names may be shortened by SF. Only the numeric layer ID
        // binds this owner record; the full identity comes from the flat list.
        if (line.find("alpha=") != std::string::npos && std::regex_search(line, match, tree_id)) {
            auto& entry = result.flat[std::stoull(match[1])];
            if (std::regex_search(line, field, pid)) owner(entry.pid, std::stoull(field[1]), entry.conflict);
            if (std::regex_search(line, field, uid)) owner(entry.uid, std::stoull(field[1]), entry.conflict);
            current = nullptr; region = false;
            continue;
        }
        if (!current) continue;
        if (current->format == "sf_flat_tree_v1") {
            if (line.starts_with("visible reason=")) {
                current->visible = true;
                current->buffer_known = true; current->buffer = line.find("buffer=") != std::string::npos;
            } else if (line.starts_with("invisible reason=")) current->hidden = true;
            // Never let a subsequent unrelated section supply flat visibility.
            else if (!raw.empty() && raw.front() != ' ' && raw.front() != '\t') current = nullptr;
            continue;
        }
        if (!raw.empty() && !std::isspace(static_cast<unsigned char>(raw.front()))) { current = nullptr; region = false; continue; }
        if (line.starts_with("parent=")) current->parent = trim(std::string_view(line).substr(7));
        if (std::regex_search(line, field, pid)) owner(current->pid, std::stoull(field[1]), current->conflict);
        if (std::regex_search(line, field, uid)) owner(current->uid, std::stoull(field[1]), current->conflict);
        if (std::regex_search(line, match, buffer)) {
            current->buffer_known = true; current->buffer = std::stoull(match[1]) > 0 && std::stoull(match[2]) > 0;
        }
        if (std::regex_match(line, match, region_header)) {
            region = true; expected_rects = std::stoull(match[1]); seen_rects = 0; positive_rect = false; current->visible = false; continue;
        }
        if (region && std::regex_match(line, match, rect)) {
            ++seen_rects;
            positive_rect |= std::stoll(match[3]) > std::stoll(match[1]) && std::stoll(match[4]) > std::stoll(match[2]);
            if (seen_rects == expected_rects) current->visible = positive_rect;
            if (seen_rects > expected_rects) { current->visible = false; current->conflict = true; }
        } else region = false;
    }
    return result;
}
struct Window {
    std::string token, component;
    std::optional<std::uint64_t> pid, uid;
    bool surface{}, ready{}, conflict{};
};
inline std::vector<Window> windows(std::string_view dump) {
    std::vector<Window> result; Window* current = nullptr;
    // Vendor annotations after the closing identity brace do not belong to the
    // window identity. Parse fields only inside this header's indented block.
    static const std::regex header(R"(^Window #[0-9]+ Window\{([^\s{}]+) u[0-9]+ ([^{}]+)\})");
    static const std::regex pid(R"(mSession=Session\{[^\s{}]+\s+([0-9]+):)");
    static const std::regex uid(R"(mOwnerUid=([0-9]+)\b)");
    static const std::regex surface(R"(\bmHasSurface=(true|false)\b)");
    static const std::regex ready(R"(\bisReadyForDisplay\(\)=(true|false)\b)");
    std::size_t indentation = 0;
    for (const auto& raw : lines(dump)) {
        auto line = trim(raw); std::smatch match;
        const auto indent = raw.find_first_not_of(" \t");
        if (std::regex_search(line, match, header)) {
            result.push_back({}); current = &result.back(); current->token = match[1]; current->component = match[2]; indentation = indent; continue;
        }
        if (line.starts_with("Window #") || (!line.empty() && indent <= indentation)) { current = nullptr; continue; }
        if (!current) continue;
        if (std::regex_search(line, match, pid)) owner(current->pid, std::stoull(match[1]), current->conflict);
        if (std::regex_search(line, match, uid)) owner(current->uid, std::stoull(match[1]), current->conflict);
        if (std::regex_search(line, match, surface)) { current->surface = match[1] == "true"; if (!current->surface) current->conflict = true; }
        if (std::regex_search(line, match, ready)) { current->ready = match[1] == "true"; if (!current->ready) current->conflict = true; }
    }
    return result;
}
inline std::string component(std::string value) {
    auto slash = value.find('/');
    if (slash != std::string::npos && slash + 1 < value.size() && value[slash + 1] == '.') value.insert(slash + 1, value.substr(0, slash));
    return value;
}
// A name match alone never proves ownership. Walk actual SF parent links until
// reaching the exact WM window; verify its session PID, full UID and readiness.
inline bool window_owner(const Layer& layer, const Metadata& data, const std::vector<Window>& wm,
                         std::uint32_t pid, std::uint32_t uid,
                         const std::map<std::uint64_t, const Name*>& names) {
    std::set<std::string> visited; std::string parent = layer.name;
    const bool flat = layer.format == "sf_flat_tree_v1";
    for (int depth = 0; depth < 32 && !parent.empty(); ++depth) {
        if (!visited.insert(parent).second) return false;
        auto hash = parent.rfind('#'); std::uint64_t id{};
        auto base = parent;
        if (hash != std::string::npos && parse_u64(std::string_view(parent).substr(hash + 1), id)) base.resize(hash);
        const Layer* observed = nullptr;
        const Name* named = nullptr;
        if (flat) {
            auto it = names.find(id);
            if (it == names.end() || !it->second || it->second->raw != parent) return false;
            named = it->second;
            if (auto record = data.flat.find(id); record != data.flat.end()) {
                observed = &record->second;
                if (!observed->name.empty() && observed->name != parent) return false;
            }
        } else if (auto it = data.blocks.find(parent); it != data.blocks.end()) observed = &it->second;
        if (observed && observed->conflict) return false;
        auto title = strip_instance(base);
        int matches = 0;
        for (const auto& window : wm) {
            if (component(window.component) != component(title)) continue;
            // Flat lists expose the exact WM-token ancestor. Do not stop at a
            // same-title child surface before reaching that window instance.
            if (flat && base == title) continue;
            if (base != title && base != window.token + " " + title) continue;
            if (window.conflict || window.pid != pid || window.uid != uid || !window.surface || !window.ready) return false;
            ++matches;
        }
        // WM may create its container as the system process. At that exact
        // endpoint the Session identifies the app, not the container creator.
        if (matches) return matches == 1;
        // Content and intermediate app surfaces must not introduce a different
        // owner. The endpoint rule does not override a conflicting candidate.
        if (observed && ((observed->pid && observed->pid != pid) || (observed->uid && observed->uid != uid))) return false;
        if (flat) {
            if (!named->parent_id) return false;
            auto next = names.find(*named->parent_id);
            if (next == names.end() || !next->second) return false;
            parent = next->second->raw;
        } else {
            if (!observed) return false;
            parent = observed->parent;
        }
    }
    return false;
}
} // namespace surface_layers

inline std::vector<std::string> surfaceview_candidates(std::string_view list, std::string_view package) {
    std::set<std::string> found;
    for (const auto& line : surface_layers::lines(list)) if (auto name = surface_layers::list_name(line))
        if (surface_layers::package_hint(name->raw, package)) found.insert(name->raw);
    return {found.begin(), found.end()};
}
struct LayerInspection {
    std::vector<LayerEvidence> candidates;
    bool list_verified{}, absence_verified{};
};
inline LayerInspection inspect_layers(std::string_view list, std::string_view dump,
        std::string_view package, std::uint32_t pid, std::uint32_t uid, std::string_view raw_windows = {}, std::string_view selected = {}, std::optional<std::uint64_t> selected_id = {}, bool require_instance_id = false) {
    using namespace surface_layers;
    const auto data = metadata(dump);
    const auto wm = windows(raw_windows);
    std::map<std::string, Name> named;
    std::set<std::string> duplicates;
    bool unrecognized = false;
    for (const auto& line : lines(list)) {
        if (trim(line).empty()) continue;
        if (auto parsed = list_name(line)) {
            if (!named.emplace(parsed->raw, *parsed).second) duplicates.insert(parsed->raw);
        } else unrecognized = true;
    }
    std::map<std::uint64_t, const Name*> by_id;
    for (const auto& [raw, name] : named) if (name.has_id) {
        auto [it, inserted] = by_id.emplace(name.id, &name);
        // Numeric suffixes are IDs only for flat metadata. Legacy block names
        // may reuse #0; keep their existing exact-name resolution independent.
        if (!inserted || duplicates.contains(raw)) it->second = nullptr;
    }
    // Legacy block dumps can assign an ordinal per display name, and reuse it
    // when a layer is destroyed. A collision anywhere in that namespace proves
    // that these suffixes cannot bind a capture to a SurfaceFlinger instance.
    const bool block_ordinals = require_instance_id && std::any_of(by_id.begin(), by_id.end(),
        [](const auto& entry) { return entry.second == nullptr; });
    LayerInspection inspection;
    std::size_t matched = 0;
    for (const auto& [raw, parsed] : named) {
        const Layer* layer = nullptr;
        bool identity_conflict = false;
        if (auto it = data.blocks.find(raw); it != data.blocks.end()) layer = &it->second;
        else for (const auto& [id, flat] : data.flat) if (flat.name == raw) {
            identity_conflict |= layer != nullptr || (parsed.has_id && (parsed.id != id || !by_id.at(parsed.id)));
            layer = &flat;
        }
        if (layer) ++matched;
        // Opaque names without a numeric suffix remain supported when an exact
        // metadata record supplies their identity. Unknown output proves no loss.
        if (!parsed.has_id && !layer) unrecognized = true;
        LayerEvidence result;
        result.layer_name = raw; result.layer_id = layer ? layer->id : parsed.id;
        const bool hint = package_hint(raw, package);
        const bool related = layer && (layer->pid == pid || layer->uid == uid);
        if (!layer) result.reason = "target_layer_metadata_missing";
        else {
            result.adapter = layer->format;
            result.visible = layer->visible && !layer->hidden;
            if (layer->conflict || identity_conflict || duplicates.contains(raw)) result.reason = "layer_evidence_conflict";
            else if ((layer->pid && layer->pid != pid) || (layer->uid && layer->uid != uid)) result.reason = "owner_pid_uid_conflict";
            else if (layer->format == "sf_layer_block_v1" && (!parsed.has_id ||
                     (require_instance_id && (block_ordinals || parsed.id == 0)))) result.reason = "target_layer_identity_unverified";
            else if (!layer->buffer_known || !layer->buffer) result.reason = "target_buffer_not_verified";
            else {
                if (layer->pid == pid && layer->uid == uid) {
                    result.owner_verified = true; result.owner_evidence = "direct_layer_pid_uid";
                } else if (window_owner(*layer, data, wm, pid, uid, by_id)) {
                    result.owner_verified = true; result.owner_evidence = "surface_parent_chain_and_window_session_pid_uid";
                }
                result.reason = !result.owner_verified ? "owner_pid_uid_not_verified" : !result.visible ? "target_visibility_not_verified" : "owner_and_visibility_verified";
            }
        }
        if (hint || related || result.owner_verified || raw == selected) inspection.candidates.push_back(std::move(result));
    }
    inspection.list_verified = !named.empty() && matched > 0 && !unrecognized && duplicates.empty() && !dump_failed(list) && !dump_failed(dump);
    // The list and the independent metadata dump must agree that this instance
    // is absent. Seeing it in either source (including a tree ID) is not loss.
    if (!selected.empty() && inspection.list_verified && !named.contains(std::string(selected))) {
        const auto identity = list_name(std::string(selected));
        if (!selected_id && identity && identity->has_id) selected_id = identity->id;
        bool seen = false, conflict = false;
        for (const auto& [raw, layer] : data.blocks) {
            seen |= raw == selected || (selected_id && layer.id == *selected_id);
            conflict |= layer.conflict;
        }
        for (const auto& [id, layer] : data.flat) {
            seen |= layer.name == selected || (selected_id && id == *selected_id);
            conflict |= layer.conflict;
        }
        inspection.absence_verified = !seen && !conflict;
    }
    return inspection;
}
inline std::vector<LayerEvidence> inspect_layer_candidates(std::string_view list, std::string_view dump,
        std::string_view package, std::uint32_t pid, std::uint32_t uid, std::string_view raw_windows = {}) {
    return inspect_layers(list, dump, package, pid, uid, raw_windows).candidates;
}
inline LayerEvidence select_layer(const std::vector<LayerEvidence>& candidates, std::string_view selected = {}, bool absence_verified = false) {
    LayerEvidence result;
    if (!selected.empty()) {
        for (const auto& item : candidates) if (item.layer_name == selected) return item;
        result.layer_name = selected; result.absence_verified = absence_verified;
        result.reason = absence_verified ? "selected_surface_missing" : "selected_surface_unobserved"; return result;
    }
    std::size_t eligible = 0;
    const LayerEvidence* renderer = nullptr;
    std::size_t renderers = 0;
    for (const auto& item : candidates) if (item.owner_verified && item.visible) {
        result = item; ++eligible;
        // Rank only already verified content. A SurfaceView name by itself is
        // never ownership evidence; BLAST is optional on older Android builds.
        const auto name = surface_layers::strip_instance(item.layer_name);
        if (name.starts_with("SurfaceView[") || name.starts_with("SurfaceView - ")) {
            renderer = &item; ++renderers;
        }
    }
    if (eligible == 1) return result;
    if (renderers == 1) return *renderer;
    result = {};
    if (eligible > 1) result.reason = "ambiguous_target_surfaces";
    else if (candidates.size() == 1) result = candidates.front();
    else result.reason = candidates.empty() ? "target_surface_missing" : "no_verified_target_surface";
    return result;
}
inline LayerEvidence verify_layer_metadata(std::string_view list, std::string_view dump,
        std::string_view package, std::uint32_t pid, std::uint32_t uid, std::string_view raw_windows = {}, std::string_view selected = {}) {
    const auto inspection = inspect_layers(list, dump, package, pid, uid, raw_windows, selected);
    auto result = select_layer(inspection.candidates, selected, inspection.absence_verified);
    if (!inspection.list_verified && result.owner_verified) { result.owner_verified = false; result.reason = "surface_inventory_unverified"; }
    return result;
}
// Compatibility entry point for callers that already collect WM evidence.
inline LayerEvidence verify_legacy_layer_metadata(std::string_view list, std::string_view dump,
        std::string_view windows, std::string_view package, std::uint32_t pid, std::uint32_t uid) {
    return verify_layer_metadata(list, dump, package, pid, uid, windows);
}
} // namespace perfcat::helper
