#include "perfcat/adb.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdio>
namespace perfcat {
bool adb_wait_bounded(std::function<bool()> work,uint64_t deadline_ns,const std::function<bool()>& cancelled,bool& was_cancelled,bool& was_timeout){
 struct State{std::mutex mu;std::condition_variable cv;bool done=false;bool ok=false;};
 auto st=std::make_shared<State>();
 std::thread([st,work=std::move(work)]()mutable{
  bool res=false;
  try{res=work();}catch(...){res=false;}
  {std::lock_guard lk(st->mu);st->ok=res;st->done=true;}
  st->cv.notify_all();
 }).detach();
 std::unique_lock lk(st->mu);
 while(!st->done){
  if(cancelled&&cancelled()){was_cancelled=true;return false;}
  const auto now=host_now_ns();
  if(now>=deadline_ns){was_timeout=true;return false;}
  const auto step_ms=std::min<uint64_t>(10ULL,(deadline_ns-now+999999ULL)/1000000ULL);
  st->cv.wait_for(lk,std::chrono::milliseconds(std::max<uint64_t>(1ULL,step_ms)),[&]{return st->done;});
 }
 return st->ok;
}
namespace {
bool ensure_winsock(){static const bool initialized=[](){WSADATA w;return WSAStartup(MAKEWORD(2,2),&w)==0;}();return initialized;}
bool contains_ci(const std::string&haystack,const char*needle){
 std::string h(haystack.size(),'\0'),n(needle);
 std::transform(haystack.begin(),haystack.end(),h.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
 std::transform(n.begin(),n.end(),n.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
 return h.find(n)!=std::string::npos;
}
struct SocketGuard {
 SOCKET s=INVALID_SOCKET;
 ~SocketGuard(){if(s!=INVALID_SOCKET){shutdown(s,SD_BOTH);closesocket(s);}}
};
bool wait_sock(SOCKET s,bool writing,uint64_t deadline,const std::function<bool()>&cancelled,bool&was_cancelled,bool&was_timeout){
 while(true){
  if(cancelled&&cancelled()){was_cancelled=true;return false;}
  const auto now=host_now_ns();
  if(now>=deadline){was_timeout=true;return false;}
  const auto rem_us=std::min<uint64_t>(10000ULL,(deadline-now+999ULL)/1000ULL);
  fd_set ready,errset;FD_ZERO(&ready);FD_SET(s,&ready);FD_ZERO(&errset);FD_SET(s,&errset);
  timeval tv{0,static_cast<long>(std::max<uint64_t>(1ULL,rem_us))};
  int r=select(0,writing?nullptr:&ready,writing?&ready:nullptr,&errset,&tv);
  if(r>0)return true;
  if(r<0)return false;
 }
}
bool send_all(SOCKET s,const uint8_t*p,size_t n,uint64_t deadline,const std::function<bool()>&cancelled,bool&was_cancelled,bool&was_timeout){
 while(n){
  if(cancelled&&cancelled()){was_cancelled=true;return false;}
  int k=::send(s,reinterpret_cast<const char*>(p),static_cast<int>(n),0);
  if(k>0){p+=k;n-=static_cast<size_t>(k);continue;}
  if(WSAGetLastError()!=WSAEWOULDBLOCK||!wait_sock(s,true,deadline,cancelled,was_cancelled,was_timeout))return false;
 }
 return true;
}
bool recv_exact(SOCKET s,char*p,size_t n,uint64_t deadline,const std::function<bool()>&cancelled,bool&was_cancelled,bool&was_timeout,bool&was_eof){
 while(n){
  if(cancelled&&cancelled()){was_cancelled=true;return false;}
  int k=recv(s,p,static_cast<int>(n),0);
  if(k>0){p+=k;n-=static_cast<size_t>(k);continue;}
  if(k==0){was_eof=true;return false;}
  if(WSAGetLastError()!=WSAEWOULDBLOCK||!wait_sock(s,false,deadline,cancelled,was_cancelled,was_timeout))return false;
 }
 return true;
}
bool send_service_frame(SOCKET s,const std::string&svc,uint64_t deadline,const std::function<bool()>&cancelled,bool&was_cancelled,bool&was_timeout){
 char header[5];snprintf(header,sizeof header,"%04x",static_cast<unsigned>(svc.size()));
 std::string req(header,4);req+=svc;
 return send_all(s,reinterpret_cast<const uint8_t*>(req.data()),req.size(),deadline,cancelled,was_cancelled,was_timeout);
}
struct ResolvedAddr {
 int family=AF_INET;
 sockaddr_storage addr{};
 int len=0;
};
bool resolve_tcp_bounded(const std::string&host,uint16_t port,uint64_t deadline_ns,const std::function<bool()>&cancelled,ResolvedAddr&out,bool&was_cancelled,bool&was_timeout){
 std::string h=host.empty()?"localhost":host;
 if(h.starts_with('[')&&h.ends_with(']')&&h.size()>2)h=h.substr(1,h.size()-2);
 if(h=="localhost"){
  auto* a=reinterpret_cast<sockaddr_in*>(&out.addr);*a={};a->sin_family=AF_INET;a->sin_port=htons(port);a->sin_addr.s_addr=htonl(INADDR_LOOPBACK);
  out.family=AF_INET;out.len=sizeof(sockaddr_in);return true;
 }
 {
  sockaddr_in a4{};a4.sin_family=AF_INET;a4.sin_port=htons(port);
  if(inet_pton(AF_INET,h.c_str(),&a4.sin_addr)==1){
   std::memcpy(&out.addr,&a4,sizeof a4);out.family=AF_INET;out.len=sizeof a4;return true;
  }
 }
 {
  sockaddr_in6 a6{};a6.sin6_family=AF_INET6;a6.sin6_port=htons(port);
  if(inet_pton(AF_INET6,h.c_str(),&a6.sin6_addr)==1){
   std::memcpy(&out.addr,&a6,sizeof a6);out.family=AF_INET6;out.len=sizeof a6;return true;
  }
 }
 auto resolved=std::make_shared<ResolvedAddr>();
 const std::string port_s=std::to_string(port);
 const bool ok=adb_wait_bounded([h,port_s,resolved]{
  addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;hints.ai_protocol=IPPROTO_TCP;
  addrinfo* res=nullptr;
  if(getaddrinfo(h.c_str(),port_s.c_str(),&hints,&res)!=0||!res)return false;
  bool found=false;
  for(addrinfo* p=res;p;p=p->ai_next){
   if((p->ai_family==AF_INET||p->ai_family==AF_INET6)&&p->ai_addrlen<=sizeof(sockaddr_storage)){
    resolved->family=p->ai_family;
    resolved->len=static_cast<int>(p->ai_addrlen);
    std::memcpy(&resolved->addr,p->ai_addr,p->ai_addrlen);
    found=true;
    if(p->ai_family==AF_INET)break;
   }
  }
  freeaddrinfo(res);
  return found;
 },deadline_ns,cancelled,was_cancelled,was_timeout);
 if(ok)out=*resolved;
 return ok;
}
}
ShellV2Result adb_shell_v2(const std::string&serial,const std::string&command,uint32_t timeout_ms,uint16_t server_port,std::function<bool()> cancelled,size_t max_bytes,const std::string&server_host){
 ShellV2Result res;
 Adb::validate_token(serial);
 const std::string svc="shell,v2,raw:"+command;
 if(svc.size()>65535){res.error_code="adb_service_limit";res.error_message="ADB服务请求过长";return res;}
 if(cancelled&&cancelled()){res.error_code="adb_cancelled";res.error_message="设备响应超时，本次查询未完成";return res;}
 if(!ensure_winsock()){res.fallback_allowed=true;res.error_code="socket_init";res.error_message="无法初始化设备数据通道";return res;}
 const uint64_t deadline=host_now_ns()+uint64_t(timeout_ms)*1000000ULL;
 const uint64_t connect_deadline=std::min(deadline,host_now_ns()+2000000000ULL);
 bool was_cancelled=false,was_timeout=false,was_eof=false;
 ResolvedAddr resolved{};
 if(!resolve_tcp_bounded(server_host,server_port,connect_deadline,cancelled,resolved,was_cancelled,was_timeout)){
  if(was_cancelled){res.error_code="adb_cancelled";res.error_message="操作已取消";return res;}
  if(was_timeout){res.timed_out=true;res.error_code="adb_timeout";res.error_message="解析ADB服务地址超时";return res;}
  res.fallback_allowed=true;res.error_code="adb_server";res.error_message="无法解析ADB服务地址";return res;
 }
 SocketGuard guard;
 guard.s=socket(resolved.family,SOCK_STREAM,IPPROTO_TCP);
 if(guard.s==INVALID_SOCKET){res.fallback_allowed=true;res.error_code="socket_create";res.error_message="无法创建设备数据通道";return res;}
 u_long mode=1;ioctlsocket(guard.s,FIONBIO,&mode);
 int rc=connect(guard.s,reinterpret_cast<sockaddr*>(&resolved.addr),resolved.len);
 if(rc!=0){
  int err=WSAGetLastError();
  if(err!=WSAEWOULDBLOCK&&err!=WSAEINPROGRESS){res.fallback_allowed=true;res.error_code="adb_server";res.error_message="ADB服务不可用，请重新检查设备";return res;}
  if(!wait_sock(guard.s,true,connect_deadline,cancelled,was_cancelled,was_timeout)){
   if(was_cancelled){res.error_code="adb_cancelled";res.error_message="操作已取消";return res;}
   res.fallback_allowed=true;res.error_code="adb_server";res.error_message="ADB服务不可用，请重新检查设备";return res;
  }
  int so_err=0;int so_len=sizeof so_err;
  if(getsockopt(guard.s,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&so_err),&so_len)!=0||so_err!=0){
   res.fallback_allowed=true;res.error_code="adb_server";res.error_message="ADB服务不可用，请重新检查设备";return res;
  }
 }
 const int no_delay=1;
 setsockopt(guard.s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&no_delay),sizeof no_delay);
 // Step 1: host:transport:<serial> (wrong device FAIL must never fall back to adb.exe).
 if(!send_service_frame(guard.s,"host:transport:"+serial,deadline,cancelled,was_cancelled,was_timeout)){
  res.timed_out=was_timeout;res.error_code=was_cancelled?"adb_cancelled":was_timeout?"adb_timeout":"adb_service";
  res.error_message=was_cancelled?"操作已取消":was_timeout?"设备读取超时，请检查 USB 或 Wi-Fi 连接":"ADB传输选择发送失败";return res;
 }
 char reply[4]{};
 if(!recv_exact(guard.s,reply,4,deadline,cancelled,was_cancelled,was_timeout,was_eof)){
  res.timed_out=was_timeout;res.error_code=was_cancelled?"adb_cancelled":was_timeout?"adb_timeout":"adb_service";
  res.error_message=was_cancelled?"操作已取消":was_timeout?"设备读取超时，请检查 USB 或 Wi-Fi 连接":was_eof?"设备连接在响应前关闭":"ADB传输选择读取失败";return res;
 }
 if(std::string_view(reply,4)=="FAIL"){
  std::string reason="ADB拒绝设备传输";
  char len_hex[5]{};
  if(recv_exact(guard.s,len_hex,4,deadline,cancelled,was_cancelled,was_timeout,was_eof)){
   auto n=strtoul(len_hex,nullptr,16);
   if(n<65536){std::string msg(n,'\0');if(recv_exact(guard.s,msg.data(),n,deadline,cancelled,was_cancelled,was_timeout,was_eof))reason=std::move(msg);}
  }
  res.error_code="adb_failed";res.error_message=std::move(reason);return res;
 }
 if(std::string_view(reply,4)!="OKAY"){res.error_code="adb_protocol";res.error_message="ADB传输响应无效";return res;}
 // Step 2: shell,v2,raw:<command>
 if(!send_service_frame(guard.s,svc,deadline,cancelled,was_cancelled,was_timeout)){
  res.timed_out=was_timeout;res.error_code=was_cancelled?"adb_cancelled":was_timeout?"adb_timeout":"adb_service";
  res.error_message=was_cancelled?"操作已取消":was_timeout?"设备读取超时，请检查 USB 或 Wi-Fi 连接":"ADB命令发送失败";return res;
 }
 if(!recv_exact(guard.s,reply,4,deadline,cancelled,was_cancelled,was_timeout,was_eof)){
  // Command bytes were already transmitted; never silently re-execute via fallback.
  res.timed_out=was_timeout;res.error_code=was_cancelled?"adb_cancelled":was_timeout?"adb_timeout":"adb_service";
  res.error_message=was_cancelled?"操作已取消":was_timeout?"设备读取超时，请检查 USB 或 Wi-Fi 连接":was_eof?"设备连接在响应前关闭":"ADB命令响应读取失败";return res;
 }
 if(std::string_view(reply,4)=="FAIL"){
  std::string reason="ADB拒绝shell,v2服务";
  bool full_fail_msg=false;
  char len_hex[5]{};
  if(recv_exact(guard.s,len_hex,4,deadline,cancelled,was_cancelled,was_timeout,was_eof)){
   char* end=nullptr;auto n=strtoul(len_hex,&end,16);
   if(end==len_hex+4&&n<65536){
    std::string msg(n,'\0');
    if(n==0||recv_exact(guard.s,msg.data(),n,deadline,cancelled,was_cancelled,was_timeout,was_eof)){reason=std::move(msg);full_fail_msg=true;}
   }
  }
  // Strict positive whitelist: only explicit pre-exec capability rejections allow fallback.
  // "FAIL closed", truncated FAIL, or device errors may have already reached adbd -> NO silent retry.
  const bool explicit_unsupported=full_fail_msg&&(contains_ci(reason,"unknown host service")||contains_ci(reason,"unknown command")||contains_ci(reason,"unsupported")||contains_ci(reason,"not supported")||contains_ci(reason,"invalid service"));
  res.fallback_allowed=explicit_unsupported;
  res.error_code=explicit_unsupported?"adb_service":"adb_failed";res.error_message=std::move(reason);return res;
 }
 if(std::string_view(reply,4)!="OKAY"){res.error_code="adb_protocol";res.error_message="ADB shell_v2 握手响应无效";return res;}
 // Step 3: Parse shell,v2 packets (ID_STDOUT=1, ID_STDERR=2, ID_EXIT=3). Command is executing; fallback permanently disabled.
 uint8_t hdr[5]{};size_t hdr_got=0;bool in_body=false;uint8_t pkt_id=0;uint32_t pkt_len=0,pkt_got=0;bool has_exit=false;uint8_t exit_byte=0;
 uint8_t chunk[8192];
 while(!has_exit){
  if(cancelled&&cancelled()){res.error_code="adb_cancelled";res.error_message="操作已取消";return res;}
  if(host_now_ns()>=deadline){res.timed_out=true;res.error_code="adb_timeout";res.error_message="设备读取超时，请检查 USB 或 Wi-Fi 连接";return res;}
  int n=recv(guard.s,reinterpret_cast<char*>(chunk),sizeof chunk,0);
  if(n<0){
   if(WSAGetLastError()==WSAEWOULDBLOCK){
    if(!wait_sock(guard.s,false,deadline,cancelled,was_cancelled,was_timeout)){
     res.timed_out=was_timeout;res.error_code=was_cancelled?"adb_cancelled":was_timeout?"adb_timeout":"adb_transport";
     res.error_message=was_cancelled?"操作已取消":was_timeout?"设备读取超时，请检查 USB 或 Wi-Fi 连接":"ADB shell_v2 连接读取失败";return res;
    }
    continue;
   }
   res.error_code="adb_transport";res.error_message="ADB shell_v2 连接异常中断";return res;
  }
  if(n==0)break;
  size_t pos=0;const size_t total=static_cast<size_t>(n);
  while(pos<total&&!has_exit){
   if(!in_body){
    const size_t take=std::min<size_t>(5-hdr_got,total-pos);
    std::copy_n(chunk+pos,take,hdr+hdr_got);hdr_got+=take;pos+=take;
    if(hdr_got==5){
     pkt_id=hdr[0];
     pkt_len=static_cast<uint32_t>(hdr[1])|(static_cast<uint32_t>(hdr[2])<<8)|(static_cast<uint32_t>(hdr[3])<<16)|(static_cast<uint32_t>(hdr[4])<<24);
     if(pkt_id==1||pkt_id==2){
      if(pkt_len>max_bytes||res.out.size()+res.err.size()>max_bytes-pkt_len){res.error_code="adb_output_limit";res.error_message="ADB shell_v2 输出超过单次读取上限";return res;}
     }else if(pkt_id==3){
      if(pkt_len!=1){res.error_code="adb_protocol";res.error_message="ADB shell_v2 退出帧长度无效";return res;}
     }else{
      res.error_code="adb_protocol";res.error_message="ADB shell_v2 包含未知帧类型";return res;
     }
     if(pkt_len==0){hdr_got=0;}
     else{in_body=true;pkt_got=0;}
    }
   }else{
    const size_t take=std::min<size_t>(pkt_len-pkt_got,total-pos);
    if(pkt_id==1)res.out.append(reinterpret_cast<const char*>(chunk+pos),take);
    else if(pkt_id==2)res.err.append(reinterpret_cast<const char*>(chunk+pos),take);
    else if(pkt_id==3)exit_byte=chunk[pos];
    pkt_got+=static_cast<uint32_t>(take);pos+=take;
    if(pkt_got==pkt_len){
     in_body=false;hdr_got=0;
     if(pkt_id==3){has_exit=true;res.exit_code=static_cast<int>(exit_byte);}
    }
   }
  }
 }
 if(!has_exit){
  res.error_code="adb_protocol";
  res.error_message=(hdr_got>0||in_body)?"ADB shell_v2 帧被截断":"ADB shell_v2 缺少退出码即断开连接";
 }
 return res;
}
struct AdbStream::Impl{SOCKET socket=INVALID_SOCKET;bool closed=false;std::string error;uint32_t handshake_timeout_ms=5000;std::function<bool()> cancelled;
 void check_cancelled(){if(cancelled&&cancelled())throw Error("adb_cancelled","设备响应超时，本次查询未完成");}
 bool wait_ready(bool writing,uint64_t deadline){
  // Socket readiness wakes immediately (including exceptfds for non-blocking connect failures on Windows).
  while(true){
   check_cancelled();
   const auto now=host_now_ns();
   if(now>=deadline)return false;
   fd_set ready,errset;FD_ZERO(&ready);FD_SET(socket,&ready);FD_ZERO(&errset);FD_SET(socket,&errset);
   const auto rem_us=std::min<uint64_t>(10000ULL,(deadline-now+999ULL)/1000ULL);
   timeval timeout{0,static_cast<long>(std::max<uint64_t>(1ULL,rem_us))};
   auto result=select(0,writing?nullptr:&ready,writing?&ready:nullptr,&errset,&timeout);
   if(result>0)return true;if(result<0)return false;
  }
 }
 bool send(const uint8_t*p,size_t n){
  auto deadline=host_now_ns()+2000000000ULL;
  while(n){check_cancelled();int k=::send(socket,reinterpret_cast<const char*>(p),static_cast<int>(n),0);if(k>0){p+=k;n-=k;continue;}
   if(WSAGetLastError()!=WSAEWOULDBLOCK||!wait_ready(true,deadline)){error="ADB数据发送失败";return false;}
  }return true;
 }
 bool exact(char*p,size_t n,uint32_t timeout=0){
  if(!timeout)timeout=handshake_timeout_ms;auto deadline=host_now_ns()+uint64_t(timeout)*1000000;
  while(n){check_cancelled();int k=recv(socket,p,static_cast<int>(n),0);if(k>0){p+=k;n-=k;continue;}
   if(k==0||WSAGetLastError()!=WSAEWOULDBLOCK||!wait_ready(false,deadline)){error=k==0?"设备连接在响应前关闭":host_now_ns()>=deadline?"设备连接响应超时":"设备连接读取失败";return false;}
  }return true;
 }
 void service(const std::string&s){
  if(s.size()>65535)throw Error("adb_service_limit","ADB服务请求过长");char header[5];snprintf(header,sizeof header,"%04x",static_cast<unsigned>(s.size()));
  // Length and body form one protocol request. A single send avoids a tiny
  // header waiting for a delayed ACK before Nagle releases its body.
  std::string request(header,4);request+=s;if(!send(reinterpret_cast<const uint8_t*>(request.data()),request.size()))throw Error("adb_service",error);
  char reply[4];if(!exact(reply,4))throw Error("adb_service",error);if(std::string(reply,4)=="OKAY")return;std::string reason="ADB拒绝连接";if(std::string(reply,4)=="FAIL"){char len[5]{};if(exact(len,4)){auto n=strtoul(len,nullptr,16);if(n<65536){std::string message(n,'\0');if(exact(message.data(),n))reason=message;}}}throw Error("adb_service",reason);
 }
};
AdbStream::AdbStream(const std::string&serial,const std::vector<std::string>&args,uint32_t handshake_timeout_ms,std::function<bool()> cancelled,uint16_t server_port,const std::string&server_host):impl_(std::make_unique<Impl>()){
 impl_->handshake_timeout_ms=handshake_timeout_ms;impl_->cancelled=std::move(cancelled);Adb::validate_token(serial);
 impl_->check_cancelled();
 if(!ensure_winsock())throw Error("socket_init","无法初始化设备数据通道");
 const auto connect_deadline=host_now_ns()+uint64_t(handshake_timeout_ms)*1000000ULL;
 bool was_cancelled=false,was_timeout=false;
 ResolvedAddr resolved{};
 if(!resolve_tcp_bounded(server_host,server_port,connect_deadline,impl_->cancelled,resolved,was_cancelled,was_timeout)){
  if(was_cancelled)throw Error("adb_cancelled","设备响应超时，本次查询未完成");
  if(was_timeout)throw Error("adb_server","设备连接响应超时");
  throw Error("adb_server","ADB服务不可用，请重新检查设备");
 }
 impl_->socket=socket(resolved.family,SOCK_STREAM,IPPROTO_TCP);
 if(impl_->socket==INVALID_SOCKET)throw Error("socket_create","无法创建设备数据通道");
 try{
  u_long mode=1;ioctlsocket(impl_->socket,FIONBIO,&mode);
  int rc=connect(impl_->socket,reinterpret_cast<sockaddr*>(&resolved.addr),resolved.len);
  if(rc!=0){
   int err=WSAGetLastError();
   if(err!=WSAEWOULDBLOCK&&err!=WSAEINPROGRESS)throw Error("adb_server","ADB服务不可用，请重新检查设备");
   if(!impl_->wait_ready(true,connect_deadline))throw Error("adb_server","设备连接响应超时");
   int so_err=0;int so_len=sizeof so_err;
   if(getsockopt(impl_->socket,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&so_err),&so_len)!=0||so_err!=0)
    throw Error("adb_server","ADB服务不可用，请重新检查设备");
  }
  const int no_delay=1;
  if(setsockopt(impl_->socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&no_delay),sizeof no_delay)!=0)throw Error("adb_socket_option","无法配置低延迟设备通道");
  impl_->service("host:transport:"+serial);
  std::string command="exec:";
  for(size_t i=0;i<args.size();i++){if(i)command+=' ';command+='\'';for(char c:args[i]){if(c=='\'')command+="'\\''";else command+=c;}command+='\'';}
  impl_->service(command);
 }catch(...){closesocket(impl_->socket);impl_->socket=INVALID_SOCKET;throw;}
}
AdbStream::~AdbStream(){terminate();}
bool AdbStream::read(std::vector<uint8_t>&bytes,uint32_t ms){if(impl_->closed)return false;fd_set set;FD_ZERO(&set);FD_SET(impl_->socket,&set);timeval time{static_cast<long>(ms/1000),static_cast<long>((ms%1000)*1000)};int result=select(0,&set,nullptr,nullptr,&time);if(result<0){impl_->closed=true;impl_->error="ADB通道已断开";return false;}if(result==0)return false;std::array<uint8_t,8192>b;int n=recv(impl_->socket,reinterpret_cast<char*>(b.data()),static_cast<int>(b.size()),0);if(n<=0){if(n==0||WSAGetLastError()!=WSAEWOULDBLOCK)impl_->closed=true;return false;}bytes.assign(b.begin(),b.begin()+n);return true;}
bool AdbStream::write(const std::vector<uint8_t>&bytes){return !impl_->closed&&impl_->send(bytes.data(),bytes.size());}
void AdbStream::terminate(){if(impl_&&impl_->socket!=INVALID_SOCKET){shutdown(impl_->socket,SD_BOTH);closesocket(impl_->socket);impl_->socket=INVALID_SOCKET;impl_->closed=true;}}
bool AdbStream::exited()const{return impl_->closed;}
std::string AdbStream::error_text()const{return impl_->error;}
}
#else
namespace perfcat {
bool adb_wait_bounded(std::function<bool()>,uint64_t,const std::function<bool()>&,bool&,bool&){return false;}
ShellV2Result adb_shell_v2(const std::string&,const std::string&,uint32_t,uint16_t,std::function<bool()>,size_t,const std::string&){ShellV2Result r;r.fallback_allowed=true;r.error_code="platform";r.error_message="Windows required";return r;}
struct AdbStream::Impl{};AdbStream::AdbStream(const std::string&,const std::vector<std::string>&,uint32_t,std::function<bool()>,uint16_t,const std::string&){throw Error("platform","Windows required");}AdbStream::~AdbStream()=default;bool AdbStream::read(std::vector<uint8_t>&,uint32_t){return false;}bool AdbStream::write(const std::vector<uint8_t>&){return false;}void AdbStream::terminate(){}bool AdbStream::exited()const{return true;}std::string AdbStream::error_text()const{return "unsupported";}
}
#endif
