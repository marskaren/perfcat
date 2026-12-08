#pragma once
#ifdef _WIN32
#include <objbase.h>
#include <objidl.h>
#include <xmllite.h>
#include <atomic>

// XmlLite consumes the open ZIP entry incrementally; no XML part is buffered
// in memory and external entities/DTDs are never enabled.
class ZipXmlStream final : public ISequentialStream {
  std::atomic<ULONG> references_{1};
  unzFile zip_;
public:
  explicit ZipXmlStream(unzFile zip):zip_(zip){}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void**out) override {
    if(!out)return E_POINTER;*out=nullptr;
    if(iid==__uuidof(IUnknown)||iid==__uuidof(ISequentialStream)){*out=static_cast<ISequentialStream*>(this);AddRef();return S_OK;}
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override{return ++references_;}
  ULONG STDMETHODCALLTYPE Release() override{auto left=--references_;if(!left)delete this;return left;}
  HRESULT STDMETHODCALLTYPE Read(void*buffer,ULONG requested,ULONG*read) override {
    const auto count=unzReadCurrentFile(zip_,buffer,requested);if(read)*read=count<0?0:static_cast<ULONG>(count);
    if(count<0)return STG_E_READFAULT;return static_cast<ULONG>(count)==requested?S_OK:S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE Write(const void*,ULONG,ULONG*) override{return STG_E_ACCESSDENIED;}
};
inline void validate_open_xml(unzFile zip,const std::string&name,const std::function<void()>&checkpoint={}){
  IXmlReader* reader=nullptr;
  if(FAILED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(&reader),nullptr)))throw Error("xlsx_validation","无法建立XML校验器");
  auto input=new ZipXmlStream(zip);
  try{
    if(FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit))||FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth,256))||FAILED(reader->SetInput(input)))throw Error("xlsx_validation","无法读取Excel XML部件");
    XmlNodeType type{};HRESULT result;bool root=false;size_t nodes=0;
    while((result=reader->Read(&type))==S_OK){if(checkpoint&&++nodes%4096==0)checkpoint();if(type==XmlNodeType_Element&&!root){root=true;const wchar_t*local=nullptr;reader->GetLocalName(&local,nullptr);std::wstring expected;
      if(name=="[Content_Types].xml")expected=L"Types";else if(name=="xl/workbook.xml")expected=L"workbook";else if(name.ends_with(".rels"))expected=L"Relationships";else if(name.starts_with("xl/worksheets/"))expected=L"worksheet";
      if(!expected.empty()&&(!local||expected!=local))throw Error("xlsx_validation","Excel XML根元素不匹配");}}
    if(result!=S_FALSE||!root)throw Error("xlsx_validation","Excel XML结构不完整或包含无效内容");
    reader->Release();input->Release();
  }catch(...){reader->Release();input->Release();throw;}
}
#endif
