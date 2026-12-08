#include "perfcat/process.hpp"
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <unistd.h>
#endif
namespace perfcat {
#ifdef _WIN32
static std::wstring wide(const std::string&s){if(s.empty())return {};int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);if(!n)throw Error("invalid_utf8","路径或参数编码无效");std::wstring r(n,0);MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),r.data(),n);return r;}
static std::wstring quote(const std::wstring&s){std::wstring r=L"\"";size_t sl=0;for(wchar_t c:s){if(c==L'\\'){sl++;continue;}if(c==L'\"'){r.append(sl*2+1,L'\\');r+=c;sl=0;continue;}r.append(sl,L'\\');sl=0;r+=c;}r.append(sl*2,L'\\');r+=L'\"';return r;}
struct Process::Impl{HANDLE process{},input{},output{},errors{};std::thread out_thread,err_thread;mutable std::mutex mutex;std::condition_variable cv;std::deque<std::vector<uint8_t>>chunks;size_t queued{};std::string error;bool eof=false;std::atomic<bool>stopping=false;
 void out_loop(){std::array<uint8_t,8192>b{};DWORD n=0;while(ReadFile(output,b.data(),static_cast<DWORD>(b.size()),&n,nullptr)&&n){std::lock_guard lock(mutex);if(queued+n>1048576){error="辅助进程输出积压超过1MiB，已停止以避免静默丢失";TerminateProcess(process,9);break;}chunks.emplace_back(b.begin(),b.begin()+n);queued+=n;cv.notify_all();}std::lock_guard lock(mutex);eof=true;cv.notify_all();}
 void err_loop(){char b[4096];DWORD n=0;while(ReadFile(errors,b,sizeof b,&n,nullptr)&&n){std::lock_guard lock(mutex);if(error.size()<262144)error.append(b,std::min<size_t>(n,262144-error.size()));}}
};
Process::Process(const fs::path&exe,const std::vector<std::string>&args):impl_(std::make_unique<Impl>()){
 SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};HANDLE in_read=nullptr,out_write=nullptr,err_write=nullptr;
 if(!CreatePipe(&in_read,&impl_->input,&sa,0)||!CreatePipe(&impl_->output,&out_write,&sa,0)||!CreatePipe(&impl_->errors,&err_write,&sa,0))throw Error("process_pipe","无法创建进程管道");
 SetHandleInformation(impl_->input,HANDLE_FLAG_INHERIT,0);SetHandleInformation(impl_->output,HANDLE_FLAG_INHERIT,0);SetHandleInformation(impl_->errors,HANDLE_FLAG_INHERIT,0);
 STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;si.StartupInfo.hStdInput=in_read;si.StartupInfo.hStdOutput=out_write;si.StartupInfo.hStdError=err_write;
 SIZE_T size=0;InitializeProcThreadAttributeList(nullptr,1,0,&size);std::vector<unsigned char>attrs(size);si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&size);HANDLE handles[]={in_read,out_write,err_write};UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr);
 auto exe_w=exe.wstring();std::wstring command=quote(exe_w);for(auto&a:args)command+=L" "+quote(wide(a));PROCESS_INFORMATION pi{};BOOL ok=CreateProcessW(exe_w.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&si.StartupInfo,&pi);auto err=GetLastError();DeleteProcThreadAttributeList(si.lpAttributeList);CloseHandle(in_read);CloseHandle(out_write);CloseHandle(err_write);if(!ok){CloseHandle(impl_->input);CloseHandle(impl_->output);CloseHandle(impl_->errors);throw Error("process_start","无法启动组件，Windows错误 "+std::to_string(err));}impl_->process=pi.hProcess;CloseHandle(pi.hThread);impl_->out_thread=std::thread([this]{impl_->out_loop();});impl_->err_thread=std::thread([this]{impl_->err_loop();});
}
Process::~Process(){terminate();if(impl_->out_thread.joinable())impl_->out_thread.join();if(impl_->err_thread.joinable())impl_->err_thread.join();if(impl_->input)CloseHandle(impl_->input);CloseHandle(impl_->output);CloseHandle(impl_->errors);CloseHandle(impl_->process);}
bool Process::read(std::vector<uint8_t>&b,uint32_t ms){std::unique_lock lock(impl_->mutex);impl_->cv.wait_for(lock,std::chrono::milliseconds(ms),[this]{return !impl_->chunks.empty()||impl_->eof;});if(impl_->chunks.empty())return false;b=std::move(impl_->chunks.front());impl_->chunks.pop_front();impl_->queued-=b.size();return true;}
bool Process::write(const std::vector<uint8_t>&b){if(!impl_->input)return false;DWORD n=0;return WriteFile(impl_->input,b.data(),static_cast<DWORD>(b.size()),&n,nullptr)&&n==b.size();}
void Process::close_input(){if(impl_->input){CloseHandle(impl_->input);impl_->input=nullptr;}}
void Process::terminate(){if(!impl_||!impl_->process)return;close_input();if(WaitForSingleObject(impl_->process,0)==WAIT_TIMEOUT){TerminateProcess(impl_->process,9);WaitForSingleObject(impl_->process,2000);}if(impl_->out_thread.joinable())CancelSynchronousIo(impl_->out_thread.native_handle());if(impl_->err_thread.joinable())CancelSynchronousIo(impl_->err_thread.native_handle());}
bool Process::exited()const{return WaitForSingleObject(impl_->process,0)==WAIT_OBJECT_0;}
int Process::exit_code()const{DWORD c=0;GetExitCodeProcess(impl_->process,&c);return static_cast<int>(c);}
std::string Process::error_text()const{std::lock_guard lock(impl_->mutex);return impl_->error;}
std::string sha256_file(const fs::path&p){BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;auto ok=[](NTSTATUS s){if(s<0)throw Error("hash_failed","无法计算组件校验");};ok(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0));DWORD len=0,done=0;ok(BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&len),sizeof(len),&done,0));std::vector<unsigned char>obj(len);ok(BCryptCreateHash(alg,&hash,obj.data(),len,nullptr,0,0));std::ifstream f(p,std::ios::binary);if(!f){BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);throw Error("file_missing","组件文件缺失");}std::array<char,65536>b;while(f){f.read(b.data(),b.size());if(f.gcount())ok(BCryptHashData(hash,reinterpret_cast<PUCHAR>(b.data()),static_cast<ULONG>(f.gcount()),0));}std::array<unsigned char,32>digest{};ok(BCryptFinishHash(hash,digest.data(),32,0));BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);std::string r;const char*hex="0123456789abcdef";for(auto c:digest){r+=hex[c>>4];r+=hex[c&15];}return r;}
#else
struct Process::Impl{};
Process::Process(const fs::path&,const std::vector<std::string>&){throw Error("platform","本构建仅支持Windows宿主");}Process::~Process()=default;bool Process::read(std::vector<uint8_t>&,uint32_t){return false;}bool Process::write(const std::vector<uint8_t>&){return false;}void Process::close_input(){}void Process::terminate(){}bool Process::exited()const{return true;}int Process::exit_code()const{return 1;}std::string Process::error_text()const{return "unsupported";}std::string sha256_file(const fs::path&){throw Error("platform","hash unavailable");}
#endif
ProcessResult run_process(const fs::path&exe,const std::vector<std::string>&args,uint32_t timeout,size_t max,std::function<bool()> cancelled){if(cancelled&&cancelled())throw Error("cancelled","任务已取消");Process p(exe,args);p.close_input();ProcessResult r;auto deadline=host_now_ns()+uint64_t(timeout)*1000000;std::vector<uint8_t>b;while(true){if(cancelled&&cancelled()){p.terminate();throw Error("cancelled","任务已取消");}if(p.read(b,25)){if(r.out.size()+b.size()>max){p.terminate();throw Error("process_output_limit","组件输出超过限制");}r.out.append(b.begin(),b.end());}else if(p.exited())break;if(host_now_ns()>=deadline){r.timed_out=true;p.terminate();break;}}while(p.read(b,0)){if(r.out.size()+b.size()>max)throw Error("process_output_limit","组件输出超过限制");r.out.append(b.begin(),b.end());}r.exit_code=p.exit_code();r.err=p.error_text();return r;}
}
