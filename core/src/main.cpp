#include "perfcat/coordinator.hpp"
#include "perfcat/protocol.hpp"
#include <atomic>
#include <iostream>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif
using namespace perfcat;
int run_core(int argc,char**argv){
#ifdef _WIN32
 _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
#endif
 try{fs::path data="perfcat-data",adb="adb.exe",helper="perfcat-helper",reports;for(int i=1;i<argc;i++){std::string a=argv[i];if((a=="--data-dir"||a=="--adb"||a=="--helper"||a=="--reports-dir")&&i+1<argc){auto v=from_utf8(argv[++i]);if(a=="--data-dir")data=v;else if(a=="--adb")adb=v;else if(a=="--reports-dir")reports=v;else helper=v;}else if(a=="--version"){std::cerr<<"perfcat-core 0.1.0 protocol 1\n";return 0;}else throw Error("argument","未知命令行参数");}
 std::mutex in_mutex,out_mutex,wake_mutex;std::condition_variable out_cv;std::deque<json>in_queue,out_queue;bool eof=false,writer_stop=false;std::atomic<bool>writer_failed=false;std::string input_error;
 std::shared_ptr<WakeSignal> wake_signal;
 auto notify_wake=[&]{std::shared_ptr<WakeSignal> signal;{std::lock_guard lock(wake_mutex);signal=wake_signal;}if(signal)signal->notify();};
 std::thread writer([&]{try{while(true){json message;{std::unique_lock lock(out_mutex);out_cv.wait(lock,[&]{return writer_stop||!out_queue.empty();});if(out_queue.empty()&&writer_stop)break;message=std::move(out_queue.front());out_queue.pop_front();}write_message(std::cout,message);}}catch(const std::exception&e){std::cerr<<e.what()<<'\n';writer_failed=true;notify_wake();}});
 auto output=[&](json message){std::lock_guard lock(out_mutex);if(message.value("type","")=="event"&&!out_queue.empty()&&out_queue.back().value("type","")=="event")out_queue.back()=std::move(message);else{if(out_queue.size()>=256)throw Error("host_backpressure","宿主未及时读取控制消息");out_queue.push_back(std::move(message));}out_cv.notify_one();};
 std::thread reader;
 auto join_threads=[&]{
  if(reader.joinable()){
#ifdef _WIN32
   CancelSynchronousIo(reader.native_handle());
#endif
   reader.join();
  }
  {std::lock_guard lock(out_mutex);writer_stop=true;}out_cv.notify_all();if(writer.joinable())writer.join();
 };
 // The guard is installed before Core construction and before reader startup.
 // Exceptions cannot unwind through a joinable std::thread.
 auto thread_guard=std::shared_ptr<void>(nullptr,[&](void*){join_threads();});
 const auto adb_ep=Adb::default_adb_endpoint();
 Coordinator core(data,adb,helper,output,reports,adb_ep.supported_tcp?std::optional<uint16_t>(adb_ep.port):std::nullopt,adb_ep.host,adb_ep.unsupported_spec);
 auto reader_wake=core.wake_signal();
 {std::lock_guard lock(wake_mutex);wake_signal=reader_wake;}
 output(core.hello());reader=std::thread([&,reader_wake]{try{json c;while(read_message(std::cin,c)){std::lock_guard lock(in_mutex);if(in_queue.size()>=256)throw Error("command_limit","命令队列超限");in_queue.push_back(std::move(c));reader_wake->notify();}}catch(const std::exception&e){std::lock_guard lock(in_mutex);input_error=e.what();}{std::lock_guard lock(in_mutex);eof=true;}reader_wake->notify();});
 bool closed=false;auto close_at=uint64_t{};while(!core.shutdown_requested()&&!writer_failed){const uint64_t wake_epoch=core.wake_snapshot();std::deque<json>commands;bool eof_after_drain=false;{std::lock_guard lock(in_mutex);commands.swap(in_queue);eof_after_drain=eof&&in_queue.empty();}for(auto&c:commands)core.command(c);core.tick();if(eof_after_drain&&!closed){bool still_empty=false;{std::lock_guard lock(in_mutex);still_empty=in_queue.empty();}if(still_empty){closed=true;close_at=host_now_ns();core.input_closed();}}if(closed&&core.snapshot()["lifecycle"]=="ended")break;if(closed&&host_now_ns()-close_at>21000000000ULL)break;if(core.shutdown_requested()||writer_failed)break;bool has_input=false;{std::lock_guard lock(in_mutex);has_input=!in_queue.empty()||(eof&&!closed);}if(has_input)continue;auto deadline=core.next_deadline_ns(host_now_ns());if(closed)deadline=std::min(deadline,close_at+21000000000ULL);core.wait_for_wake(wake_epoch,deadline);}
 join_threads();if(!input_error.empty())std::cerr<<input_error<<'\n';return writer_failed?2:0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
#ifdef _WIN32
int wmain(int argc,wchar_t**wide_argv){
 std::vector<std::string>args;args.reserve(argc);
 for(int i=0;i<argc;i++){int size=WideCharToMultiByte(CP_UTF8,0,wide_argv[i],-1,nullptr,0,nullptr,nullptr);std::string value(size,'\0');WideCharToMultiByte(CP_UTF8,0,wide_argv[i],-1,value.data(),size,nullptr,nullptr);value.pop_back();args.push_back(std::move(value));}
 std::vector<char*>pointers;for(auto&value:args)pointers.push_back(value.data());return run_core(argc,pointers.data());
}
#else
int main(int argc,char**argv){return run_core(argc,argv);}
#endif
