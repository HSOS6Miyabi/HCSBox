// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeControlProtocol.h"
#include <Mile.Project.Version.h>
#include <cstring>

namespace NanaBox::RuntimeBuild
{
// Read the mapped image, never the possibly replaced file at ImagePath. Cache
// once per process; polling status performs no executable reads or hashing.
inline nlohmann::json const& Current() noexcept
{
    static auto const identity = []()
    {
        nlohmann::json result = {{"Known",false},{"Version",winrt::to_string(MILE_PROJECT_DOT_VERSION_STRING)},
            {"BuildId",nullptr},{"SourceRevision",nullptr},{"ProcessId",::GetCurrentProcessId()}};
        try
        {
            result["ProcessCreationTime"]=RuntimeControlDetail::CreationTime(::GetCurrentProcess());
            std::wstring path(32768,L'\0');DWORD size=static_cast<DWORD>(path.size());
            if(::QueryFullProcessImageNameW(::GetCurrentProcess(),0,path.data(),&size))
            {path.resize(size);result["ImagePath"]=winrt::to_string(path);}
#ifdef NANABOX_SOURCE_REVISION
            result["SourceRevision"]=NANABOX_SOURCE_REVISION;
#endif
            auto base=reinterpret_cast<BYTE const*>(::GetModuleHandleW(nullptr));
            auto dos=reinterpret_cast<IMAGE_DOS_HEADER const*>(base);
            if(!base||dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0)return result;
            auto nt=reinterpret_cast<IMAGE_NT_HEADERS const*>(base+dos->e_lfanew);
            if(nt->Signature!=IMAGE_NT_SIGNATURE)return result;
            auto imageSize=nt->OptionalHeader.SizeOfImage;
            auto inside=[&](DWORD offset,DWORD length){return offset<=imageSize&&length<=imageSize-offset;};
            result["PeTimestamp"]=nt->FileHeader.TimeDateStamp;
            result["ImageSize"]=imageSize;
            if(nt->OptionalHeader.NumberOfRvaAndSizes<=IMAGE_DIRECTORY_ENTRY_DEBUG)return result;
            auto const& directory=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
            if(!inside(directory.VirtualAddress,directory.Size))return result;
            auto debug=reinterpret_cast<IMAGE_DEBUG_DIRECTORY const*>(base+directory.VirtualAddress);
            for(DWORD index=0;index<directory.Size/sizeof(IMAGE_DEBUG_DIRECTORY);++index)
            {
                auto const& entry=debug[index];
                if(entry.Type!=IMAGE_DEBUG_TYPE_CODEVIEW||entry.SizeOfData<24||!inside(entry.AddressOfRawData,entry.SizeOfData))continue;
                auto data=base+entry.AddressOfRawData;
                if(std::memcmp(data,"RSDS",4))continue;
                // GUID + age only: the PDB record's private build path is never exposed.
                std::string id;constexpr char hex[]="0123456789abcdef";
                for(unsigned i=4;i<24;++i){id+=hex[data[i]>>4];id+=hex[data[i]&15];}
                result["BuildId"]=id;result["Known"]=true;break;
            }
        }
        catch(...) {} // Diagnostics cannot disable lifecycle operations.
        return result;
    }();
    return identity;
}
inline std::wstring Describe(nlohmann::json const& worker)
{
    auto const& client=Current();
    auto text=[](nlohmann::json const& value,char const* key)
    {auto it=value.find(key);return it!=value.end()&&it->is_string()?it->get<std::string>():std::string("unknown");};
    auto summary=[&](nlohmann::json const& value)
    {auto id=text(value,"BuildId");return text(value,"Version")+" / "+id.substr(0,12);};
    std::string diagnostic="Client "+summary(client)+"; worker "+summary(worker);
    auto known=[](nlohmann::json const& value)
    {return value.is_object()&&value.contains("Known")&&value.at("Known").is_boolean()&&value.at("Known").get<bool>()&&value.contains("BuildId")&&value.at("BuildId").is_string();};
    if(!known(worker)||!known(client))diagnostic+=" (build identity unknown)";
    else if(client.at("BuildId")!=worker.at("BuildId")||text(client,"Version")!=text(worker,"Version"))
        diagnostic+=" (version/build mismatch; worker restart required to use client build)";
    else diagnostic+=" (same build)";
    auto source=text(worker,"SourceRevision");
    if(source=="unknown")diagnostic+="; worker source unknown";
    else { diagnostic+="; worker source "+source.substr(0,12);
        if(text(client,"SourceRevision")!="unknown"&&source!=text(client,"SourceRevision"))diagnostic+=" (source mismatch)"; }
    return std::wstring(winrt::to_hstring(diagnostic).c_str());
}
}
