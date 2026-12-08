// Raw observations only. Unit conversion, source selection and integration live
// in Core. SourceWorkers imposes a process-group deadline on these commands.
ReadResult source_command(const std::vector<std::string>&command,uint64_t timeout_ms=200,std::size_t output_limit=32768,bool detach_input=false,bool* exited=nullptr){
 if(exited)*exited=false;
 auto time=read_begin();int fds[2];if(pipe2(fds,O_CLOEXEC))return {Status::io_error,{}};
 posix_spawn_file_actions_t actions;posix_spawn_file_actions_init(&actions);posix_spawn_file_actions_adddup2(&actions,fds[1],STDOUT_FILENO);posix_spawn_file_actions_adddup2(&actions,fds[1],STDERR_FILENO);posix_spawn_file_actions_addclose(&actions,fds[0]);
 if(detach_input)posix_spawn_file_actions_addopen(&actions,STDIN_FILENO,"/dev/null",O_RDONLY,0);
 auto owned=command;std::vector<char*>args;for(auto&arg:owned)args.push_back(arg.data());args.push_back(nullptr);pid_t pid{};
 int error=posix_spawn(&pid,args[0],&actions,nullptr,args.data(),environ);posix_spawn_file_actions_destroy(&actions);close(fds[1]);
 ReadResult result{Status::io_error,{}};
 if(!error){char buffer[4096];bool done=false;auto until=now_ns(CLOCK_BOOTTIME)+timeout_ms*1000000ULL;
  for(;;){if(now_ns(CLOCK_BOOTTIME)>=until)break;pollfd fd{fds[0],POLLIN,0};int ready=poll(&fd,1,10);if(ready<0){if(errno==EINTR)continue;break;}if(!ready)continue;auto n=read(fds[0],buffer,sizeof(buffer));if(!n){done=true;break;}if(n<0){if(errno==EINTR)continue;break;}if(result.data.size()+n>output_limit)break;result.data.append(buffer,n);}if(!done)kill(pid,SIGKILL);int status{};while(waitpid(pid,&status,0)<0&&errno==EINTR){}if(exited)*exited=done&&WIFEXITED(status);if(done&&WIFEXITED(status)&&WEXITSTATUS(status)==0)result.status=Status::valid;
 }
 close(fds[0]);read_end(time);result.time=time;return result;
}
ReadResult api_sample(uint32_t port,const std::string&token){
 auto timing=read_begin();ReadResult result{Status::io_error,{}};if(!port||port>65535||token.size()!=32)return result;
 int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);if(fd<0)return result;
 sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 int connected=connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address));
 if(connected!=0&&errno==EINPROGRESS){pollfd wait{fd,POLLOUT,0};if(poll(&wait,1,50)>0){int error{};socklen_t n=sizeof(error);if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&n)==0&&error==0)connected=0;}}
 if(connected==0&&send(fd,token.data(),token.size(),MSG_NOSIGNAL)==static_cast<ssize_t>(token.size())){
  auto until=now_ns(CLOCK_BOOTTIME)+100000000ULL;char bytes[2048];
  while(now_ns(CLOCK_BOOTTIME)<until){pollfd wait{fd,POLLIN,0};if(poll(&wait,1,10)<=0)continue;auto n=recv(fd,bytes,sizeof(bytes),0);if(n<=0)break;if(result.data.size()+n>8192)break;result.data.append(bytes,n);if(result.data.ends_with('\n')){result.status=Status::valid;break;}}
 }
 close(fd);read_end(timing);result.time=timing;return result;
}
Field power_field(bool api_enabled,unsigned fields,bool context,bool compact,uint32_t api_port,const std::string&api_token,bool skip_current_command){
 auto timing=read_begin();nlohmann::json payload={{"schema",1},{"sysfs",nlohmann::json::object()},{"read_begin_ns",std::to_string(timing.mono_begin)}};
 for(const char*name:{"type","status","capacity","temp","voltage_now","current_now","current_avg","charge_now","charge_counter","energy_now"}){
  if((compact||!fields)&&!needs_power_sysfs(name,fields,context))continue;
  auto value=read_file(std::string("/sys/class/power_supply/battery/")+name,256);
  payload["sysfs"][name]={{"raw",value.data},{"status",static_cast<int>(value.status)},{"mono_begin_ns",std::to_string(value.time.mono_begin)},{"mono_end_ns",std::to_string(value.time.mono_end)},{"boot_begin_ns",std::to_string(value.time.boot_begin)},{"boot_end_ns",std::to_string(value.time.boot_end)}};
 }
 auto battery_state=source_command({"/system/bin/dumpsys","battery"});payload["battery_dump"]=battery_state.data;payload["battery_dump_status"]=static_cast<int>(battery_state.status);
 if(!skip_current_command&&(fields&current)&&payload["sysfs"]["current_now"].value("status",1)!=0){bool exited=false;auto current=source_command({"/system/bin/cmd","battery","get","-f","current_now"},200,32768,false,&exited);payload["current_command_unsupported"]=unsupported_current_command(exited,current.data);
 payload["current_command"]=current.data;payload["current_command_status"]=static_cast<int>(current.status);}
 if(api_enabled){auto api=api_sample(api_port,api_token);payload["api_response"]=api.data;payload["api_status"]=static_cast<int>(api.status);
  auto parsed=nlohmann::json::parse(api.data,nullptr,false);if(api.status==Status::valid&&!parsed.is_discarded()&&parsed.is_object())payload["api"]=std::move(parsed);
 }
 if(compact)payload["battery_context_due"]=context;
 payload["source_costs"]={{"sysfs_reads",payload["sysfs"].size()},{"dumpsys_battery",1},{"current_command",payload.contains("current_command")?1:0},{"api_reads",api_enabled?1:0}};
 payload["observation_id"]=std::to_string(timing.boot_begin)+"/"+std::to_string(timing.mono_begin);
 read_end(timing);payload["read_end_ns"]=std::to_string(timing.mono_end);auto text=payload.dump();auto result=field(14,Status::valid,timing);result.value.assign(text.begin(),text.end());return result;
}
Field thermal_field(){
 auto timing=read_begin();auto raw=source_command({"/system/bin/dumpsys","thermalservice"},650,262144,true);read_end(timing);
 auto text=thermal_payload(raw.data,raw.status);auto result=field(15,Status::valid,timing);result.value.assign(text.begin(),text.end());return result;
}
