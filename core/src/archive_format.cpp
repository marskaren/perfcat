#include "perfcat/archive_jobs.hpp"
#include <algorithm>
#include <cwctype>
#ifdef _WIN32
#include <windows.h>
#endif

namespace perfcat {
namespace {
std::wstring wide(const std::string& value) {
#ifdef _WIN32
  if(value.empty())return {};
  int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
  if(count<=0)throw Error("archive_path","归档路径不是有效UTF-8");
  std::wstring result(static_cast<size_t>(count),L'\0');
  MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count);return result;
#else
  return from_utf8(value).wstring();
#endif
}
std::wstring fold(const std::wstring& value) {
#ifdef _WIN32
  auto count=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr,0);
  if(count<=0)throw Error("archive_path","无法校验路径大小写身份");
  std::wstring result(static_cast<size_t>(count),L'\0');LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr,0);return result;
#else
  auto result=value;std::transform(result.begin(),result.end(),result.begin(),towupper);return result;
#endif
}
}
std::wstring archive_path_key(const std::string& relative,const fs::path& stage) {
  if(relative.empty()||relative.size()>4096||relative.front()=='/'||relative.back()=='/'||relative.find('\\')!=std::string::npos||relative.find('\0')!=std::string::npos)throw Error("archive_path","归档只接受相对文件路径");
  auto full=wide(relative);size_t begin=0;
  while(begin<full.size()){
    auto end=full.find(L'/',begin);if(end==std::wstring::npos)end=full.size();auto component=full.substr(begin,end-begin);
    if(component.empty()||component==L"."||component==L".."||component.size()>120||component.back()==L'.'||component.back()==L' ')throw Error("archive_path","归档路径分量无效或超过120个UTF-16码元");
    for(auto c:component)if(c<32||std::wstring(L":<>\"|?*").find(c)!=std::wstring::npos)throw Error("archive_path","归档路径包含设备路径或替代数据流字符");
    auto base=fold(component.substr(0,component.find(L'.')));
    if(base==L"CON"||base==L"PRN"||base==L"AUX"||base==L"NUL"||base==L"CLOCK$"||
       (base.size()==4&&(base.substr(0,3)==L"COM"||base.substr(0,3)==L"LPT")&&std::wstring(L"123456789\u00b9\u00b2\u00b3").find(base[3])!=std::wstring::npos))throw Error("archive_path","归档路径使用Windows保留设备名");
    begin=end+1;
  }
  if(fs::absolute(stage/from_utf8(relative)).lexically_normal().wstring().size()>240)throw Error("archive_path_length","归档解包后的绝对路径超过240个UTF-16码元，请缩短管理目录");
  return fold(full);
}
void archive_check_local_path(const fs::path& path) {
  auto absolute=fs::absolute(path).lexically_normal();
#ifdef _WIN32
  if(absolute.native().rfind(L"\\\\",0)==0)throw Error("archive_path","归档维护仅支持本地普通目录");
#endif
  fs::path current;
  for(auto&part:absolute){current/=part;if(!fs::exists(current))continue;
#ifdef _WIN32
    auto attributes=GetFileAttributesW(current.c_str());if(attributes==INVALID_FILE_ATTRIBUTES)throw Error("archive_path","无法校验归档路径属性");
    if(attributes&FILE_ATTRIBUTE_REPARSE_POINT)throw Error("archive_link","归档路径不能经过目录链接或重解析点");
#else
    if(fs::is_symlink(current))throw Error("archive_link","归档路径不能经过符号链接");
#endif
  }
}
json archive_public_record(json record){
  for(auto key:{"data_path","source_database","snapshot_path","output_dir","published_dir","_report_summary","persisted_watermark","raw_blocks_path"})record.erase(key);
  if(record.contains("import_source")){record["import_source"].erase("source_path");record["import_source"].erase("archive_path");}
  if(record.contains("recovery_sources")&&record["recovery_sources"].is_array())for(auto& source:record["recovery_sources"]){source.erase("path");source.erase("data_path");}
  return record;
}
std::vector<std::string> archive_attachment_names(const json&r){
 std::vector<std::string> names;if(!r.contains("attachment_manifest"))return names;const auto&m=r.at("attachment_manifest");if(m.value("format_version",0)!=1||!m.contains("files")||!m["files"].is_array()||m["files"].size()>4096)throw Error("attachment_manifest","附件清单版本或数量无效");
 names.push_back("attachments/manifest.json");std::set<std::string>seen;uint64_t shots=0,logs=0;
 for(auto&file:m["files"]){auto path=file.at("path").get<std::string>(),kind=file.at("kind").get<std::string>();archive_path_key(path,fs::path("a"));bool screenshot=kind=="screenshot"&&path.starts_with("screenshots/")&&path.ends_with(".png"),log=kind=="device_log"&&path.starts_with("logs/")&&path.ends_with(".log"),index=kind=="log_index"&&path=="log-index.sqlite";if((!screenshot&&!log&&!index)||!seen.insert(path).second||path.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/.")!=std::string::npos)throw Error("attachment_manifest","附件路径、类型或唯一性无效");auto bytes=number(file,"bytes");auto hash=file.at("sha256").get<std::string>();if(bytes>256ULL*1024*1024||hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos)throw Error("attachment_manifest","附件大小或校验格式无效");if(screenshot)shots+=bytes;else logs+=bytes;names.push_back("attachments/"+path);}
 if(shots>512ULL*1024*1024||logs>512ULL*1024*1024)throw Error("attachment_quota","附件超过受控配额");return names;
}
void archive_check_manifest(const json& manifest){
  if((manifest.value("aprof_format_version",0)!=1&&manifest.value("aprof_format_version",0)!=2)||(manifest.value("data_schema_version",0)!=1&&manifest.value("data_schema_version",0)!=2))throw Error("archive_version","仅支持.aprof容器版本1/2和数据schema版本1/2；未修改源文件");
  if(!manifest.contains("source_session_id")||!manifest["source_session_id"].is_string()||manifest["source_session_id"].get<std::string>().empty())throw Error("archive_identity","归档缺少来源会话身份");
  for(auto key:{"sealed_data_revision","analysis_revision","metadata_revision"})if(number(manifest,key)==0)throw Error("archive_identity","归档缺少封存/分析/元数据修订");
  const auto layout=manifest.value("storage_layout","sqlite_snapshot_v1");if(layout!="sqlite_snapshot_v1"&&layout!="row_blocks_v1")throw Error("archive_layout","未知归档存储布局");
  if(!manifest.contains("files")||!manifest["files"].is_array()||manifest["files"].size()<2||manifest["files"].size()>=ArchiveLimits::entries)throw Error("archive_manifest","归档清单条目数量无效");
  std::set<std::string> expected=layout=="row_blocks_v1"?std::set<std::string>{"record.json","schema.json"}:std::set<std::string>{"record.json","session.sqlite"};std::set<std::string> seen;uint64_t total=0;
  for(auto&file:manifest["files"]){auto name=file.at("path").get<std::string>();if(!seen.insert(name).second)throw Error("archive_manifest","清单文件重复");bool known=expected.erase(name)==1||(layout=="row_blocks_v1"&&name=="recovery-gaps.ndjson");if(!known&&manifest.value("aprof_format_version",0)==2&&name.starts_with("attachments/")){archive_path_key(name,fs::path("a"));if(name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/.")!=std::string::npos||number(file,"bytes")>512ULL*1024*1024)throw Error("attachment_manifest","附件路径或大小无效");known=true;}if(!known){if(layout!="row_blocks_v1"||name.rfind("blocks/",0)!=0||!name.ends_with(".ndjson")||name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/.")!=std::string::npos)throw Error("archive_manifest","清单文件不符合存储布局");auto table=file.value("table","");if(table!="samples"&&table!="markers"&&table!="frames")throw Error("archive_manifest","数据块所属表无效");if(name.rfind("blocks/"+table+"-",0)!=0||number(file,"rows")==0||number(file,"bytes")>8*1024*1024||number(file,"host_begin_ns")>number(file,"host_end_ns")||(table!="markers"&&(number(file,"sequence_begin")==0||number(file,"sequence_begin")>number(file,"sequence_end"))))throw Error("archive_manifest","数据块范围或大小无效");}
    auto length=number(file,"bytes");if(length>ArchiveLimits::file||total>ArchiveLimits::expanded-length)throw Error("archive_quota","归档超过单文件16GiB或解包总量64GiB上限");if((name=="record.json"&&length>4*1024*1024)||(name=="schema.json"&&length>64*1024))throw Error("archive_metadata_quota","归档元数据超过解析上限");total+=length;
    auto hash=file.at("sha256").get<std::string>();if(hash.size()!=64||hash.find_first_not_of("0123456789abcdef")!=std::string::npos)throw Error("archive_manifest","归档文件SHA-256格式无效");}
  if(!expected.empty()||(layout=="sqlite_snapshot_v1"&&manifest.value("aprof_format_version",0)==1&&seen.size()!=2))throw Error("archive_manifest","归档缺少预期元数据/SQLite文件");
  if(layout=="row_blocks_v1"){
    if(!manifest.contains("table_rows")||!manifest["table_rows"].is_object()||manifest["table_rows"].size()!=3)throw Error("archive_manifest","独立块缺少表级行数索引");
    std::map<std::string,uint64_t> totals{{"samples",0},{"markers",0},{"frames",0}};std::vector<std::pair<uint64_t,uint64_t>> sequences;
    for(auto&file:manifest["files"])if(file.contains("table")){auto table=file.at("table").get<std::string>();auto rows=number(file,"rows");if(rows>UINT64_MAX-totals[table])throw Error("archive_manifest","独立块行数溢出");totals[table]+=rows;if(number(file,"host_end_ns")>INT64_MAX)throw Error("archive_manifest","独立块时间超出SQLite范围");if(table!="markers"&&number(file,"sequence_end")>INT64_MAX)throw Error("archive_manifest","独立块序号超出SQLite范围");if(table=="samples")sequences.emplace_back(number(file,"sequence_begin"),number(file,"sequence_end"));}
    for(auto&[table,rows]:totals)if(rows!=number(manifest["table_rows"],table.c_str()))throw Error("archive_manifest","独立块表级行数与块声明不一致");std::sort(sequences.begin(),sequences.end());for(size_t index=1;index<sequences.size();index++)if(sequences[index].first<=sequences[index-1].second)throw Error("archive_manifest","采样块序号范围重叠");
  }
}
}
