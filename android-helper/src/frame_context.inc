// A bounded one-shot transport of raw evidence. Core owns identity, layer
// selection, applicability and continuity; this process computes no metrics.
void frame_context_emergency(int) {
    if (getpgrp() == getpid()) kill(0, SIGKILL);
    _exit(124);
}
int collect_frame_context(const FrameContextOptions& options) {
    // Children inherit this new group. Never signal an ADB shell's group.
    if (setpgid(0, 0) != 0 && getpgrp() != getpid()) return 3;
    for (int sig : {SIGALRM, SIGTERM, SIGINT, SIGHUP, SIGPIPE}) signal(sig, frame_context_emergency);
    alarm(3);
    const auto deadline = now_ns(CLOCK_BOOTTIME) + 3'000'000'000ULL;
    const auto clock_text = [] { return std::to_string(now_ns(CLOCK_BOOTTIME)) + " " + std::to_string(now_ns(CLOCK_MONOTONIC)) + "\n"; };
    const auto before = clock_text();
    auto process = options.latency_only ? ReadResult{Status::missing, {}} : read_file("/proc/" + std::to_string(options.pid) + "/stat", 16384);
    if (process.status == Status::missing) process.data = "No such file or directory\n";
    struct Query { std::string name; std::vector<std::string> args; ReadResult result{Status::io_error, {}}; };
    std::vector<Query> queries;
    const auto add = [&](std::string name, std::vector<std::string> args) {
        args.insert(args.begin(), {"/system/bin/dumpsys", "-t", "1"});
        queries.push_back({std::move(name), std::move(args), {Status::io_error, {}}});
    };
    for(auto&[name,args]:frame_context_commands(options))add(std::move(name),std::move(args));
    std::atomic<std::size_t> next{0};
    std::atomic<unsigned> active{0}, peak{0};
    const auto run = [&] {
        for (;;) {
            const auto index = next.fetch_add(1);
            if (index >= queries.size()) return;
            const auto count = active.fetch_add(1) + 1;
            auto previous = peak.load();
            while (previous < count && !peak.compare_exchange_weak(previous, count)) {}
            queries[index].result = source_command(queries[index].args, 1200, 1024 * 1024, true);
            active.fetch_sub(1);
        }
    };
    // Exactly three runners; no detached tasks or unbounded async launches.
    if (queries.size() == 1) run();
    else { std::thread first(run), second(run); run(); first.join(); second.join(); }
    const auto after = clock_text();
    std::string output;
    const auto append = [&](const std::string& name, const std::string& data, Status status) {
        output += options.token + ":" + name + "\n" + data + "\n" + options.token + ":end:" + name + ":" + (status == Status::valid ? "0" : "1") + "\n";
    };
    append("contract", "perfcat-frame-context-v1", Status::valid);
    append("cost", std::to_string(queries.size()) + " " + std::to_string(peak.load()), Status::valid);
    append("clock_before", before, Status::valid);
    for (const auto& query : queries) append(query.name, query.result.data, query.result.status);
    if (!options.latency_only) append("process", process.data, process.status);
    append("clock_after", after, Status::valid);
    if (output.size() > 4 * 1024 * 1024) return 4;
    const auto flags = fcntl(STDOUT_FILENO, F_GETFL);
    if (flags < 0 || fcntl(STDOUT_FILENO, F_SETFL, flags | O_NONBLOCK) < 0) return 3;
    std::size_t offset = 0;
    while (offset < output.size()) {
        if (now_ns(CLOCK_BOOTTIME) >= deadline) frame_context_emergency(SIGALRM);
        const auto count = write(STDOUT_FILENO, output.data() + offset, output.size() - offset);
        if (count > 0) { offset += count; continue; }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { pollfd fd{STDOUT_FILENO, POLLOUT, 0}; poll(&fd, 1, 10); continue; }
        return 15;
    }
    alarm(0);
    return 0;
}
