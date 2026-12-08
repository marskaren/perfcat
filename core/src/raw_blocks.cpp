#include "perfcat/raw_blocks.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif

namespace perfcat {
namespace {
void require(bool condition,const char* code,const char* text){if(!condition)throw Error(code,text);}
bool safe_id(const std::string& id){return !id.empty()&&id.size()<=80&&id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos;}
bool valid_hash(const std::string& hash){return hash.size()==64&&hash.find_first_not_of("0123456789abcdef")==std::string::npos;}
bool sample_sequence(const json& sample,uint64_t sequence){if(!sample.is_object()||!sample.contains("sequence"))return false;const auto& value=sample.at("sequence");return value.is_string()?value==dec(sequence):value.is_number_unsigned()&&value.get<uint64_t>()==sequence;}
std::string block_name(uint64_t sequence){std::ostringstream result;result<<std::setw(20)<<std::setfill('0')<<sequence<<".block";return result.str();}
void local_path(const fs::path& input){
 auto path=fs::absolute(input).lexically_normal();
#ifdef _WIN32
 require(!path.native().starts_with(L"\\\\"),"raw_path","原始块只支持本地普通路径");
 require(GetDriveTypeW(path.root_path().c_str())!=DRIVE_REMOTE,"raw_path","原始块不写入网络卷");
 fs::path part;for(auto&component:path){part/=component;auto attr=GetFileAttributesW(part.c_str());if(attr==INVALID_FILE_ATTRIBUTES){auto error=GetLastError();require(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND,"raw_path","无法检查原始块目录属性");continue;}require(!(attr&FILE_ATTRIBUTE_REPARSE_POINT),"raw_link","原始块路径不能经过链接或重解析点");}
#else
 for(auto part=path;!part.empty();part=part.parent_path()){require(!fs::is_symlink(fs::symlink_status(part)),"raw_link","原始块路径不能经过符号链接");if(part==part.root_path())break;}
#endif
}
#ifdef _WIN32
struct Handle {
 HANDLE value=INVALID_HANDLE_VALUE;
 explicit Handle(HANDLE h=INVALID_HANDLE_VALUE):value(h){}
 ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
 Handle(const Handle&)=delete;Handle&operator=(const Handle&)=delete;
 void close(){if(value!=INVALID_HANDLE_VALUE){CloseHandle(value);value=INVALID_HANDLE_VALUE;}}
};
void write_all(HANDLE file,const char* bytes,size_t size){while(size){DWORD count=0;require(WriteFile(file,bytes,static_cast<DWORD>(std::min<size_t>(size,raw_block_max_bytes)),&count,nullptr)&&count>0,"raw_write","原始块写入失败");bytes+=count;size-=count;}}
void read_all(HANDLE file,char* bytes,size_t size){while(size){DWORD count=0;require(ReadFile(file,bytes,static_cast<DWORD>(std::min<size_t>(size,raw_block_max_bytes)),&count,nullptr)&&count>0,"raw_read","原始块读取不完整");bytes+=count;size-=count;}}
std::string hash_bytes(const std::string& bytes){
 BCRYPT_ALG_HANDLE algorithm{};BCRYPT_HASH_HANDLE hash{};std::vector<unsigned char> object;auto check=[](NTSTATUS status){require(status>=0,"raw_hash","无法计算原始块SHA-256");};
 check(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0));
 try{DWORD length=0,used=0;check(BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&length),sizeof length,&used,0));object.resize(length);check(BCryptCreateHash(algorithm,&hash,object.data(),length,nullptr,0,0));check(BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),static_cast<ULONG>(bytes.size()),0));std::array<unsigned char,32> digest{};check(BCryptFinishHash(hash,digest.data(),32,0));BCryptDestroyHash(hash);hash=nullptr;BCryptCloseAlgorithmProvider(algorithm,0);algorithm=nullptr;std::string result;constexpr char hex[]="0123456789abcdef";for(auto byte:digest){result+=hex[byte>>4];result+=hex[byte&15];}return result;}
 catch(...){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);throw;}
}
std::string read_block(const fs::path& path){
 local_path(path);Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));require(file.value!=INVALID_HANDLE_VALUE,"raw_missing","已确认原始块缺失或不可读取");
 BY_HANDLE_FILE_INFORMATION info{};require(GetFileInformationByHandle(file.value,&info)&&!(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)),"raw_link","原始块必须是普通文件");LARGE_INTEGER size{};require(GetFileSizeEx(file.value,&size)&&size.QuadPart>0&&size.QuadPart<=raw_block_max_bytes,"raw_size","原始块为空或超过1MiB");std::string bytes(static_cast<size_t>(size.QuadPart),'\0');read_all(file.value,bytes.data(),bytes.size());return bytes;
}
#else
std::string hash_bytes(const std::string&){throw Error("raw_platform","此原始块持久化实现需要Windows");}
std::string read_block(const fs::path&){throw Error("raw_platform","此原始块持久化实现需要Windows");}
#endif
json decode(const std::string& bytes,const std::string& id,uint64_t sequence,const std::string& previous){
 json block;try{block=json::parse(bytes);}catch(const std::exception&){throw Error("raw_json","原始块不是有效UTF-8 JSON");}
 require(block.is_object()&&block.value("format_version",0)==1,"raw_version","原始块版本不受支持");
 require(block.value("record_id","")==id&&block.value("sequence","")==dec(sequence),"raw_identity","原始块记录身份或序号不匹配");
 require(block.value("previous_sha256","")==previous,"raw_chain","原始块前缀哈希链不连续");
 require(block.contains("sample")&&sample_sequence(block["sample"],sequence),"raw_sample","原始块样本序号不一致");return block;
}
json descriptor(uint64_t sequence,const std::string& bytes,const std::string& hash,const std::string& previous){return {{"sequence",dec(sequence)},{"relative_path",block_name(sequence)},{"bytes",dec(bytes.size())},{"sha256",hash},{"previous_sha256",previous}};}
json orphans(const fs::path& directory,const std::string& record_id,uint64_t confirmed,uint64_t& count){json paths=json::array();auto add=[&](json row){count++;if(paths.size()<128)paths.push_back(std::move(row));};for(auto&entry:fs::directory_iterator(directory)){auto name=utf8_path(entry.path().filename());if(name.starts_with(".raw-"+record_id+"-")&&name.ends_with(".tmp")){add({{"relative_path",name},{"status","unpublished_temporary"}});continue;}if(name.size()!=26||name.substr(20)!=".block"||name.substr(0,20).find_first_not_of("0123456789")!=std::string::npos)continue;try{auto sequence=std::stoull(name.substr(0,20));if(sequence>confirmed)add({{"relative_path",name},{"sequence",dec(sequence)},{"status","unconfirmed_tail"}});}catch(const std::exception&){} }return paths;}
}

