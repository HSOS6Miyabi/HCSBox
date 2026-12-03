// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerTypedOptions.h"
#include "HcsLayerVmStorageScope.h"
#include "HcsLayerStore.h"
#include "CheckpointArtifactMaintenance.h"
#include <aclapi.h>
#include <sddl.h>
#include <map>

namespace NanaBox::ContainerOptions
{
inline bool NativeMappingPathEqual(std::string const& a,std::string const& b)
{
    auto decode=[](std::string const& value)
    {
        Require(!value.empty()&&value.size()<=32760,"Mapped path exceeds its comparison bound");
        auto length=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
        winrt::check_bool(length>0);std::wstring wide(static_cast<std::size_t>(length),L'\0');
        winrt::check_bool(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),wide.data(),length)==length);return wide;
    };
    auto left=decode(a),right=decode(b);
    auto compared=::CompareStringOrdinal(left.data(),static_cast<int>(left.size()),right.data(),static_cast<int>(right.size()),TRUE);
    winrt::check_bool(compared!=0);return compared==CSTR_EQUAL;
}
inline void EnsureNativeMappingPathComparer()
{InstallMappingPathComparer(&NativeMappingPathEqual);}
inline std::string MappingIdentity(HANDLE handle)
{
    FILE_ID_INFO id{};winrt::check_bool(::GetFileInformationByHandleEx(handle,FileIdInfo,&id,sizeof(id)));
    static char const hex[]="0123456789abcdef";std::string result;
    auto append=[&](void const* bytes,std::size_t count){auto p=static_cast<unsigned char const*>(bytes);for(std::size_t i=0;i<count;++i){result+=hex[p[i]>>4];result+=hex[p[i]&15];}};
    append(&id.VolumeSerialNumber,sizeof(id.VolumeSerialNumber));append(id.FileId.Identifier,sizeof(id.FileId.Identifier));return result;
}
inline std::string MappingCaller()
{
    EnsureNativeMappingPathComparer();HostCpuGroups::RequireAdministrator();winrt::handle token;
    if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
    {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
    DWORD count=0;::GetTokenInformation(token.get(),TokenUser,nullptr,0,&count);Require(count&&count<=65536,"Invalid caller token");
    std::vector<BYTE> bytes(count);winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,bytes.data(),count,&count));
    PWSTR raw=nullptr;winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid,&raw));
    struct Free{PWSTR P;~Free(){::LocalFree(P);}}free{raw};return winrt::to_string(raw);
}
struct DirectoryMappingLease
{
    HcsLayers::VmStorageScope InternalScope;std::vector<winrt::handle> Pins;std::string Identity;
    DirectoryMappingLease(std::string const& requested,bool readOnly)
    {
        MappingPath(requested);(void)MappingCaller();auto path=std::wstring(winrt::to_hstring(requested));
        // The layer-store gate is independent of whether its catalog exists.
        InternalScope.Path(path,L".",true);CheckpointMaintenance::RequireDirectoryAllowed(path);
        auto contains=[](std::wstring const& a,std::wstring const& b){return HcsLayers::VmStorageScope::Contains(a,b);};
        auto reserved=[&](std::wstring const& protectedPath){Require(!contains(protectedPath,path)&&!contains(path,protectedPath),"A system, application or user-settings directory cannot be exposed to a container");};
        std::vector<wchar_t> windows(32768);auto count=::GetWindowsDirectoryW(windows.data(),static_cast<UINT>(windows.size()));Require(count&&count<windows.size(),"Windows directory unavailable");reserved(windows.data());
        // Do not turn an administrator's elevation into system-directory export
        // authority. Use an ordinary data subdirectory chosen by this caller.
        for(auto folder:{&FOLDERID_ProgramFiles,&FOLDERID_ProgramFilesX86,&FOLDERID_ProgramData,&FOLDERID_LocalAppData,&FOLDERID_RoamingAppData})
        {
            PWSTR raw=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(*folder,KF_FLAG_DEFAULT,nullptr,&raw));
            struct Free{PWSTR P;~Free(){::CoTaskMemFree(P);}}free{raw};reserved(raw);
        }
        std::vector<std::filesystem::path> chain;for(auto current=std::filesystem::path(path);!current.empty();)
        {Require(chain.size()<128,"Directory nesting exceeds its bound");chain.push_back(current);auto parent=current.parent_path();if(parent==current)break;current=std::move(parent);}
        for(auto it=chain.rbegin();it!=chain.rend();++it)
        {
            winrt::handle pin(::CreateFileW(it->c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(pin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO tag{};FILE_STANDARD_INFO standard{};
            winrt::check_bool(::GetFileInformationByHandleEx(pin.get(),FileAttributeTagInfo,&tag,sizeof(tag)));winrt::check_bool(::GetFileInformationByHandleEx(pin.get(),FileStandardInfo,&standard,sizeof(standard)));
            Require((tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&!standard.DeletePending,"Mapped directories and ancestors must exist without reparse points");Pins.push_back(std::move(pin));
        }
        std::vector<wchar_t> normalized(32768);auto length=::GetFinalPathNameByHandleW(Pins.back().get(),normalized.data(),static_cast<DWORD>(normalized.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        Require(length&&length<normalized.size(),"Mapped directory final path is unavailable");std::wstring final(normalized.data(),length);
        if(final.rfind(L"\\\\?\\",0)==0)final.erase(0,4);
        Require(::CompareStringOrdinal(path.c_str(),-1,final.c_str(),-1,TRUE)==CSTR_EQUAL,"Select the canonical directory path; short-name and device aliases are refused");
        Identity=MappingIdentity(Pins.back().get());
        // Open with the actual data access required; metadata access is not an
        // authorization grant. This runs under the authenticated caller token.
        winrt::handle access(::CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_TRAVERSE|(readOnly?0:FILE_ADD_FILE|FILE_ADD_SUBDIRECTORY|FILE_DELETE_CHILD),FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(access.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();Require(MappingIdentity(access.get())==Identity,"Directory identity changed during admission");
    }
};
inline MappedDirectory SelectMappedDirectory(std::string const& host,std::string const& destination,bool readOnly)
{MappingPath(destination);DirectoryMappingLease lease(host,readOnly);return {host,destination,lease.Identity,readOnly};}
inline Json ReadPipeExports(HcsLayers::Store& store)
{
    auto path=store.RootPath()/L"container-pipe-exports.json";auto attributes=::GetFileAttributesW(path.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES){if(::GetLastError()==ERROR_FILE_NOT_FOUND)return Json{{"Version",1},{"Revision",0},{"Exports",Json::array()}};winrt::throw_last_error();}
    auto data=Json::parse(RuntimeStorage::ReadProtectedText(path,1024*1024));ValidatePipeExports(data);return data;
}

struct PipeProviderLease
{
    winrt::handle Process;Json Witness;
    PipeProviderLease(std::string const& path,std::string const& owner)
    {
        auto canonical=PublicExportPath(path);PipeExportUser(owner);Require(MappingCaller()==owner,"Pipe export owner differs from caller");
        // This is a short identity probe, never an instance-consuming lifetime
        // pin. Providers must support probe connections that close without I/O.
        winrt::handle pipe(::CreateFileW(winrt::to_hstring(canonical).c_str(),GENERIC_READ|GENERIC_WRITE|READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr));
        if(pipe.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();Require(::GetFileType(pipe.get())==FILE_TYPE_PIPE,"The selected export is not a pipe");
        ULONG pid=0;winrt::check_bool(::GetNamedPipeServerProcessId(pipe.get(),&pid));Require(pid&&pid!=::GetCurrentProcessId(),"Do not export this manager's internal IPC");
        Process.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid));if(!Process)winrt::throw_last_error();
        FILETIME creation{},exit{},kernel{},user{};winrt::check_bool(::GetProcessTimes(Process.get(),&creation,&exit,&kernel,&user));Require(::WaitForSingleObject(Process.get(),0)==WAIT_TIMEOUT,"Pipe provider has exited");
        winrt::handle token;winrt::check_bool(::OpenProcessToken(Process.get(),TOKEN_QUERY,token.put()));DWORD count=0;::GetTokenInformation(token.get(),TokenUser,nullptr,0,&count);Require(count&&count<=65536,"Invalid pipe provider token");
        std::vector<BYTE> bytes(count);winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,bytes.data(),count,&count));auto sid=reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid;
        PWSTR raw=nullptr;winrt::check_bool(::ConvertSidToStringSidW(sid,&raw));struct SidFree{PWSTR P;~SidFree(){::LocalFree(P);}}sidFree{raw};Require(winrt::to_string(raw)==owner,"Only an existing caller-owned local pipe provider can be exported");
        PSID descriptorOwner=nullptr;PACL dacl=nullptr;PSECURITY_DESCRIPTOR security=nullptr;
        winrt::check_win32(::GetSecurityInfo(pipe.get(),SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&descriptorOwner,nullptr,&dacl,nullptr,&security));
        struct SecurityFree{PSECURITY_DESCRIPTOR P;~SecurityFree(){::LocalFree(P);}}securityFree{security};Require(descriptorOwner&&::EqualSid(descriptorOwner,sid)&&dacl,"The selected export pipe must have an explicit caller-owned ACL");
        BYTE systemSid[SECURITY_MAX_SID_SIZE],adminSid[SECURITY_MAX_SID_SIZE];DWORD size=sizeof(systemSid);winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid,nullptr,systemSid,&size));size=sizeof(adminSid);winrt::check_bool(::CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,adminSid,&size));
        for(DWORD i=0;i<dacl->AceCount;++i)
        {
            void* rawAce=nullptr;winrt::check_bool(::GetAce(dacl,i,&rawAce));auto header=static_cast<ACE_HEADER*>(rawAce);
            Require(header->AceType==ACCESS_ALLOWED_ACE_TYPE||header->AceType==ACCESS_DENIED_ACE_TYPE,"Unsupported export pipe ACL ACE");
            if(header->AceType==ACCESS_ALLOWED_ACE_TYPE){auto ace=static_cast<ACCESS_ALLOWED_ACE*>(rawAce);auto principal=reinterpret_cast<PSID>(&ace->SidStart);Require(::EqualSid(principal,sid)||::EqualSid(principal,systemSid)||::EqualSid(principal,adminSid),"The export pipe grants access outside its selected owner, SYSTEM and administrators");}
        }
        static char const hex[]="0123456789abcdef";std::string stamp;auto p=reinterpret_cast<BYTE const*>(&creation);for(unsigned i=0;i<sizeof(creation);++i){stamp+=hex[p[i]>>4];stamp+=hex[p[i]&15];}
        ULONG after=0;winrt::check_bool(::GetNamedPipeServerProcessId(pipe.get(),&after));Require(after==pid&&::WaitForSingleObject(Process.get(),0)==WAIT_TIMEOUT,"Pipe server changed during identity probe");
        Witness={{"HostPath",canonical},{"ServerPid",pid},{"ServerCreationTime",stamp},{"ServerOwnerSid",owner}};
    }
};
class NativePipeExportEffects final:public PipeExportEffects
{
    HcsLayers::Store& Store;
public:
    explicit NativePipeExportEffects(HcsLayers::Store& store):Store(store){}
    Json ReadLocked()override{return ReadPipeExports(Store);}
    void SaveLocked(Json const& data)override{ValidatePipeExports(data);Store.WriteMetadata(Store.RootPath()/L"container-pipe-exports.json",data);}
    PipeExportObservation Observe(std::string const& path,std::string const& owner)override
    {auto lease=std::make_shared<PipeProviderLease>(path,owner);return {lease->Witness,lease};}
};
inline Json RegisterPublicPipeExport(HcsLayers::Store& store,std::string const& path,std::uint64_t expectedRevision)
{NativePipeExportEffects effects(store);return RegisterPipeExport(effects,path,MappingCaller(),HcsNamespaceIdentity::NewKernelId(),expectedRevision);}
class NativeMappingAuthority final:public MappingAuthority
{
    HcsLayers::Store& Store;std::string Owner;
public:
    NativeMappingAuthority(HcsLayers::Store& store,std::string owner):Store(store),Owner(std::move(owner)){Require(MappingCaller()==Owner,"Mapped resource caller does not own this container");}
    MappingAdmission Directory(MappedDirectory const& row)override
    {auto lease=std::make_shared<DirectoryMappingLease>(row.HostPath,row.ReadOnly);Require(lease->Identity==row.Identity,"Selected mapped directory was replaced; select it again");return {row.HostPath,lease};}
    MappingAdmission Pipe(MappedPipe const& selected)override
    {
        auto row=OwnedPipeExport(ReadPipeExports(Store),selected.ExportId,Owner);
        auto lease=std::make_shared<PipeProviderLease>(row.at("HostPath").get<std::string>(),Owner);auto expected=row;expected.erase("Id");expected.erase("OwnerSid");Require(lease->Witness==expected,"Public pipe provider changed; retain this operation for recovery");return {row.at("HostPath").get<std::string>(),lease};
    }
};
// This process-lifetime table is intentionally retained across failures and
// uncertain HCS outcomes. Only exact scoped absence proof permits release.
struct RetainedMappings {std::string Epoch,RuntimeId;std::shared_ptr<AdmittedMappings> Pins;};
inline std::map<std::string,RetainedMappings>& MappingLifetimes(){static auto table=new std::map<std::string,RetainedMappings>();return *table;}
inline void RetainMappings(Json const& item,std::shared_ptr<AdmittedMappings> pins)
{
    if(pins->Native.empty())return;
    auto id=item.at("Id").get<std::string>(),epoch=item.at("Epoch").get<std::string>();auto& table=MappingLifetimes();auto existing=table.find(id);
    Require(existing==table.end()||existing->second.Epoch==epoch,"A prior container incarnation retains mapped resources");if(existing==table.end())table.emplace(id,RetainedMappings{epoch,item.at("RuntimeId").get<std::string>(),std::move(pins)});
}
inline void ReleaseAbsentMappings(Json const& item)
{auto& table=MappingLifetimes();auto found=table.find(item.at("Id").get<std::string>());if(found==table.end())return;Require(found->second.Epoch==item.at("Epoch").get<std::string>(),"Mapping lifetime epoch changed");table.erase(found);}
}
