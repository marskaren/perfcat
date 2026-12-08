#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace perfcat::helper {
constexpr std::uint16_t protocol_version = 5;
constexpr std::size_t header_size = 24;
constexpr std::uint32_t max_payload = 65536;
constexpr std::uint64_t lease_ns = 10'000'000'000ULL;
constexpr std::uint64_t hard_limit_ns = 28'800'000'000'000ULL;
enum Metric : std::uint32_t { app_cpu = 1, system_cpu = 2, app_rss = 4,
    battery = 8, cpu_frequency = 16, system_network = 32, app_pss = 64, battery_power = 128, thermal = 256 };
enum class Status : std::uint16_t {
    valid = 0, permission_denied = 1, missing = 2, parse_error = 3,
    identity_changed = 4, io_error = 5
};
enum class Kind : std::uint16_t { hello = 1, sample = 2, exit = 3, terminal_sample = 5, lease = 100, stop = 101, finalize = 102, battery_api = 103 };
enum class ExitReason : std::uint32_t {
    user_stop = 0, lease_expired = 1, hard_limit = 2, input_eof = 3,
    bad_control = 4, output_stalled = 5, probe_complete = 6, signal = 7
};
struct ProcStat {
    std::uint32_t pid{};
    std::uint64_t utime{}, stime{}, start_ticks{};
};
struct Header {
    Kind kind{};
    std::uint32_t payload_size{};
    std::uint64_t sequence{};
};
struct ReadTime {
    std::uint64_t boot_begin{}, mono_begin{}, boot_end{}, mono_end{};
};
struct Field {
    std::uint16_t tag{};
    Status status{Status::valid};
    std::vector<std::uint8_t> value;
    ReadTime time{};
};
struct Sample {
    std::uint64_t boottime_ns{}, monotonic_ns{}, start_ticks{};
    std::uint32_t pid{}, selected_mask{};
    std::vector<Field> fields;
    bool terminal_read{};
};
enum PowerField : unsigned { current=1, voltage=2, charge=4, energy=8, all_power=15 };
inline unsigned power_fields(std::string_view metric){
    if(metric=="battery_current")return current;
    if(metric=="battery_voltage")return voltage;
    if(metric=="battery_power")return current|voltage;
    if(metric=="battery_charge")return charge|current;
    if(metric=="battery_energy")return energy|current|voltage;
    return 0;
}
inline bool needs_power_sysfs(std::string_view name,unsigned fields,bool context){
    if(name=="type")return true;
    if(name=="temp"||name=="status"||name=="capacity")return context;
    return ((name=="current_now"||name=="charge_counter")&&(fields&current))||(name=="voltage_now"&&(fields&voltage))||
           (name=="charge_now"&&(fields&charge))||(name=="energy_now"&&(fields&energy));
}
inline bool unsupported_current_command(bool exited,std::string_view response) {
    return exited&&(response.find("Unknown command")!=response.npos||response.find("Unknown option")!=response.npos||
                    response.find("Unknown get option")!=response.npos);
}
struct Options {
    bool skip_current_command=false;
    unsigned power_fields_mask=all_power;
    bool compact_battery=false;
    std::string session, package;
    std::uint32_t pid{}, metrics{}, period_ms{1000}, initial_baseline_ms{0};
    std::uint64_t start_ticks{};
    bool probe{}, self_test{}, api_enabled{};
    std::uint32_t api_port{};std::string api_token;
};
struct FrameContextOptions {
    std::string session, token, latency_layer;
    std::uint32_t pid{};
    bool fast{}, latency_only{}, conditions_only{}, inventory_only{};
};
// The native helper and host-side plan tests share the exact dumpsys operations.
using FrameCommand=std::pair<std::string,std::vector<std::string>>;
std::vector<FrameCommand> frame_context_commands(const FrameContextOptions&);
std::optional<FrameContextOptions> parse_frame_context_options(std::span<const std::string_view> args, std::string& error);
bool parse_u64(std::string_view value, std::uint64_t& out);
std::optional<ProcStat> parse_proc_stat(std::string_view text);
std::optional<std::array<std::uint64_t, 8>> parse_system_stat(std::string_view text);
std::optional<std::uint64_t> parse_rss_bytes(std::string_view text);
std::optional<std::uint64_t> parse_pss_bytes(std::string_view text);
std::optional<std::uint64_t> parse_meminfo_pss_bytes(std::string_view text, std::uint32_t pid, std::string_view package);
std::optional<std::int64_t> parse_battery_temperature(std::string_view text);
std::optional<std::uint64_t> parse_battery_level(std::string_view text);
bool valid_battery_status(std::string_view text);
struct NetworkCounter { std::string name; std::uint16_t classification{}; std::uint64_t rx_bytes{}, tx_bytes{}; };
std::optional<std::vector<NetworkCounter>> parse_network_counters(std::string_view text);
std::optional<std::vector<std::uint32_t>> expand_cpu_set(std::string_view text);
bool valid_online_set(std::string_view text);
std::optional<Options> parse_options(std::span<const std::string_view> args, std::string& error);
std::optional<Header> decode_header(std::span<const std::uint8_t> bytes);
void append_u16(std::vector<std::uint8_t>& out, std::uint16_t value);
void append_u32(std::vector<std::uint8_t>& out, std::uint32_t value);
void append_u64(std::vector<std::uint8_t>& out, std::uint64_t value);
std::uint16_t read_u16(std::span<const std::uint8_t> value);
std::uint32_t read_u32(std::span<const std::uint8_t> value);
std::uint64_t read_u64(std::span<const std::uint8_t> value);
std::vector<std::uint8_t> encode_message(Kind kind, std::uint64_t sequence, std::span<const std::uint8_t> payload);
std::vector<std::uint8_t> encode_sample(const Sample& sample);
std::optional<Sample> decode_sample(std::span<const std::uint8_t> payload);
class LeaseState {
public:
    LeaseState(std::string session, std::uint64_t start_ns);
    bool apply(const Header&, std::span<const std::uint8_t> payload, std::uint64_t now_ns);
    std::optional<ExitReason> expired(std::uint64_t now_ns) const;
    std::uint64_t deadline() const { return deadline_ns_; }
    std::uint64_t terminal_mono_ns() const { return terminal_mono_ns_; }
private:
    std::string session_;
    std::uint64_t start_ns_{}, deadline_ns_{}, last_sequence_{};
    std::optional<ExitReason> stopped_;
    std::uint64_t terminal_mono_ns_{};
};
// Only cumulative sources need a successor. Each gets at most one additional
// bounded job; an in-flight read already beyond the target avoids that job.
class TerminalReadPlan {
public:
    explicit TerminalReadPlan(std::uint32_t selected):selected_(selected & (app_cpu|system_cpu|system_network|battery_power)){}
    void observe(const Sample& sample);
    void request(std::uint64_t mono) { target_=mono; }
    std::uint32_t needed(std::uint64_t mono) const;
    void launched(std::uint32_t mask) { attempted_ |= mask; }
    bool pending() const;
private:
    std::uint32_t selected_{},attempted_{};
    std::uint64_t target_{},app_through_{},system_through_{},network_through_{},power_through_{};
};
class SamplingSchedule {
public:
    SamplingSchedule(std::uint32_t selected, std::uint32_t base_period_ms, std::uint64_t start_ns, std::uint32_t initial_baseline_ms = 0);
    std::uint32_t take_due(std::uint64_t now_ns);
    std::uint64_t next_deadline() const;
private:
    std::uint32_t selected_;
    std::uint64_t base_period_ns_, initial_baseline_ns_{}, next_base_, next_battery_, next_pss_, next_battery_projection_, next_initial_diff_{};
    bool initial_baseline_scheduled_{false};
};
struct LatencyBatch {
    std::uint64_t refresh_ns{};
    std::vector<std::uint64_t> presented_ns;
    std::size_t invalid_rows{};
    // Keep physical row positions: filtering an unresolved/duplicate row must
    // never turn its two neighbours into a verified frame interval.
    std::vector<std::size_t> presented_row_indices;
    std::size_t zero_rows{},pending_max_rows{},duplicate_rows{};
};
struct LatencyRun {
    // Includes the preceding frame used as interval context.
    std::vector<std::uint64_t> presented_ns;
    bool continues_previous{};
};
std::optional<LatencyBatch> parse_surfaceflinger_latency(std::string_view text);
struct FrameDelta {
    std::vector<std::uint64_t> new_presented_ns;
    bool continuity_proven{};
    std::string reason;
    std::vector<LatencyRun> runs;
};
// Overlap proves only the bounded history relationship. Caller must separately
// verify target identity, visibility and row semantics. Host query latency is
// diagnostic only; retained rows determine continuity and recoverable runs.
FrameDelta match_latency_batches(const LatencyBatch& previous, const LatencyBatch& current,
                                 bool same_target);
int run_self_tests();
} // namespace perfcat::helper