RawBlockStore::RawBlockStore(fs::path directory,std::string record_id):directory_(fs::absolute(directory).lexically_normal()),record_id_(std::move(record_id)){
 require(safe_id(record_id_),"raw_identity","原始块记录ID无效");local_path(directory_);fs::create_directories(directory_);local_path(directory_);require(fs::is_directory(directory_),"raw_path","原始块路径不是目录");
}
json RawBlockStore::append(uint64_t sequence,const json& sample,const std::string& previous){
 require(sequence>0&&((sequence==1&&previous.empty())||(sequence>1&&valid_hash(previous))),"raw_chain","原始块序号或前缀哈希无效");
 require(sample_sequence(sample,sequence),"raw_sample","原始样本序号与块序号不一致");
 local_path(directory_);auto destination=directory_/block_name(sequence);local_path(destination);require(!fs::exists(destination),"raw_exists","原始块已存在，禁止覆盖");
 if(sequence>1){auto bytes=read_block(directory_/block_name(sequence-1));auto prior=json::parse(bytes);require(prior.value("record_id","")==record_id_&&prior.value("sequence","")==dec(sequence-1)&&hash_bytes(bytes)==previous,"raw_chain","前一原始块与已确认哈希不匹配");}
 json block={{"format_version",1},{"record_id",record_id_},{"sequence",dec(sequence)},{"previous_sha256",previous},{"sample",sample}};auto bytes=block.dump();require(!bytes.empty()&&bytes.size()<=raw_block_max_bytes,"raw_size","原始块超过1MiB；没有覆盖任何已保存块");auto hash=hash_bytes(bytes);
#ifdef _WIN32
 auto temporary=directory_/from_utf8(".raw-"+record_id_+"-"+dec(sequence)+"-"+unique_id()+".tmp");local_path(temporary);
 Handle file(CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));require(file.value!=INVALID_HANDLE_VALUE,"raw_create","无法独占创建原始块临时文件");bool published=false;
 try{write_all(file.value,bytes.data(),bytes.size());require(FlushFileBuffers(file.value)!=FALSE,"raw_flush","原始块尚未完成持久化");file.close();local_path(directory_);local_path(destination);require(MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE,"raw_publish","无法发布原始块；已存在块不会被覆盖");published=true;}
 catch(...){file.close();if(!published)DeleteFileW(temporary.c_str());throw;}
 return descriptor(sequence,bytes,hash,previous);
