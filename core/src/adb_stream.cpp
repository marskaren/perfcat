#include "perfcat/adb.hpp"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cstdio>
namespace perfcat {
struct AdbStream::Impl{SOCKET socket=INVALID_SOCKET;bool closed=false;std::string error;uint32_t handshake_timeout_ms=5000;std::function<bool()> cancelled;
 void check_cancelled(){if(cancelled&&cancelled())throw Error("adb_cancelled","设备响应超时，本次查询未完成");}
 bool wait_ready(bool writing,uint64_t deadline){
  // Socket readiness wakes immediately. Sleep(5ms) can incur a whole Windows
  // timer quantum for each handshake fragment, even when data is already ready.
  while(host_now_ns()<deadline){
   check_cancelled();fd_set ready;FD_ZERO(&ready);FD_SET(socket,&ready);
   timeval timeout{0,10000};auto result=select(0,writing?nullptr:&ready,writing?&ready:nullptr,nullptr,&timeout);
   if(result>0)return true;if(result<0)return false;
  }
  return false;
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
AdbStream::AdbStream(const std::string&serial,const std::vector<std::string>&args,uint32_t handshake_timeout_ms,std::function<bool()> cancelled,uint16_t server_port):impl_(std::make_unique<Impl>()){impl_->handshake_timeout_ms=handshake_timeout_ms;impl_->cancelled=std::move(cancelled);Adb::validate_token(serial);static const bool initialized=[](){WSADATA w;return WSAStartup(MAKEWORD(2,2),&w)==0;}();if(!initialized)throw Error("socket_init","无法初始化设备数据通道");impl_->socket=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);if(impl_->socket==INVALID_SOCKET)throw Error("socket_create","无法创建设备数据通道");sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(server_port);inet_pton(AF_INET,"127.0.0.1",&address.sin_addr);if(connect(impl_->socket,reinterpret_cast<sockaddr*>(&address),sizeof address)!=0){closesocket(impl_->socket);impl_->socket=INVALID_SOCKET;throw Error("adb_server","ADB服务不可用，请重新检查设备");}u_long mode=1;ioctlsocket(impl_->socket,FIONBIO,&mode);try{const int no_delay=1;if(setsockopt(impl_->socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&no_delay),sizeof no_delay)!=0)throw Error("adb_socket_option","无法配置低延迟设备通道");impl_->service("host:transport:"+serial);std::string command="exec:";for(size_t i=0;i<args.size();i++){if(i)command+=' ';command+='\'';for(char c:args[i]){if(c=='\'')command+="'\\''";else command+=c;}command+='\'';}impl_->service(command);}catch(...){closesocket(impl_->socket);impl_->socket=INVALID_SOCKET;throw;}}
AdbStream::~AdbStream(){terminate();}
bool AdbStream::read(std::vector<uint8_t>&bytes,uint32_t ms){if(impl_->closed)return false;fd_set set;FD_ZERO(&set);FD_SET(impl_->socket,&set);timeval time{static_cast<long>(ms/1000),static_cast<long>((ms%1000)*1000)};int result=select(0,&set,nullptr,nullptr,&time);if(result<0){impl_->closed=true;impl_->error="ADB通道已断开";return false;}if(result==0)return false;std::array<uint8_t,8192>b;int n=recv(impl_->socket,reinterpret_cast<char*>(b.data()),static_cast<int>(b.size()),0);if(n<=0){if(n==0||WSAGetLastError()!=WSAEWOULDBLOCK)impl_->closed=true;return false;}bytes.assign(b.begin(),b.begin()+n);return true;}
bool AdbStream::write(const std::vector<uint8_t>&bytes){return !impl_->closed&&impl_->send(bytes.data(),bytes.size());}
void AdbStream::terminate(){if(impl_&&impl_->socket!=INVALID_SOCKET){shutdown(impl_->socket,SD_BOTH);closesocket(impl_->socket);impl_->socket=INVALID_SOCKET;impl_->closed=true;}}
bool AdbStream::exited()const{return impl_->closed;}
std::string AdbStream::error_text()const{return impl_->error;}
}
#else
namespace perfcat {struct AdbStream::Impl{};AdbStream::AdbStream(const std::string&,const std::vector<std::string>&,uint32_t,std::function<bool()>,uint16_t){throw Error("platform","Windows required");}AdbStream::~AdbStream()=default;bool AdbStream::read(std::vector<uint8_t>&,uint32_t){return false;}bool AdbStream::write(const std::vector<uint8_t>&){return false;}void AdbStream::terminate(){}bool AdbStream::exited()const{return true;}std::string AdbStream::error_text()const{return "unsupported";}}
#endif
