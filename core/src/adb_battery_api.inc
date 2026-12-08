json Adb::battery_api(const std::string&serial,const fs::path&apk,bool install,const std::shared_ptr<std::atomic_bool>&cancel)const{
 validate_token(serial);if(!fs::is_regular_file(apk))throw Error("battery_api_missing","辅助 APK 未随此构建提供，请修复安装");
 auto expected=sha256_file(apk);
 if(install){
  Process process(executable(),{"-s",serial,"install","-r",utf8_path(apk)});process.close_input();
  std::vector<uint8_t> bytes;std::string output;auto deadline=host_now_ns()+60000000000ULL;
  for(;;){if(cancel&&*cancel){process.terminate();throw Error("cancelled","已取消安装请求，请重新检查手机上的安装状态");}if(host_now_ns()>deadline){process.terminate();throw Error("battery_api_timeout","辅助 APK 安装超时，请检查手机安装提示");}
   if(process.read(bytes,25)){if(output.size()+bytes.size()>65536)throw Error("battery_api_output","安装响应超限");output.append(bytes.begin(),bytes.end());}else if(process.exited())break;
  }
  if(process.exit_code()!=0||output.find("Success")==std::string::npos)throw Error("battery_api_install","安装未完成；请检查手机安装限制或已有 APK 签名/版本，不会自动卸载已有包");
 }
 check();cost("adb_host_processes");cost("adb_requests");auto query_begin=host_now_ns();auto query=run_process(executable(),{"-s",serial,"shell","pm","path","com.perfcat.battery"},3000,4*1024*1024,[this]{return cancelled();});cost("adb_duration_ns",host_now_ns()-query_begin);cost("adb_response_bytes",query.out.size()+query.err.size());check();
 if(query.timed_out)throw Error("battery_api_timeout","检查辅助 APK 超时");
 if(query.exit_code!=0&&(!trim(query.err).empty()||!trim(query.out).empty()))throw Error("battery_api_status","无法检查辅助 APK，请确认设备已连接并授权");
 auto paths=trim(query.out);
 if(paths.empty())return {{"installed",false},{"compatible",false},{"message","未安装辅助 APK；免 APK 采集仍可独立使用"}};
 if(!paths.starts_with("package:"))throw Error("battery_api_path","无法核验辅助 APK 路径");
 auto path=paths.substr(8);if(!path.starts_with("/data/app/")||!std::regex_match(path,std::regex("[A-Za-z0-9/_.=+~-]+")))throw Error("battery_api_path","辅助 APK 安装路径无法安全核验");
 auto hash=trim(shell(serial,{"sha256sum",path},3000));bool compatible=hash.starts_with(expected+" ");
 return {{"installed",true},{"compatible",compatible},{"apk_sha256",expected},{"contract","perfcat-battery-api-v1"},{"message",compatible?"辅助 APK 已验证；重新检查能力后按来源需要使用":"已安装 APK 与当前构建不匹配，免 APK 路径继续可用；可安装本构建版本"}};
}
