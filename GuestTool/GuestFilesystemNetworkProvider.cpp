// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Microsoft NP API handles discovery; WinFsp Launch owns filesystem lifetime.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
// Match the frontend's compatibility declaration for SDKs that expose only
// NTSTATUS. WinFsp's directory-buffer declarations also need its pointer type.
typedef NTSTATUS* PNTSTATUS;
#include <npapi.h>
#pragma comment(lib,"mpr.lib")
#include <winfsp/winfsp.h>
#include <winrt/base.h>
#include "../NanaBox/GuestFilesystemInventoryRpc.h"
#include "GuestFilesystemBootstrap.h"
#include "GuestFilesystemSessionSupport.h"
#include "GuestFilesystemVolumeList.h"
#include <map>
#include <mutex>
#include <limits>
#include <chrono>
#include <iterator>
#include <cstring>
#include <optional>
#include <set>
#include <algorithm>

#ifndef NANABOX_NETWORK_TYPE
#error Supply a provider-specific network type; do not borrow another provider's type.
#endif
static_assert((NANABOX_NETWORK_TYPE & 0xffff0000u)!=0,"A provider network type is required");

namespace
{
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    constexpr wchar_t Provider[]=L"NanaBox Guest Files";
    constexpr wchar_t Server[]=L"\\\\vm$";
    constexpr wchar_t MappingRoot[]=L"SOFTWARE\\NanaBox\\GuestFilesystemNamespace";
    thread_local wchar_t const* ConnectionStage=L"validate connection request";
    DWORD ConnectionFailure(DWORD error)
    {
        auto message=L"Guest filesystem connection failed at: "+std::wstring(ConnectionStage)+L". Native error "+std::to_wstring(error)+L".";
        // The documented provider-side TLS error API; this performs no browse,
        // connection or filesystem request and does not reenter NP dispatch.
        ::WNetSetLastErrorW(error,message.data(),const_cast<PWSTR>(Provider));
        return WN_EXTENDED_ERROR;
    }
    template<class F>DWORD ConnectionBoundary(F&& action)noexcept
    {
        ConnectionStage=L"validate connection request";
        try{return action();}
        catch(NanaBox::WinFsp::LauncherError const& error)
        {try{return ConnectionFailure(error.Error?error.Error:static_cast<DWORD>(error.Status));}catch(...){return WN_OUT_OF_MEMORY;}}
        catch(Hosted::Failure const& error)
        {try{return ConnectionFailure(error.Code);}catch(...){return WN_OUT_OF_MEMORY;}}
        catch(winrt::hresult_error const& error)
        {try{return ConnectionFailure(HRESULT_FACILITY(error.code())==FACILITY_WIN32?HRESULT_CODE(error.code()):static_cast<DWORD>(error.code()));}catch(...){return WN_OUT_OF_MEMORY;}}
        catch(std::bad_alloc const&){return WN_OUT_OF_MEMORY;}
        catch(...){try{return ConnectionFailure(WN_ACCESS_DENIED);}catch(...){return WN_OUT_OF_MEMORY;}}
    }
    struct Resource {std::wstring Remote;bool Container=false;};
    struct Enumeration
    {
        std::vector<Resource> Items;size_t Cursor=0;
        nlohmann::json Snapshot=nullptr;
        std::chrono::steady_clock::time_point Expires=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    };
    std::mutex Gate;
    std::map<ULONG_PTR,Enumeration> Enumerations;
    ULONG_PTR NextHandle=0;
    bool Equal(std::wstring_view a,std::wstring_view b)
    {return a.size()==b.size()&&CSTR_EQUAL==::CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE);}
    std::wstring Text(wchar_t const* value)
    {
        if(!value)return {};
        auto length=wcsnlen_s(value,32768);
        if(length==32768)throw Hosted::Failure("Network name is too long",WN_BAD_NETNAME);
        return {value,length};
    }
    // Route before inventory access: unrelated UNC requests never start work.
    bool Ours(std::wstring_view value)
    {return value.size()>=5&&Equal(value.substr(0,5),Server)&&(value.size()==5||value[5]==L'\\');}
    void OrdinaryCaller()
    {
        NanaBox::WinFsp::Launcher::RequireDecoderContext();
        Hosted::Handle thread,token;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw Hosted::Failure("Network discovery does not accept impersonation");
        if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify caller");
        DWORD bytes=0,app=0,session=0;
        if(::IsTokenRestricted(token.Value)||!::GetTokenInformation(token.Value,TokenIsAppContainer,&app,sizeof(app),&bytes)||app||
            !::GetTokenInformation(token.Value,TokenSessionId,&session,sizeof(session),&bytes)||!session)
            throw Hosted::Failure("An ordinary interactive user is required");
    }
    using Clock=std::chrono::steady_clock;
    nlohmann::json Inventory(Clock::time_point limit=Clock::time_point::max());
    nlohmann::json Resolve(std::wstring_view remote,Clock::time_point limit=Clock::time_point::max())
    {
        if(!Ours(remote)||remote.size()<=6)throw Hosted::Failure("Unknown guest resource",WN_BAD_NETNAME);
        auto end=remote.find(L'\\',6);auto alias=remote.substr(6,end==remote.npos?remote.size()-6:end-6);
        auto inventory=Inventory(limit);
        for(auto const& item:inventory.at("Items"))
            if(Equal(alias,winrt::to_hstring(item.at("Alias").get<std::string>()).c_str()))return item;
        throw Hosted::Failure("Guest resource is unavailable",WN_BAD_NETNAME);
    }
    Resource Share(nlohmann::json const& item)
    {return {std::wstring(Server)+L"\\"+winrt::to_hstring(item.at("Alias").get<std::string>()).c_str(),false};}
    size_t Bytes(Resource const& value)
    {return sizeof(NETRESOURCEW)+(value.Remote.size()+1+std::size(Provider))*sizeof(wchar_t);}
    void Pack(Resource const& value,NETRESOURCEW& output,BYTE*& tail)
    {
        output={};output.dwScope=RESOURCE_GLOBALNET;output.dwType=RESOURCETYPE_DISK;
        output.dwDisplayType=value.Container?RESOURCEDISPLAYTYPE_SERVER:RESOURCEDISPLAYTYPE_SHARE;
        output.dwUsage=value.Container?RESOURCEUSAGE_CONTAINER:RESOURCEUSAGE_CONNECTABLE;
        auto copy=[&](std::wstring_view text)
        {
            tail-=(text.size()+1)*sizeof(wchar_t);auto result=reinterpret_cast<wchar_t*>(tail);
            memcpy(result,text.data(),text.size()*sizeof(wchar_t));result[text.size()]=0;return result;
        };
        output.lpRemoteName=copy(value.Remote);output.lpProvider=copy(Provider);
    }
    DWORD One(Resource const& value,LPVOID buffer,LPDWORD size,std::wstring_view suffix={},LPWSTR* system=nullptr)
    {
        if(!size)return WN_BAD_POINTER;
        auto needed=Bytes(value)+(suffix.empty()?0:(suffix.size()+1)*sizeof(wchar_t));
        if(*size<needed||!buffer){*size=static_cast<DWORD>(needed);return WN_MORE_DATA;}
        auto tail=static_cast<BYTE*>(buffer)+needed;
        if(system)
        {
            *system=nullptr;
            if(!suffix.empty())
            {
                tail-=(suffix.size()+1)*sizeof(wchar_t);*system=reinterpret_cast<wchar_t*>(tail);
                memcpy(*system,suffix.data(),suffix.size()*sizeof(wchar_t));(*system)[suffix.size()]=0;
            }
        }
        Pack(value,*static_cast<NETRESOURCEW*>(buffer),tail);*size=static_cast<DWORD>(needed);return WN_SUCCESS;
    }
    template<class F>DWORD Boundary(F&& action)noexcept
    {
        try{return action();}
        catch(Hosted::Failure const& error){return error.Code;}
        catch(std::bad_alloc const&){return WN_OUT_OF_MEMORY;}
        catch(winrt::hresult_error const& error)
        {return HRESULT_FACILITY(error.code())==FACILITY_WIN32?HRESULT_CODE(error.code()):WN_NET_ERROR;}
        catch(...){return WN_ACCESS_DENIED;}
    }
    struct Key
    {
        HKEY Value=nullptr;Key()=default;Key(Key const&)=delete;Key& operator=(Key const&)=delete;
        Key(Key&& other)noexcept:Value(std::exchange(other.Value,nullptr)){}
        ~Key(){if(Value)::RegCloseKey(Value);}
    };
    // The installer grants users read-only access. Check every key again here;
    // a copied or user-writable mapping must never select a Launcher profile.
    void TrustedKey(HKEY key)
    {
        PSID owner=nullptr;PACL acl=nullptr;Hosted::Local descriptor;
        auto code=::GetSecurityInfo(key,SE_REGISTRY_KEY,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
            &owner,nullptr,&acl,nullptr,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value));
        if(code||!owner||!acl)throw Hosted::Failure("Cannot inspect namespace registration");
        auto trusted=[](PSID sid){return ::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid);};
        if(!trusted(owner))throw Hosted::Failure("Untrusted namespace registration owner");
        GENERIC_MAPPING mapping{KEY_READ,KEY_WRITE,KEY_EXECUTE,KEY_ALL_ACCESS};
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* raw=nullptr;if(!::GetAce(acl,i,&raw))throw Hosted::Failure("Invalid namespace permissions");
            auto header=static_cast<ACE_HEADER*>(raw);if(header->AceFlags&INHERIT_ONLY_ACE)continue;
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw Hosted::Failure("Unsupported namespace permissions");
            auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=ace->Mask;::MapGenericMask(&mask,&mapping);
            if((mask&(KEY_SET_VALUE|KEY_CREATE_SUB_KEY|KEY_CREATE_LINK|DELETE|WRITE_DAC|WRITE_OWNER))&&!trusted(&ace->SidStart))
                throw Hosted::Failure("Namespace registration is writable by an untrusted user");
        }
    }
    Key OpenKey(std::wstring const& path)
    {
        Key result;
        auto code=::RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),REG_OPTION_OPEN_LINK,KEY_READ|READ_CONTROL|KEY_WOW64_64KEY,&result.Value);
        if(code)throw Hosted::Failure("No provisioned namespace mapping",code);
        DWORD type=0,bytes=0;code=::RegQueryValueExW(result.Value,L"SymbolicLinkValue",nullptr,&type,nullptr,&bytes);
        if(code!=ERROR_FILE_NOT_FOUND)throw Hosted::Failure("Registry links cannot map guest files");
        TrustedKey(result.Value);return result;
    }
    std::wstring Read(Key const& key,wchar_t const* name)
    {
        wchar_t text[256]{};DWORD bytes=sizeof(text);
        if(::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_SZ,nullptr,text,&bytes)||bytes<sizeof(wchar_t)||bytes>sizeof(text)||
            bytes%sizeof(wchar_t)||text[bytes/sizeof(wchar_t)-1]||wcsnlen_s(text,std::size(text))!=bytes/sizeof(wchar_t)-1)
            throw Hosted::Failure("Invalid namespace profile mapping");
        return text;
    }
    struct Mapping {std::wstring Profile,Instance,Service;};
    void Owned(Key const& key)
    {
        if(Read(key,L"NanaBoxOwner")!=L"NanaBox.GuestFilesystem.Namespace.v1")
            throw Hosted::Failure("Foreign namespace registration");
    }
    void ServiceName(std::wstring const& name)
    {
        if((name!=L"NanaBox.Runtime"&&name.rfind(L"NanaBox.Runtime.Test-",0)!=0)||name.size()>128||
            !std::all_of(name.begin(),name.end(),[](wchar_t c){return(c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||
                (c>=L'0'&&c<=L'9')||c==L'.'||c==L'-';}))throw Hosted::Failure("Invalid namespace runtime service");
    }
    std::map<std::wstring,Mapping> Mappings()
    {
        Hosted::Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify namespace account");
        auto root=OpenKey(MappingRoot);Owned(root);
        auto userPath=std::wstring(MappingRoot)+L"\\"+Hosted::Sid(token.Value);auto user=OpenKey(userPath);Owned(user);
        std::map<std::wstring,Mapping> mappings;std::set<std::wstring> services;
        for(DWORD index=0;;++index)
        {
            wchar_t name[40]{};DWORD length=ARRAYSIZE(name);
            auto code=::RegEnumKeyExW(user.Value,index,name,&length,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)break;
            if(code||index>=256)throw Hosted::Failure("Invalid or oversized namespace mapping set");
            auto id=Hosted::Guid(std::wstring(name,length));
            auto key=OpenKey(userPath+L"\\"+id);Owned(key);
            auto service=Read(key,L"RuntimeService");ServiceName(service);
            services.emplace(service);if(services.size()>8)throw Hosted::Failure("Too many namespace runtime services");
            if(!mappings.emplace(id,Mapping{Hosted::Guid(Read(key,L"Profile")),Hosted::Guid(Read(key,L"Instance")),service}).second)
                throw Hosted::Failure("Duplicate namespace registration identity");
        }
        return mappings;
    }
    nlohmann::json Inventory(Clock::time_point limit)
    {
        OrdinaryCaller();auto mappings=Mappings();std::set<std::wstring> services,aliases;
        for(auto const& entry:mappings)services.emplace(entry.second.Service);
        auto deadline=(std::min)(limit,Clock::now()+std::chrono::seconds(30));
        auto items=nlohmann::json::array();
        for(auto const& service:services)
        {
            if(std::chrono::steady_clock::now()>=deadline)throw Hosted::Failure("Namespace browse budget exceeded",ERROR_TIMEOUT);
            auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            if(remaining<=0)throw Hosted::Failure("Namespace browse budget exceeded",ERROR_TIMEOUT);
            auto inventory=NanaBox::GuestFilesystemInventoryRpc::RequestAll(service,static_cast<std::uint32_t>(remaining));
            if(std::chrono::steady_clock::now()>=deadline)throw Hosted::Failure("Namespace browse budget exceeded",ERROR_TIMEOUT);
            for(auto item:inventory.at("Items"))
            {
                auto id=Hosted::Guid(winrt::to_hstring(item.at("Id").get<std::string>()).c_str());
                auto found=mappings.find(id);if(found==mappings.end()||found->second.Service!=service)continue;
                auto alias=std::wstring(winrt::to_hstring(item.at("Alias").get<std::string>()));
                for(auto const& prior:aliases)if(Equal(prior,alias))throw Hosted::Failure("Ambiguous namespace alias");
                aliases.emplace(alias);item["NamespaceRuntimeService"]=winrt::to_string(service);
                item["NamespaceProfile"]=winrt::to_string(found->second.Profile);item["NamespaceInstance"]=winrt::to_string(found->second.Instance);items.push_back(std::move(item));
            }
        }
        auto fresh=Mappings();
        if(fresh.size()!=mappings.size())throw Hosted::Failure("Namespace mappings changed during discovery",ERROR_RETRY);
        for(auto const& entry:mappings)
        {
            auto found=fresh.find(entry.first);
            if(found==fresh.end()||found->second.Service!=entry.second.Service||found->second.Profile!=entry.second.Profile||found->second.Instance!=entry.second.Instance)
                throw Hosted::Failure("Namespace mappings changed during discovery",ERROR_RETRY);
        }
        return {{"Version",1},{"Success",true},{"Complete",true},{"Items",std::move(items)}};
    }
    Mapping Profile(nlohmann::json const& item)
    {
        auto mappings=Mappings();
        auto id=Hosted::Guid(winrt::to_hstring(item.at("Id").get<std::string>()).c_str());
        auto found=mappings.find(id);
        if(found==mappings.end()||winrt::to_string(found->second.Service)!=item.at("NamespaceRuntimeService").get<std::string>()||
            winrt::to_string(found->second.Profile)!=item.at("NamespaceProfile").get<std::string>()||
            winrt::to_string(found->second.Instance)!=item.at("NamespaceInstance").get<std::string>())
            throw Hosted::Failure("Namespace service mapping changed",ERROR_RETRY);
        return found->second;
    }
    HMODULE WinFsp()
    {
        // FspLoad first searches a short DLL name. A network provider cannot
        // change Explorer's global DLL policy, nor trust its working directory.
        // Use only the protected installation's absolute library and retain
        // its image/ancestor pins for the lifetime of the loaded module.
        static std::once_flag once;
        static HMODULE result=nullptr;
        static std::optional<NanaBox::WinFsp::GuestProfiles::PinnedLibrary> pin;
        std::call_once(once,[&]()
        {
            ConnectionStage=L"read WinFsp installation registration";
            auto key=OpenKey(L"SOFTWARE\\WOW6432Node\\WinFsp");
            DWORD bytes=0;
            if(::RegGetValueW(key.Value,nullptr,L"InstallDir",RRF_RT_REG_SZ,nullptr,nullptr,&bytes)||
                bytes<sizeof(wchar_t)||bytes>65536||bytes%sizeof(wchar_t))
                throw Hosted::Failure("WinFsp installation is unavailable",WN_NO_NETWORK);
            std::vector<wchar_t> directory(bytes/sizeof(wchar_t));auto capacity=bytes;
            if(::RegGetValueW(key.Value,nullptr,L"InstallDir",RRF_RT_REG_SZ,nullptr,directory.data(),&bytes)||
                bytes<sizeof(wchar_t)||bytes>capacity||bytes%sizeof(wchar_t)||directory[bytes/sizeof(wchar_t)-1]||
                wcsnlen_s(directory.data(),directory.size())!=bytes/sizeof(wchar_t)-1)
                throw Hosted::Failure("Invalid WinFsp installation");
#if defined(_M_ARM64)
            constexpr wchar_t library[]=L"winfsp-a64.dll";
#else
            constexpr wchar_t library[]=L"winfsp-x64.dll";
#endif
            ConnectionStage=L"pin registered WinFsp side-by-side library";
            // Reuse the desktop session's restricted SxS resolver. Its final
            // target remains inside the registered installation and is pinned
            // with the unchanged no-reparse/ownership policy before loading.
            auto guards=NanaBox::GuestFilesystemSession::PinRegisteredWinFspLibrary(directory.data(),library);
            auto path=guards.Path();
            ConnectionStage=L"load pinned WinFsp library";
            auto module=::LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!module)throw Hosted::Failure("WinFsp runtime could not be loaded",::GetLastError());
            wchar_t actual[32768]{};auto length=::GetModuleFileNameW(module,actual,ARRAYSIZE(actual));
            if(!length||length==ARRAYSIZE(actual)||!Equal(actual,path))
            {::FreeLibrary(module);throw Hosted::Failure("Unexpected WinFsp runtime image");}
            pin.emplace(std::move(guards));result=module;
        });
        return result;
    }
    void StartProfile(HMODULE module,Mapping const& mapping)
    {
        // StartBootstrap's CLI-only self-image requirement intentionally stays
        // in place. Explorer pins the protected executable from that same
        // verified profile and calls the public Launch API as its own user.
        OrdinaryCaller();
        ConnectionStage=L"read bootstrap executable registration";
        auto executable=NanaBox::WinFsp::GuestProfiles::HostedExecutable(mapping.Profile,NanaBox::WinFsp::HostedProfileRole::Bootstrap);
        ConnectionStage=L"pin bootstrap executable installation";
        auto pin=NanaBox::WinFsp::GuestProfiles(module,executable).PinExecutable();
        auto name=NanaBox::WinFsp::GuestProfiles::HostedClassName(mapping.Profile,NanaBox::WinFsp::HostedProfileRole::Bootstrap);
        using Start=LONG(*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        auto start=reinterpret_cast<Start>(::GetProcAddress(module,"FspLaunchStartEx"));
        if(!start)throw Hosted::Failure("WinFsp Launch API is unavailable",ERROR_PROC_NOT_FOUND);
        std::wstring mount=L"*",instance=mapping.Instance;PWSTR args[]{mount.data(),instance.data()};ULONG error=0;
        ConnectionStage=L"request WinFsp launcher start";
        auto status=start(name.data(),instance.data(),2,args,FALSE,TRUE,&error);
        if(status<0||error)throw NanaBox::WinFsp::LauncherError(status,error);
    }
    bool SharePublished(HMODULE module,std::wstring_view remote)
    {
        // NP entry points cannot probe a UNC path: doing so can reenter MPR
        // while its provider dispatch is in progress. Query the WinFsp driver
        // directly instead. Publication is readiness only, never authorization.
        using Query=NTSTATUS(*)(PWSTR,PWCHAR,PSIZE_T);
        auto query=reinterpret_cast<Query>(::GetProcAddress(module,"FspFsctlGetVolumeList"));
        if(!query)throw Hosted::Failure("WinFsp volume enumeration is unavailable",ERROR_PROC_NOT_FOUND);
        wchar_t device[]=L"" FSP_FSCTL_NET_DEVICE_NAME;
        for(size_t capacity=4096;capacity<=1024*1024;capacity*=2)
        {
            std::vector<wchar_t> buffer(capacity/sizeof(wchar_t));SIZE_T bytes=capacity;
            auto status=query(device,buffer.data(),&bytes);
            if(status==static_cast<NTSTATUS>(0xc0000023L))continue;
            if(status<0)throw Hosted::Failure("Cannot enumerate WinFsp volumes",WN_NO_NETWORK);
            if(bytes>capacity||bytes%sizeof(wchar_t))throw Hosted::Failure("Invalid WinFsp volume list",WN_NET_ERROR);
            auto match=NanaBox::GuestFilesystemNamespace::FindPublishedShare(
                std::wstring_view(buffer.data(),bytes/sizeof(wchar_t)),remote,Equal);
            if(match==NanaBox::GuestFilesystemNamespace::VolumeListMatch::Malformed)
                throw Hosted::Failure("Invalid WinFsp volume list",WN_NET_ERROR);
            return match==NanaBox::GuestFilesystemNamespace::VolumeListMatch::Present;
        }
        throw Hosted::Failure("WinFsp volume list exceeds the namespace limit",WN_OUT_OF_MEMORY);
    }
}

