#include "perfcat/helper.hpp"
#include <regex>
#include <sstream>
#include <algorithm>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace perfcat::helper {
namespace {
std::string_view trim(std::string_view text) {
    const auto begin = text.find_first_not_of(" \r\n\t");
    if (begin == std::string_view::npos) return {};
    return text.substr(begin, text.find_last_not_of(" \r\n\t") - begin + 1);
}
std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> result;
    while (!(text = trim(text)).empty()) {
        const auto end = text.find_first_of(" \r\n\t");
        result.push_back(text.substr(0, end));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end);
    }
    return result;
}
bool ascii_id(std::string_view text, std::size_t limit, bool package) {
    if (text.empty() || text.size() > limit) return false;
    return std::all_of(text.begin(), text.end(), [package](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               (c >= '0' && c <= '9') || c == '_' || (package ? c == '.' : c == '-');
    });
}
}
bool parse_u64(std::string_view value, std::uint64_t& out) {
    if (value.empty()) return false;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), out);
    return ec == std::errc{} && end == value.data() + value.size();
}
std::optional<ProcStat> parse_proc_stat(std::string_view text) {
    auto open = text.find('('), close = text.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close <= open) return {};
    std::uint64_t pid{};
    if (!parse_u64(trim(text.substr(0, open)), pid) || pid == 0 || pid > UINT32_MAX) return {};
    auto fields = words(text.substr(close + 1));
    if (fields.size() < 20 || fields[0].size() != 1) return {};
    ProcStat result{static_cast<std::uint32_t>(pid)};
    if (!parse_u64(fields[11], result.utime) || !parse_u64(fields[12], result.stime) ||
        !parse_u64(fields[19], result.start_ticks)) return {};
    return result;
}
std::optional<std::array<std::uint64_t, 8>> parse_system_stat(std::string_view text) {
    auto line = text.substr(0, text.find('\n'));
    auto fields = words(line);
    if (fields.size() < 5 || fields.size() > 11 || fields[0] != "cpu") return {};
    std::array<std::uint64_t, 8> result{};
    for (std::size_t index = 1; index < fields.size(); ++index) {
        std::uint64_t value{};
        if (!parse_u64(fields[index], value)) return {};
        if (index <= result.size()) result[index - 1] = value;
    }
    return result;
}
std::optional<std::uint64_t> parse_rss_bytes(std::string_view text) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        if (line.starts_with("VmRSS:")) {
            auto fields = words(line.substr(6));
            std::uint64_t value{};
            if (fields.size() != 2 || fields[1] != "kB" || !parse_u64(fields[0], value) ||
                value > UINT64_MAX / 1024) return {};
            return value * 1024;
        }
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return {};
}
std::optional<std::uint64_t> parse_pss_bytes(std::string_view text) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        if (line.starts_with("Pss:")) {
            auto fields = words(line.substr(4));
            std::uint64_t value{};
            if (fields.size() != 2 || fields[1] != "kB" || !parse_u64(fields[0], value) || value > UINT64_MAX / 1024) return {};
            return value * 1024;
        }
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return {};
}
// Accept named TOTAL PSS or a TOTAL row under a Pss column. Identity is
// mandatory; neither RSS nor a per-category subtotal is a PSS substitute.
std::optional<std::uint64_t> parse_meminfo_pss_bytes(std::string_view text, std::uint32_t pid, std::string_view package) {
    if(text.size()>1048576)return {};
    std::string input(text);std::smatch match;
    static const std::regex identity(R"(\*\* MEMINFO in pid ([0-9]+) \[([^\]]+)\] \*\*)");
    if(!std::regex_search(input,match,identity)||match[1].str()!=std::to_string(pid)||match[2].str()!=package)return {};
    static const std::regex total(R"(TOTAL PSS:\s*([0-9]+)(?:\s|$))");
    std::optional<std::uint64_t> result;
    auto accept=[&](const std::string&value){std::uint64_t kb{};if(!parse_u64(value,kb)||kb>UINT64_MAX/1024)return false;if(result&&*result!=kb*1024)return false;result=kb*1024;return true;};
    for(auto it=std::sregex_iterator(input.begin(),input.end(),total);it!=std::sregex_iterator{};++it)if(!accept((*it)[1].str()))return {};
    if(result)return result;
    std::istringstream lines(input);std::string line;std::optional<std::size_t> pss_column;
    while(std::getline(lines,line)){
        std::istringstream words(line);std::vector<std::string> columns;std::string word;while(words>>word)columns.push_back(word);
        for(std::size_t i=0;i<columns.size();++i)if(columns[i]=="Pss")pss_column=i;
        if(pss_column&&!columns.empty()&&columns[0]=="TOTAL"){
            if(columns.size()<=*pss_column+1||!accept(columns[*pss_column+1]))return {};
        }
    }
    return result;
}
std::optional<std::int64_t> parse_battery_temperature(std::string_view text) {
    text = trim(text);
    if (text.empty()) return {};
    std::int64_t value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || value < -1000 || value > 2000) return {};
    return value; // power_supply ABI: tenths of degrees Celsius, not milli-C.
}
std::optional<std::uint64_t> parse_battery_level(std::string_view text) {
    std::uint64_t value{};
    if (!parse_u64(trim(text), value) || value > 100) return {};
    return value;
}
bool valid_battery_status(std::string_view text) {
    text = trim(text);
    return text == "Unknown" || text == "Charging" || text == "Discharging" || text == "Not charging" || text == "Full";
}
std::optional<std::vector<NetworkCounter>> parse_network_counters(std::string_view text) {
    if (text.find("Inter-|") != 0 || text.find("Receive") == std::string_view::npos || text.find("Transmit") == std::string_view::npos) return {};
    auto end = text.find('\n');
    if (end == std::string_view::npos) return {};
    text.remove_prefix(end + 1);
    end = text.find('\n');
    if (end == std::string_view::npos) return {};
    text.remove_prefix(end + 1);
    std::vector<NetworkCounter> result;
    while (!text.empty()) {
        end = text.find('\n');
        auto line = trim(text.substr(0, end));
        if (!line.empty()) {
            const auto colon = line.find(':');
            if (colon == std::string_view::npos) return {};
            auto name = trim(line.substr(0, colon));
            if (name.empty() || name.size() > 63 || !std::all_of(name.begin(), name.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            })) return {};
            if (std::any_of(result.begin(), result.end(), [name](const auto& row) { return row.name == name; })) return {};
            auto fields = words(line.substr(colon + 1));
            if (fields.size() != 16) return {};
            std::array<std::uint64_t,16> numbers{};
            for (std::size_t i=0;i<numbers.size();++i) if (!parse_u64(fields[i],numbers[i])) return {};
            std::uint16_t category{};
            if (name.starts_with("wlan")) category=1;
            else if (name.starts_with("rmnet") || name.starts_with("ccmni")) category=2;
            else if (name=="lo" || name.starts_with("tun") || name.starts_with("tap") || name.starts_with("gre") || name.starts_with("ifb") || name.starts_with("dummy") || name.starts_with("ip") || name.starts_with("sit") || name.starts_with("erspan") || name.starts_with("p2p") || name.starts_with("wifi-aware") || name=="umts_dummy") category=3;
            result.push_back({std::string(name),category,numbers[0],numbers[8]});
            if (result.size() > 256) return {};
        }
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    if (result.empty()) return {};
    return result;
}
bool valid_online_set(std::string_view text) {
    text = trim(text);
    if (text.empty() || text.size() > 4096) return false;
    std::optional<std::uint64_t> previous;
    while (!text.empty()) {
        const auto end = text.find(',');
        auto group = text.substr(0, end);
        const auto dash = group.find('-');
        std::uint64_t first{}, last{};
        if (!parse_u64(group.substr(0, dash), first)) return false;
        last = first;
        if (dash != std::string_view::npos && !parse_u64(group.substr(dash + 1), last)) return false;
        if (first > last || last > 65535 || (previous && first <= *previous)) return false;
        previous = last;
        if (end == std::string_view::npos) return true;
        text.remove_prefix(end + 1);
        if (text.empty()) return false;
    }
    return true;
}
std::optional<std::vector<std::uint32_t>> expand_cpu_set(std::string_view text) {
    text=trim(text);
    if (!valid_online_set(text)) return {};
    std::vector<std::uint32_t> result;
    while(!text.empty()) {
        auto end=text.find(',');auto group=text.substr(0,end);auto dash=group.find('-');
        std::uint64_t begin{},last{};
        parse_u64(group.substr(0,dash),begin);last=begin;
        if(dash!=std::string_view::npos)parse_u64(group.substr(dash+1),last);
        if(last-begin+1+result.size()>256)return {};
        for(auto cpu=begin;cpu<=last;++cpu)result.push_back(static_cast<std::uint32_t>(cpu));
        if(end==std::string_view::npos)break;
        text.remove_prefix(end+1);
    }
    return result;
}
std::vector<FrameCommand> frame_context_commands(const FrameContextOptions&options){
    std::vector<FrameCommand> commands;
    if (!options.latency_only) {
        commands.emplace_back("activity", std::vector<std::string>{"activity", "activities"});
        commands.emplace_back("power", std::vector<std::string>{"power"});
        if (!options.fast && !options.conditions_only) commands.emplace_back("layers", std::vector<std::string>{"SurfaceFlinger", "--list"});
        if (!options.conditions_only && !options.inventory_only) commands.emplace_back("metadata", std::vector<std::string>{"SurfaceFlinger"});
        if (!options.fast && !options.conditions_only && !options.inventory_only) commands.emplace_back("windows", std::vector<std::string>{"window", "windows"});
    }
    if (!options.latency_layer.empty()) commands.emplace_back("latency", std::vector<std::string>{"SurfaceFlinger", "--latency", options.latency_layer});
    return commands;
}
std::optional<FrameContextOptions> parse_frame_context_options(std::span<const std::string_view> args, std::string& error) {
    FrameContextOptions result;
    std::vector<std::string_view> seen;
    auto fail = [&](std::string message)->std::optional<FrameContextOptions> { error = std::move(message); return {}; };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto key = args[i];
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) return fail("duplicate frame context option");
        seen.push_back(key);
        if (++i == args.size()) return fail("missing frame context option value");
        const auto value = args[i];
        if (key == "--session") result.session = value;
        else if (key == "--token") result.token = value;
        else if (key == "--pid") {
            std::uint64_t number{};
            if (!parse_u64(value, number) || !number || number > UINT32_MAX) return fail("invalid frame context pid");
            result.pid = static_cast<std::uint32_t>(number);
        } else if (key == "--mode") {
            if (value != "full" && value != "fast" && value != "latency" && value != "conditions" && value != "inventory") return fail("invalid frame context mode");
            result.fast = value == "fast";
            result.inventory_only = value == "inventory";
            result.conditions_only = value == "conditions";
            result.latency_only = value == "latency";
        } else if (key == "--latency-layer") {
            if (value.empty() || value.size() > 4096 || value.find_first_of("\r\n") != std::string_view::npos || value.find('\0') != std::string_view::npos)
                return fail("invalid frame context layer");
            result.latency_layer = value;
        } else return fail("unknown frame context option");
    }
    if (!ascii_id(result.session, 80, false) || !ascii_id(result.token, 80, false) || !result.token.starts_with("PERFCAT_") || !result.pid ||
        std::find(seen.begin(), seen.end(), "--mode") == seen.end() || (result.latency_only && result.latency_layer.empty()) || (result.conditions_only && !result.latency_layer.empty())) return fail("incomplete frame context identity");
    return result;
}
std::optional<Options> parse_options(std::span<const std::string_view> args, std::string& error) {
    Options result;
    std::vector<std::string_view> seen;
    auto fail = [&](std::string message)->std::optional<Options> { error = std::move(message); return {}; };
    if (args.size() == 1 && args[0] == "--self-test") { result.self_test = true; return result; }
    for (std::size_t i = 0; i < args.size(); ++i) {
        auto key = args[i];
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) return fail("duplicate option");
        seen.push_back(key);
        if (key == "--probe") { result.probe = true; continue; }
        if (key == "--skip-current-command") {result.skip_current_command=true;continue;}
        if (key == "--battery-api") { result.api_enabled = true; continue; }
        if (++i == args.size()) return fail("missing option value");
        auto value = args[i];
        std::uint64_t number{};
        if (key == "--session") result.session = value;
        else if (key == "--package") result.package = value;
        else if (key == "--power-fields") {
            if (!parse_u64(value, number) || number > all_power) return fail("invalid power fields");
            result.power_fields_mask=static_cast<unsigned>(number);
            result.compact_battery=true;
        }
        else if (key == "--battery-api-port") {
            if (!parse_u64(value, number) || number < 1 || number > 65535) return fail("invalid API port");
            result.api_port = static_cast<std::uint32_t>(number);
        }
        else if (key == "--battery-api-token") { if(value.size()!=32||!std::all_of(value.begin(),value.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}))return fail("invalid API token");result.api_token=value; }
        else if (key == "--pid") {
            if (!parse_u64(value, number) || number > UINT32_MAX) return fail("invalid pid");
            result.pid = static_cast<std::uint32_t>(number);
        } else if (key == "--start-ticks") {
            if (!parse_u64(value, result.start_ticks)) return fail("invalid start ticks");
        } else if (key == "--period-ms") {
            if (!parse_u64(value, number) || number < 500 || number > 60000) return fail("period must be 500..60000 ms");
            result.period_ms = static_cast<std::uint32_t>(number);
        } else if (key == "--initial-baseline-ms") {
            if (!parse_u64(value, number) || (number != 0 && (number < 100 || number > 500))) return fail("initial baseline must be 0 or 100..500 ms");
            result.initial_baseline_ms = static_cast<std::uint32_t>(number);
        } else if (key == "--metrics") {
            while (!value.empty()) {
                const auto end = value.find(',');
                auto metric = value.substr(0, end);
                std::uint32_t bit{};
                if (metric == "app_cpu") bit = app_cpu;
                else if (metric == "system_cpu") bit = system_cpu;
                else if (metric == "app_rss") bit = app_rss;
                else if (metric == "battery") bit = battery;
                else if (metric == "cpu_frequency") bit = cpu_frequency;
                else if (metric == "system_network") bit = system_network;
                else if (metric == "app_pss") bit = app_pss;
                else if (metric == "battery_power") bit = battery_power;
                else if (metric == "thermal") bit = thermal;
                else return fail("unsupported metric");
                if (result.metrics & bit) return fail("duplicate metric");
                result.metrics |= bit;
                if (end == std::string_view::npos) break;
                value.remove_prefix(end + 1);
                if (value.empty()) return fail("empty metric");
            }
        } else return fail("unknown option");
    }
    if (!ascii_id(result.session, 80, false) || !ascii_id(result.package, 200, true)) return fail("invalid session or package");
    if (!result.metrics) return fail("at least one supported metric is required");
    if ((result.metrics & (app_cpu | app_rss | app_pss)) && (!result.pid || !result.start_ticks)) return fail("process metrics require pid and start ticks");
    return result;
}
void append_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    for (int i = 0; i < 2; ++i) out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}
void append_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}
void append_u64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
}
std::uint16_t read_u16(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 2) throw std::out_of_range("u16");
    return static_cast<std::uint16_t>(bytes[0] | (static_cast<std::uint16_t>(bytes[1]) << 8));
}
std::uint32_t read_u32(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 4) throw std::out_of_range("u32");
    std::uint32_t value{};
    for (int i = 3; i >= 0; --i) value = (value << 8) | bytes[i];
    return value;
}
std::uint64_t read_u64(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 8) throw std::out_of_range("u64");
    std::uint64_t value{};
    for (int i = 7; i >= 0; --i) value = (value << 8) | bytes[i];
    return value;
}
std::optional<Header> decode_header(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < header_size || bytes[0] != 'P' || bytes[1] != 'F' || bytes[2] != 'H' || bytes[3] != '1' ||
        (read_u16(bytes.subspan(4)) != protocol_version && read_u16(bytes.subspan(4)) != 2 && read_u16(bytes.subspan(4)) != 3 && read_u16(bytes.subspan(4)) != 4) || read_u32(bytes.subspan(12)) != 0) return {};
    const auto size = read_u32(bytes.subspan(8));
    const auto kind = read_u16(bytes.subspan(6));
    if (size > max_payload || (kind != 1 && kind != 2 && kind != 3 && kind != 5 && kind != 100 && kind != 101 && kind != 102 && kind != 103)) return {};
    if ((kind == 5 || kind == 102) && read_u16(bytes.subspan(4)) < 3) return {};
    if (kind == 103 && read_u16(bytes.subspan(4)) < 5) return {};
    return Header{static_cast<Kind>(kind), size, read_u64(bytes.subspan(16))};
}
std::vector<std::uint8_t> encode_message(Kind kind, std::uint64_t seq, std::span<const std::uint8_t> payload) {
    if (payload.size() > max_payload) throw std::length_error("oversized payload");
    std::vector<std::uint8_t> result{'P','F','H','1'};
    result.reserve(header_size + payload.size());
    append_u16(result, protocol_version);
    append_u16(result, static_cast<std::uint16_t>(kind));
    append_u32(result, static_cast<std::uint32_t>(payload.size()));
    append_u32(result, 0);
    append_u64(result, seq);
    result.insert(result.end(), payload.begin(), payload.end());
    return result;
}
std::vector<std::uint8_t> encode_sample(const Sample& sample) {
    std::vector<std::uint8_t> result;
    append_u64(result, sample.boottime_ns);
    append_u64(result, sample.monotonic_ns);
    append_u64(result, sample.start_ticks);
    append_u32(result, sample.pid);
    append_u32(result, sample.selected_mask);
    bool timed=false;for(const auto&field:sample.fields)timed|=field.time.mono_end!=0;
    append_u32(result, static_cast<std::uint32_t>(sample.fields.size()+(timed?1:0)));
    for (const auto& field : sample.fields) {
        if (field.value.size() > max_payload || (field.status != Status::valid && !field.value.empty())) throw std::invalid_argument("invalid field");
        append_u16(result, field.tag);
        append_u16(result, static_cast<std::uint16_t>(field.status));
        append_u32(result, static_cast<std::uint32_t>(field.value.size()));
        result.insert(result.end(), field.value.begin(), field.value.end());
    }
    if(timed){
        append_u16(result,12);append_u16(result,0);append_u32(result,static_cast<std::uint32_t>(sample.fields.size()*36));
        for(const auto&field:sample.fields){append_u16(result,field.tag);append_u16(result,0);append_u64(result,field.time.boot_begin);append_u64(result,field.time.mono_begin);append_u64(result,field.time.boot_end);append_u64(result,field.time.mono_end);}
    }
    if (result.size() > max_payload) throw std::length_error("oversized sample");
    return result;
}
std::optional<Sample> decode_sample(std::span<const std::uint8_t> payload) {
    if (payload.size() < 36 || payload.size() > max_payload) return {};
    Sample sample{read_u64(payload), read_u64(payload.subspan(8)), read_u64(payload.subspan(16)),
                  read_u32(payload.subspan(24)), read_u32(payload.subspan(28)), {}};
    if (!sample.selected_mask || sample.selected_mask > 511) return {};
    const auto count = read_u32(payload.subspan(32));
    if (count > 16) return {};
    payload = payload.subspan(36);
    std::uint32_t tags{};
    for (std::uint32_t i = 0; i < count; ++i) {
        if (payload.size() < 8) return {};
        const auto tag = read_u16(payload), status = read_u16(payload.subspan(2));
        const auto length = read_u32(payload.subspan(4));
        if (!tag || tag > 16 || status > 5 || (tags & (1U << tag)) || length > payload.size() - 8 || (status && length)) return {};
        tags |= 1U << tag;
        auto data = payload.subspan(8, length);
        if (!status && ((tag == 1 && length != 16) || (tag == 2 && length != 64) ||
            ((tag == 3 || tag == 5 || tag == 6 || tag == 7 || tag == 11) && length != 8) ||
            (tag == 8 && !valid_battery_status(std::string_view(reinterpret_cast<const char*>(data.data()),data.size()))) ||
            (tag == 9 && (length < 4 || read_u32(data) > 256 || length != 4 + read_u32(data) * 16)) ||
            (tag == 10 && length < 4) || (tag == 12 && (length == 0 || length % 36)) || (tag == 13 && (length != 8 || read_u64(data)>1)) ||
            (tag == 4 && !valid_online_set(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()))))) return {};
        if (!status && tag == 6 && read_u64(data) > 100) return {};
        if (!status && tag == 9) {
            std::vector<std::uint32_t> cpus;
            for(std::size_t offset=4;offset<data.size();offset+=16) {
                auto cpu=read_u32(data.subspan(offset));
                auto state=read_u16(data.subspan(offset+4)), online=read_u16(data.subspan(offset+6));
                auto frequency=read_u64(data.subspan(offset+8));
                if(state>5 || online>1 || (state && frequency) || (!state && (!frequency || !online)) ||
                    std::find(cpus.begin(),cpus.end(),cpu)!=cpus.end())return {};
                cpus.push_back(cpu);
            }
        }
        if (!status && tag == 10) {
            const auto interfaces=read_u32(data);
            if(interfaces==0 || interfaces>256)return {};
            std::size_t offset=4;std::vector<std::string> names;
            for(std::uint32_t index=0;index<interfaces;++index) {
                if(offset+20>data.size())return {};
                auto size=read_u16(data.subspan(offset)),category=read_u16(data.subspan(offset+2));
                if(size==0 || size>63 || category>3 || offset+20+size>data.size())return {};
                std::string name(reinterpret_cast<const char*>(data.data()+offset+20),size);
                if(std::find(names.begin(),names.end(),name)!=names.end())return {};
                names.push_back(std::move(name));offset+=20+size;
            }
            if(offset!=data.size())return {};
        }
        sample.fields.push_back({tag, static_cast<Status>(status), {data.begin(), data.end()}});
        payload = payload.subspan(8 + length);
    }
    if (!payload.empty()) return {};
    std::vector<Field> fields;
    for(const auto&field:sample.fields)if(field.tag!=12)fields.push_back(field);
    for(const auto&field:sample.fields)if(field.tag==12){
        std::uint32_t seen{};
        for(std::size_t i=0;i<field.value.size();i+=36){auto data=std::span(field.value).subspan(i);auto tag=read_u16(data);if(!tag||tag>16||tag==12||read_u16(data.subspan(2))||(seen&(1U<<tag)))return {};seen|=1U<<tag;
            bool found=false;for(auto&v:fields)if(v.tag==tag){v.time={read_u64(data.subspan(4)),read_u64(data.subspan(12)),read_u64(data.subspan(20)),read_u64(data.subspan(28))};if(v.time.boot_end<v.time.boot_begin||v.time.mono_end<v.time.mono_begin)return {};found=true;}if(!found)return {};
        }
    }
    sample.fields=std::move(fields);tags &= ~(1U<<12);
    const auto expected = ((sample.selected_mask & app_cpu) ? (1U<<1) : 0U) |
        ((sample.selected_mask & (app_cpu | system_cpu)) ? ((1U<<2)|(1U<<4)) : 0U) |
        ((sample.selected_mask & app_rss) ? (1U<<3) : 0U) |
        ((sample.selected_mask & (app_cpu | app_rss)) ? (1U<<5) : 0U) |
        ((sample.selected_mask & cpu_frequency) ? (1U<<9) : 0U) |
        ((sample.selected_mask & system_network) ? (1U<<10) : 0U);
    const auto optional = ((sample.selected_mask & battery) ? ((1U<<6)|(1U<<7)|(1U<<8)|(1U<<16)) : 0U) |
        ((sample.selected_mask & app_pss) ? ((1U<<11)|(1U<<5)|(1U<<13)) : 0U) |
        ((sample.selected_mask & battery_power) ? (1U<<14) : 0U) | ((sample.selected_mask & thermal) ? (1U<<15) : 0U);
    // Samples contain only the sources due on this tick. The selection mask is
    // frozen for the run; unrelated fields may be absent, never cached here.
    if (!tags || (tags & ~(expected | optional))) return {};
    if ((tags & ((1U<<2)|(1U<<4))) && (tags & ((1U<<2)|(1U<<4))) != ((1U<<2)|(1U<<4))) return {};
    if ((tags & (1U<<1)) && !(tags & (1U<<5))) return {};
    if ((tags & (1U<<3)) && !(tags & (1U<<5))) return {};
    if ((tags & (1U<<13)) && !(tags & (1U<<11))) return {};
    if ((tags & ((1U<<6)|(1U<<7)|(1U<<8))) && (tags & ((1U<<6)|(1U<<7)|(1U<<8))) != ((1U<<6)|(1U<<7)|(1U<<8))) return {};
    if ((tags & (1U<<11)) && !(tags & (1U<<5))) return {};
    if (!(sample.selected_mask & (app_cpu|app_rss)) && (tags & (1U<<5)) && !(tags & (1U<<11))) return {};
    return sample;
}
LeaseState::LeaseState(std::string session, std::uint64_t start_ns)
    : session_(std::move(session)), start_ns_(start_ns), deadline_ns_(start_ns + lease_ns) {}
