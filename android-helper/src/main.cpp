#include "perfcat/helper.hpp"
#include "perfcat/thermal_payload.hpp"
#include "../c_agent/frame_stream.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <mutex>
#include <poll.h>
#include <string>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
extern char** environ;

using namespace perfcat::helper;
namespace {
std::atomic<int> stop_reason{-1};
std::uint64_t now_ns(clockid_t clock) {
    timespec value{};
    if (clock_gettime(clock, &value) != 0) _exit(20);
    return static_cast<std::uint64_t>(value.tv_sec) * 1'000'000'000ULL + value.tv_nsec;
}
void request_stop(ExitReason reason) {
    int expected = -1;
    stop_reason.compare_exchange_strong(expected, static_cast<int>(reason));
}
void on_signal(int) { request_stop(ExitReason::signal); }
struct ReadResult { Status status; std::string data; ReadTime time{}; };
ReadTime read_begin(){return {now_ns(CLOCK_BOOTTIME),now_ns(CLOCK_MONOTONIC),0,0};}
void read_end(ReadTime&time){time.mono_end=now_ns(CLOCK_MONOTONIC);time.boot_end=now_ns(CLOCK_BOOTTIME);}
ReadResult read_file_unbounded(const std::string& path, std::size_t limit = 65536) {
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {errno == EACCES || errno == EPERM ? Status::permission_denied :
        (errno == ENOENT || errno == ESRCH ? Status::missing : Status::io_error), {}};
    std::string data;
    char buffer[4096];
    for (;;) {
        const auto count = read(fd, buffer, sizeof(buffer));
        if (count == 0) break;
        if (count < 0) {
            if (errno == EINTR) continue;
            close(fd); return {Status::io_error, {}};
        }
        if (data.size() + static_cast<std::size_t>(count) > limit) { close(fd); return {Status::parse_error, {}}; }
        data.append(buffer, count);
    }
    close(fd);
    return {Status::valid, std::move(data)};
}
ReadResult read_file(const std::string&path,std::size_t limit=65536){auto time=read_begin();auto result=read_file_unbounded(path,limit);read_end(time);result.time=time;return result;}
ReadResult meminfo(std::uint32_t pid){
    auto time=read_begin();int pipefd[2];if(pipe2(pipefd,O_CLOEXEC))return {Status::io_error,{}};
    posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);posix_spawn_file_actions_adddup2(&actions,pipefd[1],STDOUT_FILENO);posix_spawn_file_actions_adddup2(&actions,pipefd[1],STDERR_FILENO);posix_spawn_file_actions_addclose(&actions,pipefd[0]);
    std::string id=std::to_string(pid);char*args[]={const_cast<char*>("/system/bin/dumpsys"),const_cast<char*>("meminfo"),id.data(),nullptr};pid_t child{};
    int error=posix_spawn(&child,args[0],&actions,nullptr,args,environ);posix_spawn_file_actions_destroy(&actions);close(pipefd[1]);
    ReadResult result{Status::io_error,{}};
    if(!error){char buffer[4096];bool complete=false;for(;;){auto count=read(pipefd[0],buffer,sizeof(buffer));if(count==0){complete=true;break;}if(count<0){if(errno==EINTR)continue;break;}if(result.data.size()+count>1048576)break;result.data.append(buffer,count);}if(!complete)kill(child,SIGKILL);int status{};while(waitpid(child,&status,0)<0&&errno==EINTR){}if(complete&&WIFEXITED(status)&&WEXITSTATUS(status)==0)result.status=Status::valid;}
    close(pipefd[0]);read_end(time);result.time=time;return result;
}
std::string trim(std::string text) {
    const auto end = text.find_last_not_of(" \r\n\t");
    if (end == std::string::npos) return {};
    text.resize(end + 1);
    const auto start = text.find_first_not_of(" \r\n\t");
    text.erase(0, start);
    return text;
}
bool write_message(Kind kind, std::uint64_t& sequence, const std::vector<std::uint8_t>& payload, bool exiting = false) {
    auto message = encode_message(kind, sequence++, payload);
    const auto deadline = now_ns(CLOCK_BOOTTIME) + (exiting ? 100'000'000ULL : 2'000'000'000ULL);
    std::size_t offset{};
    while (offset < message.size()) {
        if (now_ns(CLOCK_BOOTTIME) >= deadline || (!exiting && stop_reason.load() >= 0)) return false;
        const auto count = write(STDOUT_FILENO, message.data() + offset, message.size() - offset);
        if (count > 0) { offset += count; continue; }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd fd{STDOUT_FILENO, POLLOUT, 0};
            poll(&fd, 1, 50);
            continue;
        }
        return false;
    }
    return true;
}
Field field(std::uint16_t tag, Status status, ReadTime time={}) { return Field{tag, status, {}, time}; }
#include "power_source.inc"
#include "frame_context.inc"
Sample collect(const Options& options, std::uint32_t due) {
    Sample result{};
    result.pid = options.pid;
    result.start_ticks = options.start_ticks;
    result.selected_mask = options.metrics;
    const bool proc_needed = due & (app_cpu | app_rss | app_pss);
    const bool cpu_needed = due & (app_cpu | system_cpu);
    Status identity = Status::valid;
    std::optional<ProcStat> proc;ReadTime proc_time=read_begin();
    if (proc_needed) {
        auto stat = read_file("/proc/" + std::to_string(options.pid) + "/stat", 8192);
        identity = stat.status;proc_time=stat.time;
        if (identity == Status::valid) {
            proc = parse_proc_stat(stat.data);
            if (!proc) identity = Status::parse_error;
            else if (proc->pid != options.pid || proc->start_ticks != options.start_ticks) identity = Status::identity_changed;
        }
        if (identity == Status::valid) {
            auto cmdline = read_file("/proc/" + std::to_string(options.pid) + "/cmdline", 8192);
            if (cmdline.status != Status::valid) identity = cmdline.status;
            else if (cmdline.data.substr(0, cmdline.data.find('\0')) != options.package) identity = Status::identity_changed;
        }
    }
    if (due & app_cpu) {
        auto value = field(1, identity,proc_time);
        if (identity == Status::valid) { append_u64(value.value, proc->utime); append_u64(value.value, proc->stime); }
        result.fields.push_back(std::move(value));
    }
    if (cpu_needed) {
        auto stat = read_file("/proc/stat");
        auto value = field(2, stat.status,stat.time);
        if (stat.status == Status::valid) {
            auto parsed = parse_system_stat(stat.data);
            if (!parsed) value.status = Status::parse_error;
            else for (auto ticks : *parsed) append_u64(value.value, ticks);
        }
        result.fields.push_back(std::move(value));
    }
    if (due & app_rss) {
        auto value = field(3, identity,proc_time);
        if (identity == Status::valid) {
            auto status = read_file("/proc/" + std::to_string(options.pid) + "/status");
            value.status = status.status;value.time=status.time;
            if (status.status == Status::valid) {
                auto parsed = parse_rss_bytes(status.data);
                if (!parsed) value.status = Status::parse_error;
                else append_u64(value.value, *parsed);
            }
        }
        result.fields.push_back(std::move(value));
    }
    if (cpu_needed) {
        auto cpus = read_file("/sys/devices/system/cpu/online", 4096);
        auto value = field(4, cpus.status,cpus.time);
        if (cpus.status == Status::valid) {
            auto online = trim(std::move(cpus.data));
            if (!valid_online_set(online)) value.status = Status::parse_error;
            else value.value.assign(online.begin(), online.end());
        }
        result.fields.push_back(std::move(value));
    }
    if (due & (battery|battery_power)) {
        auto observation=power_field(options.api_enabled&&(due&battery_power),due&battery_power?options.power_fields_mask:0,due&battery,options.compact_battery,options.api_port,options.api_token,options.skip_current_command);
        if(options.compact_battery){
            observation.tag=due&battery_power?14:16;
            result.fields.push_back(std::move(observation));
        }else{
        if(due&battery_power)result.fields.push_back(observation);
        if(due&battery){
            auto payload=nlohmann::json::parse(observation.value.begin(),observation.value.end());
            for(auto [tag,name]:std::vector<std::pair<int,const char*>>{{6,"capacity"},{7,"temp"},{8,"status"}}){
                const auto&physical=payload.at("sysfs").at(name);auto alias=field(tag,static_cast<Status>(physical.at("status").get<int>()),{std::stoull(physical.at("boot_begin_ns").get<std::string>()),std::stoull(physical.at("mono_begin_ns").get<std::string>()),std::stoull(physical.at("boot_end_ns").get<std::string>()),std::stoull(physical.at("mono_end_ns").get<std::string>())});
                const auto raw=physical.at("raw").get<std::string>();
                if(alias.status==Status::valid){
                    if(tag==6){auto parsed=parse_battery_level(raw);if(parsed)append_u64(alias.value,*parsed);else alias.status=Status::parse_error;}
                    else if(tag==7){auto parsed=parse_battery_temperature(raw);if(parsed)append_u64(alias.value,static_cast<uint64_t>(*parsed));else alias.status=Status::parse_error;}
                    else{auto parsed=trim(raw);if(valid_battery_status(parsed))alias.value.assign(parsed.begin(),parsed.end());else alias.status=Status::parse_error;}
                }
                result.fields.push_back(std::move(alias));
            }
            observation.tag=16;result.fields.push_back(std::move(observation));
        }
        }
    }
    if (due & thermal) result.fields.push_back(thermal_field());
    if (due & cpu_frequency) {
        auto timing=read_begin();
        auto present=read_file("/sys/devices/system/cpu/present",4096);
        auto online=read_file("/sys/devices/system/cpu/online",4096);
        auto value=field(9,present.status!=Status::valid?present.status:online.status);
        if(value.status==Status::valid) {
            auto cpus=expand_cpu_set(present.data), active=expand_cpu_set(online.data);
            if(!cpus || !active)value.status=Status::parse_error;
            else {
                append_u32(value.value,static_cast<std::uint32_t>(cpus->size()));
                for(auto cpu:*cpus) {
                    const auto is_online=std::find(active->begin(),active->end(),cpu)!=active->end();
                    Status status=Status::missing;std::uint64_t frequency{};
                    if(is_online) {
                        auto raw=read_file("/sys/devices/system/cpu/cpu"+std::to_string(cpu)+"/cpufreq/scaling_cur_freq",128);
                        status=raw.status;
                        if(status==Status::valid && (!parse_u64(trim(raw.data),frequency) || !frequency))status=Status::parse_error;
                    }
                    append_u32(value.value,cpu);append_u16(value.value,static_cast<std::uint16_t>(status));
                    append_u16(value.value,is_online?1:0);append_u64(value.value,status==Status::valid?frequency:0);
                }
            }
        }
        read_end(timing);value.time=timing;result.fields.push_back(std::move(value));
    }
    if (due & system_network) {
        auto raw=read_file("/proc/net/dev");auto value=field(10,raw.status,raw.time);
        if(raw.status==Status::valid) {
            auto parsed=parse_network_counters(raw.data);
            if(!parsed)value.status=Status::parse_error;
            else {
                append_u32(value.value,static_cast<std::uint32_t>(parsed->size()));
                for(const auto& entry:*parsed) {
                    append_u16(value.value,static_cast<std::uint16_t>(entry.name.size()));
                    append_u16(value.value,entry.classification);append_u64(value.value,entry.rx_bytes);append_u64(value.value,entry.tx_bytes);
                    value.value.insert(value.value.end(),entry.name.begin(),entry.name.end());
                }
            }
        }
        result.fields.push_back(std::move(value));
    }
    if (due & app_pss) {
        auto value=field(11,identity,proc_time);std::uint64_t adapter=0;
        if(identity==Status::valid) {
            auto raw=read_file("/proc/"+std::to_string(options.pid)+"/smaps_rollup");value.status=raw.status;value.time=raw.time;
            if(raw.status==Status::valid) {
                auto parsed=parse_pss_bytes(raw.data);
                if(!parsed)value.status=Status::parse_error;
                else append_u64(value.value,*parsed);
            }
        }
        if(identity==Status::valid&&value.status!=Status::valid){
            adapter=1;auto raw=meminfo(options.pid);value.status=raw.status;value.time=raw.time;
            if(raw.status==Status::valid){auto parsed=parse_meminfo_pss_bytes(raw.data,options.pid,options.package);if(!parsed)value.status=Status::parse_error;else{append_u64(value.value,*parsed);adapter=1;}}
        }
        auto source=field(13,Status::valid,value.time);append_u64(source.value,adapter);result.fields.push_back(std::move(source));
        result.fields.push_back(std::move(value));
    }
    if (proc_needed) {
        auto observed = field(5, identity,proc_time);
        if (identity==Status::valid) append_u64(observed.value, proc->start_ticks);
        result.fields.push_back(std::move(observed));
        // Recheck after all process reads; no sample can mix two PID instances.
        auto after = read_file("/proc/" + std::to_string(options.pid) + "/stat", 8192);
        auto parsed = after.status == Status::valid ? parse_proc_stat(after.data) : std::optional<ProcStat>{};
        if (!parsed || parsed->pid != options.pid || parsed->start_ticks != options.start_ticks) {
            const auto invalid = after.status != Status::valid ? after.status :
                (parsed ? Status::identity_changed : Status::parse_error);
            for (auto& item : result.fields) if (item.tag == 1 || item.tag == 3 || item.tag == 5 || item.tag == 11) { if(item.tag==5)item.time=after.time;item.status = invalid; item.value.clear(); }
        }
    }
    result.monotonic_ns = now_ns(CLOCK_MONOTONIC);
    result.boottime_ns = now_ns(CLOCK_BOOTTIME);
    return result;
}
std::vector<std::uint8_t> hello(const Options& options) {
    auto boot = read_file("/proc/sys/kernel/random/boot_id", 128);
    if (boot.status != Status::valid) throw std::runtime_error("boot_id unavailable");
    auto boot_id = trim(std::move(boot.data));
    const auto ticks = sysconf(_SC_CLK_TCK);
    if (ticks <= 0) throw std::runtime_error("CLK_TCK unavailable");
    std::vector<std::uint8_t> data;
    append_u64(data, now_ns(CLOCK_BOOTTIME));
    append_u64(data, now_ns(CLOCK_MONOTONIC));
    append_u64(data, static_cast<std::uint64_t>(ticks));
    append_u64(data, options.start_ticks);
    append_u32(data, options.pid);
    append_u32(data, options.metrics);
    append_u32(data, options.period_ms);
    append_u32(data, 10000);
    append_u32(data, 28800);
    append_u16(data, static_cast<std::uint16_t>(options.session.size()));
    append_u16(data, static_cast<std::uint16_t>(options.package.size()));
    append_u16(data, static_cast<std::uint16_t>(boot_id.size()));
    append_u16(data, 0);
    data.insert(data.end(), options.session.begin(), options.session.end());
    data.insert(data.end(), options.package.begin(), options.package.end());
    data.insert(data.end(), boot_id.begin(), boot_id.end());
    return data;
}
}
#include "source_workers.inc"
int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--capabilities" && std::string_view(argv[2]) == "v1") {
        std::cout << "{\"contract\":\"perfcat-helper-caps-v1\",\"protocol_version\":" << protocol_version
                  << ",\"features\":[\"initial_baseline_ms\",\"frame_stream_v2\",\"power_proto\",\"window_filter_v1\"]}\n";
        return 0;
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--frame-stream") {
        return pfcs_frame_stream_main(argc - 2, argv + 2);
    }
    if (argc >= 2 && std::string_view(argv[1]) == "--frame-context") {
        std::vector<std::string_view> arguments;
        for (int i = 2; i < argc; ++i) arguments.emplace_back(argv[i]);
        std::string error;
        const auto options = parse_frame_context_options(arguments, error);
        if (!options) { std::cerr << "perfcat-helper: " << error << '\n'; return 2; }
        return collect_frame_context(*options);
    }
    if (argc == 2 && (std::string_view(argv[1]) == "--clock" || std::string_view(argv[1]) == "--clock-text")) {
        if(std::string_view(argv[1])=="--clock-text"){std::cout<<now_ns(CLOCK_BOOTTIME)<<" "<<now_ns(CLOCK_MONOTONIC)<<"\n";return 0;}
        // Read only the two clock domains. No resource collector is started.
        signal(SIGPIPE, SIG_IGN);
        const auto flags = fcntl(STDOUT_FILENO, F_GETFL);
        if (flags < 0 || fcntl(STDOUT_FILENO, F_SETFL, flags | O_NONBLOCK) < 0) return 3;
        std::vector<std::uint8_t> payload;
        append_u64(payload, now_ns(CLOCK_BOOTTIME));
        append_u64(payload, now_ns(CLOCK_MONOTONIC));
        std::uint64_t sequence = 1;
        return write_message(static_cast<Kind>(4), sequence, payload) ? 0 : 15;
    }
    std::vector<std::string_view> arguments;
    bool once=false;for (int i = 1; i < argc; ++i) {if(std::string_view(argv[i])=="--collect-once")once=true;else arguments.emplace_back(argv[i]);}
    std::string error;
    auto options = parse_options(arguments, error);
    if (!options) { std::cerr << "perfcat-helper: " << error << '\n'; return 2; }
    if (options->self_test) {
#ifdef PERFCAT_HAS_SELF_TESTS
        return run_self_tests();
#else
        std::cerr << "perfcat-helper: self-tests are not included in this build\n";
        return 1;
#endif
    }
    if(once){
        // Independent process and process group. Even an unresponsive proc/sysfs
        // read or dumpsys cannot block control/leases or another source.
        signal(SIGALRM,[](int){if(getpgrp()==getpid())kill(0,SIGKILL);_exit(124);});alarm(3);signal(SIGPIPE,SIG_IGN);
        auto sample=collect(*options,options->metrics);std::uint64_t seq=1;bool ok=write_message(Kind::sample,seq,encode_sample(sample));_exit(ok?0:15);
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    const auto output_flags = fcntl(STDOUT_FILENO, F_GETFL);
    const auto input_flags = fcntl(STDIN_FILENO, F_GETFL);
    if (output_flags < 0 || input_flags < 0 || fcntl(STDOUT_FILENO, F_SETFL, output_flags | O_NONBLOCK) < 0 ||
        fcntl(STDIN_FILENO, F_SETFL, input_flags | O_NONBLOCK) < 0) {
        std::cerr << "perfcat-helper: failed to configure nonblocking protocol pipes\n"; return 3;
    }
    const auto start = now_ns(CLOCK_BOOTTIME);
    LeaseState lease(options->session, start);
    std::mutex lease_mutex;
    std::atomic<bool> done{false};
    std::thread watchdog([&] {
        while (!done.load()) {
            {
                std::lock_guard lock(lease_mutex);
                if (auto reason = lease.expired(now_ns(CLOCK_BOOTTIME))) request_stop(*reason);
            }
            if (stop_reason.load() >= 0) {
                // User stop drains only already launched bounded workers. Lease,
                // signal and protocol failures retain the short emergency exit.
                const int ticks=stop_reason.load()==static_cast<int>(ExitReason::user_stop)?50:5;
                for (int i = 0; i < ticks && !done.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (!done.load()) _exit(10 + stop_reason.load());
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    std::uint64_t sequence = 1;
    bool output_ok = true;
    try {
        output_ok = write_message(Kind::hello, sequence, hello(*options));
        if (!output_ok) request_stop(ExitReason::output_stalled);
        std::vector<std::uint8_t> input;
        input.reserve(header_size + 80);
        SamplingSchedule schedule(options->metrics,options->period_ms,start,options->probe?0U:options->initial_baseline_ms);
        TerminalReadPlan terminal_plan(options->metrics);
        SourceWorkers workers(*options);bool probe_started=false;Sample probe_sample{};probe_sample.pid=options->pid;probe_sample.start_ticks=options->start_ticks;probe_sample.selected_mask=options->metrics;
        while (stop_reason.load() < 0) {
            const auto now = now_ns(CLOCK_BOOTTIME);
            // Check deadlines before collecting, including after device resume.
            {
                std::lock_guard lock(lease_mutex);
                if (auto reason = lease.expired(now)) request_stop(*reason);
            }
            if (stop_reason.load() >= 0) break;
            if ((!options->probe||!probe_started)&&now >= schedule.next_deadline()) {
                workers.launch(schedule.take_due(now),now);probe_started=true;
            }
            for(auto&sample:workers.ready(now)){
                terminal_plan.observe(sample);
                if(options->probe){for(auto&field:sample.fields){auto found=std::find_if(probe_sample.fields.begin(),probe_sample.fields.end(),[&](const Field&v){return v.tag==field.tag;});if(found==probe_sample.fields.end())probe_sample.fields.push_back(std::move(field));else if(field.tag!=5||field.status!=Status::valid)*found=std::move(field);}}
                else if(!write_message(Kind::sample,sequence,encode_sample(sample))){output_ok=false;request_stop(ExitReason::output_stalled);break;}
            }
            if(options->probe&&probe_started&&workers.empty()){
                probe_sample.boottime_ns=now_ns(CLOCK_BOOTTIME);probe_sample.monotonic_ns=now_ns(CLOCK_MONOTONIC);
                std::sort(probe_sample.fields.begin(),probe_sample.fields.end(),[](const Field&a,const Field&b){return a.tag<b.tag;});
                output_ok=write_message(Kind::sample,sequence,encode_sample(probe_sample));request_stop(output_ok?ExitReason::probe_complete:ExitReason::output_stalled);break;
            }
            std::vector<pollfd> fds{{STDIN_FILENO,POLLIN,0}};
            auto deadline=workers.poll_set(fds,options->probe?UINT64_MAX:schedule.next_deadline());
            auto at=now_ns(CLOCK_BOOTTIME);
            auto timeout=std::min<uint64_t>(50,deadline<=at?0:(deadline-at)/1000000+1);
            const auto poll_result=poll(fds.data(),fds.size(),static_cast<int>(timeout));
            const auto& fd=fds.front();
            if (poll_result < 0) { if (errno != EINTR) request_stop(ExitReason::bad_control); continue; }
            if (!poll_result) continue;
            if (fd.revents & (POLLERR | POLLNVAL)) { request_stop(ExitReason::input_eof); continue; }
            if (fd.revents & (POLLIN | POLLHUP)) {
                // Read one bounded chunk; parse immediately, never queue controls.
                std::uint8_t buffer[112];
                const auto count = read(STDIN_FILENO, buffer, sizeof(buffer));
                if (count == 0) { request_stop(ExitReason::input_eof); continue; }
                if (count < 0) {
                    if (errno != EINTR && errno != EAGAIN) request_stop(ExitReason::bad_control);
                    continue;
                }
                input.insert(input.end(), buffer, buffer + count);
                while (input.size() >= header_size) {
                    auto header = decode_header(input);
                    if (!header || header->payload_size > 116 ||
                        (header->kind != Kind::lease && header->kind != Kind::stop && header->kind != Kind::finalize && header->kind != Kind::battery_api)) {
                        request_stop(ExitReason::bad_control); break;
                    }
                    const auto size = header_size + header->payload_size;
                    if (input.size() < size) break;
                    std::lock_guard lock(lease_mutex);
                    if (!lease.apply(*header, std::span(input).subspan(header_size, header->payload_size), now_ns(CLOCK_BOOTTIME))) {
                        request_stop(ExitReason::bad_control); break;
                    }
                    if(header->kind==Kind::battery_api){auto payload=std::span(input).subspan(header_size,header->payload_size);workers.battery_api(read_u32(payload),std::string(payload.begin()+4,payload.begin()+36));}
                    if (header->kind == Kind::stop || header->kind == Kind::finalize) request_stop(ExitReason::user_stop);
                    input.erase(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(size));
                }
                if (input.size() > header_size + 116) request_stop(ExitReason::bad_control);
            }
        }
        if(output_ok&&stop_reason.load()==static_cast<int>(ExitReason::user_stop)){
            const auto drain_until=now_ns(CLOCK_BOOTTIME)+2000000000ULL;
            {std::lock_guard lock(lease_mutex);terminal_plan.request(lease.terminal_mono_ns());}
            // Ordinary stop only drains. Finalize may launch one bounded final
            // read per cumulative source after its conservative device target.
            while((!workers.empty()||terminal_plan.pending())&&now_ns(CLOCK_BOOTTIME)<=drain_until){
                for(auto&sample:workers.ready(now_ns(CLOCK_BOOTTIME))){
                    terminal_plan.observe(sample);
                    if(!write_message(sample.terminal_read?Kind::terminal_sample:Kind::sample,sequence,encode_sample(sample),true)){output_ok=false;break;}
                }
                if(!output_ok)break;
                auto due=terminal_plan.needed(now_ns(CLOCK_MONOTONIC));
                // Leave a full worker deadline inside the overall stop budget.
                if(due&&now_ns(CLOCK_BOOTTIME)+500000000ULL<=drain_until)terminal_plan.launched(workers.launch(due,now_ns(CLOCK_BOOTTIME),true));
                if(!workers.empty()||terminal_plan.pending())std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        if (output_ok) {
            std::vector<std::uint8_t> terminal;
            append_u64(terminal, now_ns(CLOCK_BOOTTIME));
            append_u32(terminal, static_cast<std::uint32_t>(stop_reason.load()));
            append_u32(terminal, 0);
            write_message(Kind::exit, sequence, terminal, true);
        }
    } catch (const std::exception& exception) {
        std::cerr << "perfcat-helper: " << exception.what() << '\n';
        request_stop(ExitReason::bad_control);
    }
    done = true;
    watchdog.join();
    const auto reason = stop_reason.load();
    return reason == static_cast<int>(ExitReason::user_stop) || reason == static_cast<int>(ExitReason::probe_complete) ? 0 : 10 + reason;
}
