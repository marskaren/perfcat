// Only argument-vector process launches; pairing secrets are sent on stdin.
json Adb::wireless(const std::string&operation,const json&payload,const std::shared_ptr<std::atomic_bool>&cancel)const{
 std::vector<std::string> args;std::string endpoint,secret;
 if(operation=="discover_wireless_devices")args={"mdns","services"};
 else if(operation=="enable_wireless_tcp"){
  auto serial=payload.at("serial").get<std::string>();validate_token(serial);
  if(serial.find(':')!=std::string::npos||serial.find("._tcp")!=std::string::npos)throw Error("usb_required","请先选择 USB 授权设备");
  auto port=payload.value("port",5555);if(port<1||port>65535)throw Error("invalid_endpoint","端口必须为 1–65535");
  args={"-s",serial,"tcpip",std::to_string(port)};
 }else{
  endpoint=wireless_endpoint(payload.at("endpoint").get<std::string>());
  if(operation=="pair_device"){
   secret=payload.at("pairing_code").get<std::string>();if(secret.size()!=6||!std::all_of(secret.begin(),secret.end(),[](char c){return c>='0'&&c<='9';}))throw Error("invalid_pairing_code","请输入手机显示的 6 位配对码");args={"pair",endpoint};
  }else if(operation=="connect_device")args={"connect",endpoint};
  else if(operation=="disconnect_device")args={"disconnect",endpoint};
  else throw Error("invalid_wireless_operation","未知无线连接操作");
 }
 if(cancel&&*cancel)throw Error("cancelled","无线操作已取消");
 Process process(executable(),with_endpoint_args(args));if(!secret.empty()){secret+='\n';if(!process.write(std::vector<uint8_t>(secret.begin(),secret.end())))throw Error("pair_failed","无法发送配对码");std::fill(secret.begin(),secret.end(),'\0');}process.close_input();
 std::string output;std::vector<uint8_t>bytes;auto until=host_now_ns()+20000000000ULL;
 for(;;){if(cancel&&*cancel){process.terminate();throw Error("cancelled","无线操作已取消；已完成的系统配对可在手机无线调试设置中管理");}
  if(host_now_ns()>until){process.terminate();throw Error("wireless_timeout","无线操作超时，请检查网络、手机调试页面和端口");}
  if(process.read(bytes,25)){if(output.size()+bytes.size()>65536)throw Error("wireless_output_limit","无线响应超过限制");output.append(bytes.begin(),bytes.end());}else if(process.exited())break;
 }
 // Do not retain adb output from pairing: it may echo the secret.
 if(process.exit_code()!=0)throw Error("wireless_failed",operation=="pair_device"?"配对失败，请检查配对码、端口和有效期":"无线操作失败，请检查网络和设备授权");
 if(operation=="discover_wireless_devices")return wireless_services(output);
 if(operation=="pair_device"){if(output.find("Successfully paired")==std::string::npos)throw Error("pair_failed","配对未成功，请重新打开配对页面");return {{"paired",true},{"connected",false},{"message","配对成功，请使用无线调试主页面的连接端口连接"}};}
 if(operation=="connect_device"){
  bool found=false;auto listed=devices();for(const auto&d:listed.at("devices"))if(d.at("serial")==endpoint&&d.at("state")=="device")found=true;
  if(!found)throw Error("connect_failed","尚未建立可用 ADB 连接；配对端口与连接端口通常不同");
  auto id=identity(endpoint);return {{"connected",true},{"serial",endpoint},{"identity",id},{"message","设备已连接，请选择应用并检查采集能力"}};
 }
 if(operation=="enable_wireless_tcp"&&output.find("restarting in TCP mode")==std::string::npos)throw Error("tcpip_failed","设备未确认开启 TCP 调试");
 return {{"completed",true},{"message",operation=="disconnect_device"?"已断开指定无线连接":"TCP 调试已开启，请输入手机局域网地址连接"}};
}
json Adb::identity(const std::string&serial)const{
 auto output=shell(serial,{"sh","-c","'cat /proc/sys/kernel/random/boot_id; getprop ro.serialno; getprop ro.build.fingerprint'"},1500);
 std::istringstream lines(output);std::string boot,hardware,build;std::getline(lines,boot);std::getline(lines,hardware);std::getline(lines,build);boot=trim(boot);hardware=trim(hardware);
 if(!std::regex_match(boot,std::regex("[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}")))throw Error("device_identity","无法确认设备启动身份");
 return {{"boot_id",boot},{"hardware_serial",hardware},{"build_fingerprint",trim(build)}};
}
json Adb::logical_devices()const{
 auto listed=devices();json logical=json::array();
 for(auto d:listed.at("devices")){
  json id;try{if(d.at("state")=="device")id=identity(d.at("serial"));}catch(const Error&){}
  auto found=logical.end();if(id.is_object())found=std::find_if(logical.begin(),logical.end(),[&](const json&x){return x.contains("identity")&&same_device(x.at("identity"),id);});
  auto transport=d;transport.erase("transports");
  if(found==logical.end()){d["transports"]=json::array({transport});if(id.is_object())d["identity"]=id;logical.push_back(d);}
  else (*found)["transports"].push_back(transport);
 }
 return {{"devices",logical}};
}
json Adb::recover_target(const json&previous)const{
 const bool wifi=previous.value("transport",std::string())=="wifi";
 // Retry the previously authorized endpoint only; another device at this IP
 // is never used until its hardware/boot identity has matched below.
 if(wifi)try{auto endpoint=wireless_endpoint(previous.at("serial"));command({"connect",endpoint},2500);}catch(const Error&){}
 auto listed=devices();std::vector<std::string>candidates;
 for(const auto&device:listed.at("devices"))if(device.at("state")=="device"&&(device.value("transport","")=="wifi")==wifi)candidates.push_back(device.at("serial"));
 // Discovery is bounded. Never connect an arbitrary unpaired host or scan the LAN.
 if(wifi&&(candidates.empty()||std::find(candidates.begin(),candidates.end(),previous.value("serial",""))==candidates.end())){
  try{auto discovery=wireless_services(command({"mdns","services"},2000));size_t attempts=0;
   for(const auto&service:discovery.at("services")){if(service.value("pairing",false)||attempts++>=4)continue;auto endpoint=service.at("endpoint").get<std::string>();
    // TLS accepts only a previously paired server certificate. Identity must
    // still match; never probe arbitrary legacy TCP services.
    if(service.value("service","")!="_adb-tls-connect._tcp")continue;
    if(std::find(candidates.begin(),candidates.end(),endpoint)==candidates.end()){
     try{command({"connect",endpoint},1500);}catch(const Error&){}
     auto refreshed=devices();for(const auto&d:refreshed.at("devices"))if(d.at("serial")==endpoint&&d.at("state")=="device")candidates.push_back(endpoint);
    }
   }
  }catch(const Error&){}
 }
 for(const auto&serial:candidates){try{auto observed=identity(serial);if(!same_device(previous,observed))continue;auto current=target(serial,previous.at("package"),false,previous.value("pinned_pid",""));if(previous.contains("pinned_pid")&&current.value("process_alive",false)&&(current["uid"]!=previous.at("uid")||current["process_start_ticks"]!=previous.at("process_start_ticks")))continue;return current;}catch(const Error&){} }
 throw Error("device_disconnected","原设备尚未恢复已授权连接，继续保留采集缺口");
}