bool LeaseState::apply(const Header& header, std::span<const std::uint8_t> payload, std::uint64_t now_ns) {
    const bool terminal=header.kind==Kind::finalize;
    const bool api=header.kind==Kind::battery_api;
    const std::size_t prefix=terminal?8:api?36:0;
    if (expired(now_ns) || (header.kind != Kind::lease && header.kind != Kind::stop && !terminal && !api) ||
        header.sequence <= last_sequence_ || header.payload_size != payload.size() || payload.size() != prefix+session_.size() ||
        !std::equal(payload.begin()+prefix, payload.end(), session_.begin())) return false;
    if(terminal && !read_u64(payload))return false;
    if(api&&(read_u32(payload)==0||read_u32(payload)>65535||!std::all_of(payload.begin()+4,payload.begin()+36,[](auto c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');})))return false;
    last_sequence_ = header.sequence;
    if (header.kind == Kind::stop || terminal) {stopped_ = ExitReason::user_stop;if(terminal)terminal_mono_ns_=read_u64(payload);}
    else if (!api) deadline_ns_ = std::min(now_ns + lease_ns, start_ns_ + hard_limit_ns);
    return true;
}
std::optional<ExitReason> LeaseState::expired(std::uint64_t now_ns) const {
    if (stopped_) return stopped_;
    if (now_ns >= start_ns_ + hard_limit_ns) return ExitReason::hard_limit;
    if (now_ns >= deadline_ns_) return ExitReason::lease_expired;
    return {};
}
void TerminalReadPlan::observe(const Sample&sample){
    auto lower=[&](int tag){for(const auto&f:sample.fields)if(f.tag==tag&&f.status==Status::valid&&f.time.mono_end>=f.time.mono_begin)return f.time.mono_begin;return std::uint64_t{};};
    app_through_=std::max(app_through_,lower(1));
    system_through_=std::max(system_through_,std::min(lower(2),lower(4)));
    network_through_=std::max(network_through_,lower(10));
    power_through_=std::max(power_through_,lower(14));
}
std::uint32_t TerminalReadPlan::needed(std::uint64_t mono)const{
    if(!target_||mono<target_)return 0;
    std::uint32_t mask{};
    if((selected_&app_cpu)&&app_through_<target_)mask|=app_cpu;
    if((selected_&system_cpu)&&system_through_<target_)mask|=system_cpu;
    if((selected_&system_network)&&network_through_<target_)mask|=system_network;
    if((selected_&battery_power)&&power_through_<target_)mask|=battery_power;
    // CPU sources share one worker: never issue two overlapping CPU jobs.
    if(mask&(app_cpu|system_cpu))mask|=selected_&(app_cpu|system_cpu);
    return mask & ~attempted_;
}
bool TerminalReadPlan::pending()const{return needed(UINT64_MAX)!=0;}
SamplingSchedule::SamplingSchedule(std::uint32_t selected, std::uint32_t period, std::uint64_t start, std::uint32_t initial_baseline_ms)
    : selected_(selected), base_period_ns_(static_cast<std::uint64_t>(period)*1'000'000ULL),
      initial_baseline_ns_(static_cast<std::uint64_t>(initial_baseline_ms)*1'000'000ULL),
      next_base_(start), next_battery_(start), next_pss_(start), next_battery_projection_(start) {}
std::uint32_t SamplingSchedule::take_due(std::uint64_t now) {
    std::uint32_t due{};
    const auto base=selected_ & ~(battery|thermal|app_pss);
    const auto diff_mask=selected_ & (app_cpu|system_cpu|system_network);
    auto advance=[now](uint64_t& next,uint64_t period){next=(now-next>=period?now:next)+period;};
    if(base && now>=next_base_){
        due|=base;
        if(!initial_baseline_scheduled_){
            initial_baseline_scheduled_=true;
            if(initial_baseline_ns_ && initial_baseline_ns_<base_period_ns_ && diff_mask)next_initial_diff_=now+initial_baseline_ns_;
        }
        advance(next_base_,base_period_ns_);
    }
    if(next_initial_diff_ && now>=next_initial_diff_){due|=diff_mask;next_initial_diff_=0;}
    // When electrical data is selected, basic battery fields are a five-second
    // projection of the next electrical observation, never an extra read.
    if((due&battery_power)&&(selected_&battery)&&now>=next_battery_projection_){due|=battery;advance(next_battery_projection_,5'000'000'000ULL);}
    const auto slow_battery=(selected_&battery_power)?(selected_&thermal):(selected_&(battery|thermal));
    if(slow_battery && now>=next_battery_){due|=slow_battery;advance(next_battery_,5'000'000'000ULL);}
    if((selected_ & app_pss) && now>=next_pss_){due|=app_pss;advance(next_pss_,5'000'000'000ULL);}
    return due;
}
std::uint64_t SamplingSchedule::next_deadline() const {
    auto next=UINT64_MAX;
    if(selected_ & ~(battery|thermal|app_pss))next=std::min(next,next_base_);
    if(next_initial_diff_)next=std::min(next,next_initial_diff_);
    if((selected_&thermal)||((selected_&battery)&&!(selected_&battery_power)))next=std::min(next,next_battery_);
    if(selected_ & app_pss)next=std::min(next,next_pss_);
    return next;
}
std::optional<LatencyBatch> parse_surfaceflinger_latency(std::string_view text) {
    const auto first_end = text.find('\n');
    std::uint64_t refresh{};
    if (!parse_u64(trim(text.substr(0, first_end)), refresh) || refresh == 0 || refresh > 1'000'000'000ULL) return {};
    LatencyBatch batch{refresh, {}, 0, {}};
    if (first_end == std::string_view::npos) return batch;
    text.remove_prefix(first_end + 1);
    std::uint64_t previous{};
    std::size_t row_index{};
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = trim(text.substr(0, end));
        if (!line.empty()) {
            auto fields = words(line);
            if (fields.size() != 3) return {};
            std::array<std::uint64_t,3> values{};
            for (int i = 0; i < 3; ++i) if (!parse_u64(fields[i], values[i])) return {};
            const auto present = values[1];
            if (!present) {++batch.invalid_rows;++batch.zero_rows;}
            else if(present>=INT64_MAX){++batch.invalid_rows;++batch.pending_max_rows;}
            else if (present < previous) return {};
            else if (present == previous) {++batch.invalid_rows;++batch.duplicate_rows;}
            else { batch.presented_ns.push_back(present); batch.presented_row_indices.push_back(row_index); previous = present; }
            ++row_index;
        }
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return batch;
}
FrameDelta match_latency_batches(const LatencyBatch& previous, const LatencyBatch& current,
                                bool same_target) {
    FrameDelta result;
    if (!same_target) { result.reason = "target_changed"; result.new_presented_ns = current.presented_ns; return result; }
    if (previous.presented_ns.empty()) { result.reason = "baseline_required"; result.new_presented_ns = current.presented_ns; return result; }
    const auto anchor = previous.presented_ns.back();
    auto new_begin = std::upper_bound(current.presented_ns.begin(), current.presented_ns.end(), anchor);
    result.new_presented_ns.assign(new_begin, current.presented_ns.end());
    auto found = std::find(current.presented_ns.begin(), current.presented_ns.end(), anchor);
    // A shared last timestamp alone is insufficient: every retained old row up
    // to that timestamp must form a suffix of the previous ordered sequence.
    bool overlap = false;
    result.reason = "overlap_anchor_missing";
    if (found != current.presented_ns.end()) {
        const auto retained_count = static_cast<std::size_t>(found + 1 - current.presented_ns.begin());
        overlap = retained_count <= previous.presented_ns.size() && std::equal(current.presented_ns.begin(), found + 1,
            previous.presented_ns.end() - static_cast<std::ptrdiff_t>(retained_count));
        result.reason = overlap ? "verified_overlap" : "overlap_sequence_mismatch";
    }
    result.continuity_proven = overlap;
    if (new_begin == current.presented_ns.end()) return result;
    const auto start = static_cast<std::size_t>((overlap ? found : new_begin) - current.presented_ns.begin());
    for (auto i = start; i < current.presented_ns.size(); ++i) {
        const bool adjacent = i > start && (current.presented_row_indices.empty() ? current.invalid_rows == 0 :
            current.presented_row_indices[i] == current.presented_row_indices[i-1] + 1);
        if (!adjacent) {
            if (i > start) { result.continuity_proven = false; result.reason = "invalid_rows_between_presentations"; }
            result.runs.push_back({{}, i == start && overlap});
        }
        result.runs.back().presented_ns.push_back(current.presented_ns[i]);
    }
    return result;
}
} // namespace perfcat::helper