DWORD APIENTRY NPGetCaps(DWORD index)
{
    switch(index)
    {
    case WNNC_SPEC_VERSION:return WNNC_SPEC_VERSION51;
    case WNNC_NET_TYPE:return NANABOX_NETWORK_TYPE;
    case WNNC_DRIVER_VERSION:return 0x00010000;
    case WNNC_ENUMERATION:return WNNC_ENUM_GLOBAL|WNNC_ENUM_CONTEXT;
    case WNNC_DIALOG:return WNNC_DLG_GETRESOURCEINFORMATION|WNNC_DLG_GETRESOURCEPARENT;
    case WNNC_CONNECTION:return WNNC_CON_ADDCONNECTION|WNNC_CON_ADDCONNECTION3|WNNC_CON_CANCELCONNECTION;
    case WNNC_START:return 1;
    default:return 0;
    }
}
DWORD APIENTRY NPOpenEnum(DWORD scope,DWORD type,DWORD usage,LPNETRESOURCEW resource,LPHANDLE handle)
{
    return Boundary([&]()->DWORD
    {
        if(!handle)return WN_BAD_POINTER;*handle=nullptr;
        if(scope!=RESOURCE_GLOBALNET&&scope!=RESOURCE_CONTEXT)return WN_NOT_SUPPORTED;
        if(type!=RESOURCETYPE_ANY&&type!=RESOURCETYPE_DISK)return WN_BAD_VALUE;
        auto remote=Text(resource?resource->lpRemoteName:nullptr);
        if(!remote.empty()&&!Ours(remote))return WN_BAD_NETNAME;
        Enumeration value;
        if(remote.empty()){OrdinaryCaller();if(!usage||(usage&RESOURCEUSAGE_CONTAINER))value.Items.push_back({Server,true});}
        else if(Equal(remote,Server)||Equal(remote,std::wstring(Server)+L"\\"))
        {auto inventory=Inventory();value.Snapshot=inventory;for(auto const& item:inventory.at("Items"))if(!usage||(usage&RESOURCEUSAGE_CONNECTABLE))value.Items.push_back(Share(item));}
        else{(void)Resolve(remote);return WN_NOT_CONTAINER;}
        std::lock_guard lock(Gate);
        for(auto current=Enumerations.begin();current!=Enumerations.end();)
            if(current->second.Expires<std::chrono::steady_clock::now())current=Enumerations.erase(current);else ++current;
        if(Enumerations.size()>=64||NextHandle==std::numeric_limits<ULONG_PTR>::max())return WN_OUT_OF_MEMORY;
        auto id=++NextHandle;Enumerations.emplace(id,std::move(value));*handle=reinterpret_cast<HANDLE>(id);return WN_SUCCESS;
    });
}
DWORD APIENTRY NPEnumResource(HANDLE handle,LPDWORD count,LPVOID buffer,LPDWORD size)
{
    return Boundary([&]()->DWORD
    {
        OrdinaryCaller();if(!count||!size)return WN_BAD_POINTER;
        auto requested=*count;*count=0;if(!requested)return WN_BAD_VALUE;
        auto id=reinterpret_cast<ULONG_PTR>(handle);nlohmann::json snapshot;size_t cursor=0;
        {
            std::lock_guard lock(Gate);auto found=Enumerations.find(id);
            if(found==Enumerations.end())return WN_BAD_HANDLE;
            if(found->second.Expires<std::chrono::steady_clock::now()){Enumerations.erase(found);return WN_BAD_HANDLE;}
            snapshot=found->second.Snapshot;cursor=found->second.Cursor;
        }
        // Discovery is never mount authority, but a revoked grant or replaced
        // runtime must not be returned from an old enumeration page either.
        // Do not hold the provider-wide handle lock during authenticated RPC.
        if(!snapshot.is_null()&&Inventory()!=snapshot)
        {std::lock_guard lock(Gate);Enumerations.erase(id);return ERROR_RETRY;}
        std::lock_guard lock(Gate);auto found=Enumerations.find(id);
        if(found==Enumerations.end())return WN_BAD_HANDLE;auto& value=found->second;
        if(value.Cursor!=cursor||value.Snapshot!=snapshot)return ERROR_RETRY;
        if(value.Expires<std::chrono::steady_clock::now()){Enumerations.erase(found);return WN_BAD_HANDLE;}
        if(value.Cursor==value.Items.size())return WN_NO_MORE_ENTRIES;
        size_t used=0,n=0;
        while(n<requested&&value.Cursor+n<value.Items.size())
        {auto bytes=Bytes(value.Items[value.Cursor+n]);if(used+bytes>*size)break;used+=bytes;++n;}
        if(!n||!buffer){*size=static_cast<DWORD>(Bytes(value.Items[value.Cursor]));return WN_MORE_DATA;}
        auto tail=static_cast<BYTE*>(buffer)+used;auto entries=static_cast<NETRESOURCEW*>(buffer);
        for(size_t i=0;i<n;++i)Pack(value.Items[value.Cursor+i],entries[i],tail);
        value.Cursor+=n;*count=static_cast<DWORD>(n);*size=static_cast<DWORD>(used);return WN_SUCCESS;
    });
}
DWORD APIENTRY NPCloseEnum(HANDLE handle)
{
    return Boundary([&]()->DWORD{std::lock_guard lock(Gate);return Enumerations.erase(reinterpret_cast<ULONG_PTR>(handle))?WN_SUCCESS:WN_BAD_HANDLE;});
}
DWORD APIENTRY NPGetResourceInformation(LPNETRESOURCEW resource,LPVOID buffer,LPDWORD size,LPWSTR* system)
{
    return Boundary([&]()->DWORD
    {
        if(!resource||!system)return WN_BAD_POINTER;*system=nullptr;auto remote=Text(resource->lpRemoteName);
        if(!Ours(remote))return WN_BAD_NETNAME;
        if(resource->dwType!=RESOURCETYPE_ANY&&resource->dwType!=RESOURCETYPE_DISK)return WN_BAD_DEV_TYPE;
        if(Equal(remote,Server)||Equal(remote,std::wstring(Server)+L"\\")){(void)Inventory();return One({Server,true},buffer,size);}
        auto item=Resolve(remote);auto end=remote.find(L'\\',6);
        return One(Share(item),buffer,size,end==remote.npos?std::wstring_view{}:std::wstring_view(remote).substr(end),system);
    });
}
DWORD APIENTRY NPGetResourceParent(LPNETRESOURCEW resource,LPVOID buffer,LPDWORD size)
{
    return Boundary([&]()->DWORD
    {
        if(!resource)return WN_BAD_POINTER;auto remote=Text(resource->lpRemoteName);
        if(!Ours(remote))return WN_BAD_NETNAME;
        if(Equal(remote,Server)||Equal(remote,std::wstring(Server)+L"\\"))return WN_NO_MORE_ENTRIES;
        (void)Resolve(remote);return One({Server,true},buffer,size);
    });
}
DWORD APIENTRY NPAddConnection3(HWND,LPNETRESOURCEW resource,LPWSTR password,LPWSTR username,DWORD flags)
{
    return ConnectionBoundary([&]()->DWORD
    {
        if(!resource)return WN_BAD_POINTER;auto remote=Text(resource->lpRemoteName);
        if(!Ours(remote))return WN_BAD_NETNAME;
        if((password&&*password)||(username&&*username))return WN_NOT_SUPPORTED;
        if(flags&CONNECT_DEFERRED)return WN_NOT_SUPPORTED;
        if(resource->dwType!=RESOURCETYPE_ANY&&resource->dwType!=RESOURCETYPE_DISK)return WN_BAD_DEV_TYPE;
        auto local=Text(resource->lpLocalName);if(!local.empty())return WN_NOT_SUPPORTED;
        ConnectionStage=L"resolve live authorized share";
        auto item=Resolve(remote);auto share=Share(item);
        if(!Equal(remote,share.Remote)&&!Equal(remote,share.Remote+L"\\"))return WN_BAD_NETNAME;
        ConnectionStage=L"validate protected share profile";auto mapping=Profile(item);
        ConnectionStage=L"load protected WinFsp runtime";auto module=WinFsp();
        // Observe retirement and replacement within the same initialization
        // budget. Start at most once, and only after Launcher reports absence.
        auto deadline=Clock::now()+std::chrono::milliseconds(Hosted::BootstrapInitializationBudgetMilliseconds);
        bool startAttempted=false;
        while(Clock::now()<deadline)
        {
            ConnectionStage=L"observe bootstrap initialization";
            auto state=Hosted::QueryBootstrap(module,mapping.Profile,mapping.Instance);
            if(!state.InstancePresent)
            {
                if(startAttempted)return ConnectionFailure(WN_NET_ERROR);
                ConnectionStage=L"revalidate share before bootstrap start";
                auto fresh=Resolve(remote,deadline);
                if(fresh!=item)return ERROR_RETRY;
                auto freshMapping=Profile(fresh);
                if(Clock::now()>=deadline)break;
                startAttempted=true;
                ConnectionStage=L"start ordinary-user bootstrap";
                try{StartProfile(module,freshMapping);}
                catch(NanaBox::WinFsp::LauncherError const& error)
                {
                    // Another authorized caller may have started the same
                    // protected instance after our absence check.
                    if(error.Status<0||error.Error!=ERROR_ALREADY_EXISTS)throw;
                    auto existing=Hosted::QueryBootstrap(module,mapping.Profile,mapping.Instance);
                    if(!existing.InstancePresent||existing.Completed)throw;
                }
                continue;
            }
            if(state.Completed&&startAttempted)return ConnectionFailure(WN_NET_ERROR);
            if(!state.Completed&&state.Initialized)
            {
                ConnectionStage=L"query published WinFsp volume";
                if(SharePublished(module,share.Remote))
                {
                    ConnectionStage=L"revalidate connected share";
                    auto fresh=Resolve(remote,deadline);
                    if(fresh!=item)return ERROR_RETRY;
                    auto ready=Hosted::QueryBootstrap(module,mapping.Profile,mapping.Instance);
                    if(Clock::now()>=deadline)break;
                    if(ready.InstancePresent&&ready.Initialized&&!ready.Completed&&SharePublished(module,share.Remote))
                        return WN_SUCCESS;
                }
            }
            auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now());
            if(remaining.count()>0)::Sleep(static_cast<DWORD>((std::min)(remaining,std::chrono::milliseconds(500)).count()));
        }
        ConnectionStage=L"wait for initialized bootstrap and published volume";
        return ConnectionFailure(ERROR_TIMEOUT);
    });
}
DWORD APIENTRY NPAddConnection(LPNETRESOURCEW resource,LPWSTR password,LPWSTR username)
{return NPAddConnection3(nullptr,resource,password,username,0);}
DWORD APIENTRY NPCancelConnection(LPWSTR name,BOOL force)
{
    return Boundary([&]()->DWORD
    {
        auto remote=Text(name);if(!Ours(remote))return WN_BAD_NETNAME;
        // Forced removal is intentionally unsupported: active file handles
        // must be preserved by the SYSTEM host's busy refusal.
        if(force)return WN_NOT_SUPPORTED;
        auto item=Resolve(remote);if(!Equal(remote,Share(item).Remote))return WN_BAD_NETNAME;
        auto mapping=Profile(item);auto result=Hosted::StopBootstrap(WinFsp(),mapping.Profile,mapping.Instance);
        // MPR understands the NP contract's open-file refusal, not the host's
        // generic ERROR_BUSY. Otherwise it may fall through to another provider
        // and incorrectly report ERROR_NOT_CONNECTED for a live mount.
        if(result==ERROR_BUSY)return WN_OPEN_FILES;
        if(result==ERROR_IO_PENDING)return WN_FUNCTION_BUSY;
        return result;
    });
}
