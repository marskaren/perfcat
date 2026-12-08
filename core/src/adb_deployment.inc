// Components are immutable by content hash; per-source run links retain the
// existing task ownership and cleanup contract. Session cleanup never removes
// the shared component, including when another Core process uses it.
namespace {
std::shared_ptr<std::timed_mutex> deployment_mutex(const std::string&key){
 static std::mutex mutex;static std::map<std::string,std::weak_ptr<std::timed_mutex>> locks;
 std::lock_guard guard(mutex);auto value=locks[key].lock();
 if(!value){value=std::make_shared<std::timed_mutex>();locks[key]=value;}return value;
}
}
std::string Adb::component_hash(const fs::path& helper)const{
 if(!task_||!task_->local_hashes)return sha256_file(helper);
 auto cache=task_->local_hashes;std::lock_guard guard(cache->mutex);
 auto& local=cache->entries[helper];auto size=fs::file_size(helper);auto modified=fs::last_write_time(helper);
 if(local.hash.empty()||local.size!=size||local.modified!=modified)local={sha256_file(helper),size,modified};
 return local.hash;
}
std::string Adb::deploy(const std::string&serial,const std::string&session,const fs::path&helper,const std::string&boot)const{
 validate_token(serial);validate_token(session);check();
 if(!fs::is_regular_file(helper))throw Error("helper_missing","手机采集组件缺失，请修复安装");
 const std::string hash=component_hash(helper),base="/data/local/tmp/perfcat/",component=base+"components/"+hash;
 auto run=base+"v1/"+session,path=run+"/perfcat-helper";
 auto mutex=deployment_mutex(utf8_path(exe_)+"/"+serial+"/"+hash);
 const auto key=utf8_path(exe_)+"/"+serial+"/"+boot+"/"+hash;
 const auto boot_key=utf8_path(exe_)+"/"+serial+"/"+boot;
 auto cache=task_?task_->deployment:std::make_shared<DeploymentCache>();
 const std::string fingerprint="stat -c '%i:%s:%Y:%Z' ";
 const auto stat=fingerprint+component,image=component+".verified";
 const auto validate_stamp=[](const std::string& value){
  static const std::regex format("^[0-9]+:[0-9]+:[0-9]+:[0-9]+$");
  if(!value.empty()&&!std::regex_match(value,format))throw Error("helper_stat","无法验证组件文件身份");
  return value;
 };
 for(unsigned attempt=0;attempt<2;++attempt){
  std::string stamp;
  {
   std::unique_lock<std::timed_mutex> guard(*mutex,std::defer_lock);
   while(!guard.try_lock_for(std::chrono::milliseconds(20)))check();
   check();
   if(!boot.empty()){std::lock_guard lock(cache->mutex);stamp=cache->verified_components[key];}
   if(stamp.empty()){
    stage("component","checking");
    // The numeric times have second resolution. Keep an independently verified
    // execution image so an in-place, same-size rewrite cannot pass a cache hit.
    auto checked_stamp=[&](const std::string& file){
     auto scratch=image+"_"+unique_id();
     auto script="before=$("+fingerprint+file+") && cp "+file+" "+scratch+" && chmod 500 "+scratch+
      " && digest=$(sha256sum "+scratch+") && test \"${digest%% *}\" = "+hash+
      " && test \"$before\" = \"$("+fingerprint+file+")\" && mv -f "+scratch+" "+image+" && echo \"$before\"";
     return validate_stamp(trim(shell(serial,{"("+script+") 2>/dev/null || rm -f "+scratch})));
    };
    const auto verify_begin=host_now_ns();
    stamp=checked_stamp(component);
    cost("deploy_verify_count");cost("deploy_verify_ns",host_now_ns()-verify_begin);
    if(stamp.empty()){
     const auto publish_begin=host_now_ns();
     auto temporary=base+"components/.upload_"+unique_id();
     try{
      shell(serial,{"mkdir","-p",base+"components"});check();cost("component_pushes");cost("component_push_bytes",fs::file_size(helper));
      command({"-s",serial,"push",utf8_path(helper),temporary},10000);
      stamp=checked_stamp(temporary);if(stamp.empty())throw Error("helper_hash","手机采集组件校验失败");
      stamp=validate_stamp(trim(shell(serial,{"chmod 500 "+temporary+" && mv -f "+temporary+" "+component+" && "+stat})));
      if(stamp.empty())throw Error("helper_stat","发布后无法核实组件身份");
      cost("deploy_publish_count");cost("deploy_publish_ns",host_now_ns()-publish_begin);
      stage("component","published");
     }catch(...){try{scoped({}).shell(serial,{"rm","-f",temporary},1000);}catch(...){}throw;}
    }else {cost("component_cache_hits");stage("component","cached");}
    if(!boot.empty()){std::lock_guard lock(cache->mutex);cache->verified_components[key]=stamp;}
   }else cost("component_cache_hits");
  }
  bool skip_hardlink=false;
  if(!boot.empty()){std::lock_guard lock(cache->mutex);auto it=cache->hardlink_denied.find(boot_key);skip_hardlink=it!=cache->hardlink_denied.end()&&it->second;}
  auto temp=path+"_"+unique_id();
  const std::string place=skip_hardlink
   ? "(cp "+image+" "+temp+" && chmod 500 "+temp+" && echo copied:cached)"
   : "(ln_err=$(ln "+image+" "+temp+" 2>&1) && echo linked || (cp "+image+" "+temp+" && chmod 500 "+temp+" && case \"$ln_err\" in *'Permission denied'*|*'Operation not permitted'*|*'Cross-device'*|*'Not supported'*|*'Function not implemented'*) echo copied:perm_denied;; *) echo copied:transient;; esac))";
  auto script="test \"$(" + stat + ")\" = \""+stamp+"\" && mkdir -p "+run+" && "+place+" && cmp -s "+component+" "+temp+" && test \"$(" + stat + ")\" = \""+stamp+"\" && mv -f "+temp+" "+path+" || { rm -f "+temp+"; exit 1; }";
  try{
   const auto run_begin=host_now_ns();
   auto linked=shell(serial,{script});
   cost("deploy_run_image_count");cost("deploy_run_image_ns",host_now_ns()-run_begin);
   const bool was_linked=linked.find("linked")!=std::string::npos;
   if(linked.find("copied:perm_denied")!=std::string::npos&&!skip_hardlink&&!boot.empty()){std::lock_guard lock(cache->mutex);cache->hardlink_denied[boot_key]=true;}
   cost(was_linked?"component_run_links":"component_run_copies");return path;
  }catch(...){
   {std::lock_guard lock(cache->mutex);if(cache->verified_components[key]==stamp)cache->verified_components.erase(key);}
   if(attempt||cancelled()){
    try{scoped({}).shell(serial,{"rm -f "+temp+"; rmdir "+run+" 2>/dev/null || true"},1000);}catch(...){}
    throw;
   }
  }
 }
 throw Error("helper_missing","运行目录部署失败");
}