#else
 throw Error("raw_platform","此原始块持久化实现需要Windows");
#endif
}

json verify_prefix(const fs::path& input,const std::string& record_id,uint64_t confirmed,const std::string& anchor,const RawBlockVisitor& visitor){
 require(safe_id(record_id)&&((confirmed==0&&anchor.empty())||(confirmed>0&&valid_hash(anchor))),"raw_anchor","已确认原始块身份或watermark哈希无效");auto directory=fs::absolute(input).lexically_normal();local_path(directory);require(fs::is_directory(directory),"raw_missing","原始块目录不存在");
 uint64_t orphan_count=0;auto tails=orphans(directory,record_id,confirmed,orphan_count);if(confirmed==0)return {{"complete",true},{"confirmed_sequence","0"},{"confirmed_sha256",""},{"emitted_samples",0},{"orphans",tails},{"orphan_count",dec(orphan_count)},{"orphan_list_truncated",orphan_count>tails.size()}};
#ifdef _WIN32
 require(confirmed<=UINT64_MAX/64,"raw_size","原始块watermark超出可验证范围");auto scratch=directory/from_utf8(".verify-"+record_id+"-"+unique_id()+".tmp");local_path(scratch);
 Handle spool(CreateFileW(scratch.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));require(spool.value!=INVALID_HANDLE_VALUE,"raw_verify_space","无法建立有界原始块验证索引");
 std::string previous;
 for(uint64_t sequence=1;sequence<=confirmed;sequence++){try{auto bytes=read_block(directory/block_name(sequence));decode(bytes,record_id,sequence,previous);auto hash=hash_bytes(bytes);write_all(spool.value,hash.data(),hash.size());previous=hash;}catch(const Error& error){throw Error(error.code,"原始块 "+dec(sequence)+"："+error.what());}if(sequence==UINT64_MAX)break;}
 require(previous==anchor,"raw_anchor","已确认原始块末尾哈希与事务watermark不一致；未发布恢复样本");
 uint64_t emitted=0;
 if(visitor){LARGE_INTEGER begin{};require(SetFilePointerEx(spool.value,begin,nullptr,FILE_BEGIN)!=FALSE,"raw_read","无法回读验证索引");previous.clear();for(uint64_t sequence=1;sequence<=confirmed;sequence++){std::string expected(64,'\0');read_all(spool.value,expected.data(),64);auto bytes=read_block(directory/block_name(sequence));auto hash=hash_bytes(bytes);require(hash==expected,"raw_changed","原始块在完整链验证后发生变化");auto block=decode(bytes,record_id,sequence,previous);visitor(descriptor(sequence,bytes,hash,previous),block.at("sample"));emitted++;previous=hash;if(sequence==UINT64_MAX)break;}}
 return {{"complete",true},{"confirmed_sequence",dec(confirmed)},{"confirmed_sha256",anchor},{"emitted_samples",emitted},{"orphans",tails},{"orphan_count",dec(orphan_count)},{"orphan_list_truncated",orphan_count>tails.size()}};
#else
 throw Error("raw_platform","此原始块持久化实现需要Windows");
#endif
}
}
