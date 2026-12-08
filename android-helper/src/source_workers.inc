// Included by main.cpp. The supervisor never reads a potentially blocking
// source itself. Each source has one bounded subprocess and no backlog.
namespace {
class SourceWorkers {
    struct Job { std::uint32_t mask; pid_t pid; int fd; std::uint64_t start,deadline; std::vector<std::uint8_t> bytes; bool terminal{}; };
    Options options_;
    std::vector<Job> jobs_;
    std::vector<std::pair<pid_t,std::uint32_t>> retiring_;
    void dispose(Job&job){
        if(job.pid>0){kill(-job.pid,SIGKILL);int status{};if(waitpid(job.pid,&status,WNOHANG)==0)retiring_.push_back({job.pid,job.mask});}
        if(job.fd>=0)close(job.fd);
    }
    Sample failed(const Job&job)const{
        Sample s{};s.pid=options_.pid;s.start_ticks=options_.start_ticks;s.selected_mask=job.mask;
        s.monotonic_ns=now_ns(CLOCK_MONOTONIC);s.boottime_ns=now_ns(CLOCK_BOOTTIME);
        auto add=[&](int tag){s.fields.push_back(field(tag,Status::io_error,{s.boottime_ns,s.monotonic_ns,s.boottime_ns,s.monotonic_ns}));};
        if(job.mask&app_cpu)add(1);if(job.mask&(app_cpu|system_cpu)){add(2);add(4);}
        if(job.mask&app_rss)add(3);if(job.mask&(app_cpu|app_rss|app_pss))add(5);
        if(job.mask&battery){if(!options_.compact_battery){add(6);add(7);add(8);}add(16);}if(job.mask&cpu_frequency)add(9);if(job.mask&system_network)add(10);if(job.mask&app_pss)add(11);if(job.mask&battery_power)add(14);if(job.mask&thermal)add(15);
        return s;
    }
public:
    explicit SourceWorkers(const Options&options):options_(options){}
    ~SourceWorkers(){for(auto&job:jobs_)dispose(job);for(auto&[pid,mask]:retiring_){kill(-pid,SIGKILL);waitpid(pid,nullptr,WNOHANG);}}
    bool empty()const{return jobs_.empty();}
    uint64_t poll_set(std::vector<pollfd>& fds,uint64_t deadline)const{
        for(const auto& job:jobs_){if(job.fd>=0)fds.push_back({job.fd,POLLIN,0});deadline=std::min(deadline,job.deadline);}
        return deadline;
    }
    void battery_api(uint32_t port,std::string token){options_.api_enabled=true;options_.api_port=port;options_.api_token=std::move(token);}
    std::uint32_t launch(std::uint32_t due,std::uint64_t now,bool terminal=false){
        std::uint32_t launched{};
        for(auto mask:{due&(app_cpu|system_cpu),due&app_rss,due&(battery|battery_power),due&cpu_frequency,due&system_network,due&app_pss,due&thermal}){
            const auto physical_mask=(mask&(battery|battery_power))?mask|battery|battery_power:mask;
            if(!mask||std::any_of(jobs_.begin(),jobs_.end(),[&](const Job&j){return (j.mask&physical_mask)!=0;})||std::any_of(retiring_.begin(),retiring_.end(),[&](const auto&j){return (j.second&physical_mask)!=0;}))continue;
            std::string csv;for(auto [bit,name]:std::vector<std::pair<unsigned,const char*>>{{app_cpu,"app_cpu"},{system_cpu,"system_cpu"},{app_rss,"app_rss"},{battery,"battery"},{cpu_frequency,"cpu_frequency"},{system_network,"system_network"},{app_pss,"app_pss"},{battery_power,"battery_power"},{thermal,"thermal"}})if(mask&bit){if(!csv.empty())csv+=',';csv+=name;}
            char executable[4096];auto length=readlink("/proc/self/exe",executable,sizeof(executable));
            std::string executable_path=length>0?std::string(executable,static_cast<std::size_t>(length)):"/proc/self/exe";
            std::vector<std::string> owned={executable_path,"--collect-once","--session",options_.session,"--package",options_.package,"--pid",std::to_string(options_.pid),"--start-ticks",std::to_string(options_.start_ticks),"--metrics",csv,"--period-ms",std::to_string(options_.period_ms)};
            if(options_.skip_current_command)owned.push_back("--skip-current-command");
            if(options_.compact_battery){owned.push_back("--power-fields");owned.push_back(std::to_string(options_.power_fields_mask));}
            if(options_.api_enabled){owned.push_back("--battery-api");owned.push_back("--battery-api-port");owned.push_back(std::to_string(options_.api_port));owned.push_back("--battery-api-token");owned.push_back(options_.api_token);}
            std::vector<char*> args;for(auto&word:owned)args.push_back(word.data());args.push_back(nullptr);
            Job job{mask,0,-1,now,now+((mask&app_pss)?2000000000ULL:(mask&(battery_power|thermal))?750000000ULL:500000000ULL),{},terminal};
            int fds[2];if(pipe2(fds,O_CLOEXEC)==0){
                posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);posix_spawn_file_actions_adddup2(&actions,fds[1],STDOUT_FILENO);posix_spawn_file_actions_addclose(&actions,fds[0]);
                // Workers do not consume the supervisor's control stream.
                posix_spawn_file_actions_addopen(&actions,STDIN_FILENO,"/dev/null",O_RDONLY,0);
                posix_spawnattr_t attributes;posix_spawnattr_init(&attributes);posix_spawnattr_setflags(&attributes,POSIX_SPAWN_SETPGROUP);posix_spawnattr_setpgroup(&attributes,0);
                auto error=posix_spawn(&job.pid,args[0],&actions,&attributes,args.data(),environ);
                posix_spawnattr_destroy(&attributes);posix_spawn_file_actions_destroy(&actions);close(fds[1]);
                if(error){close(fds[0]);job.pid=0;}else{job.fd=fds[0];fcntl(job.fd,F_SETFL,fcntl(job.fd,F_GETFL)|O_NONBLOCK);}
            }
            jobs_.push_back(std::move(job));launched|=mask;
        }
        return launched;
    }
    std::vector<Sample> ready(std::uint64_t now){
        std::vector<Sample> result;
        for(std::size_t i=0;i<jobs_.size();){
            auto&job=jobs_[i];bool ended=job.fd<0;std::uint8_t bytes[8192];
            if(job.fd>=0)for(;;){auto n=read(job.fd,bytes,sizeof(bytes));if(n>0){job.bytes.insert(job.bytes.end(),bytes,bytes+n);if(job.bytes.size()>header_size+max_payload){ended=true;break;}}else{if(n==0)ended=true;else if(errno==EINTR)continue;else if(errno!=EAGAIN&&errno!=EWOULDBLOCK)ended=true;break;}}
            std::optional<Sample> sample;
            if(job.bytes.size()>=header_size){auto header=decode_header(job.bytes);if(!header||header->kind!=Kind::sample)ended=true;else if(job.bytes.size()>=header_size+header->payload_size){sample=decode_sample(std::span(job.bytes).subspan(header_size,header->payload_size));ended=true;}}
            if(sample)for(const auto& field:sample->fields)if(field.tag==14&&field.status==Status::valid){
                auto observation=nlohmann::json::parse(field.value.begin(),field.value.end(),nullptr,false);
                if(observation.is_object()&&observation.value("current_command_unsupported",false))options_.skip_current_command=true;
            }
            if(ended||now>=job.deadline){auto value=sample?std::move(*sample):failed(job);value.selected_mask=options_.metrics;value.terminal_read=job.terminal;result.push_back(std::move(value));dispose(job);jobs_.erase(jobs_.begin()+i);}else ++i;
        }
        // Reap workers killed on an earlier tick without ever blocking control.
        for(std::size_t i=0;i<retiring_.size();)if(waitpid(retiring_[i].first,nullptr,WNOHANG)!=0)retiring_.erase(retiring_.begin()+i);else ++i;
        return result;
    }
};
}
