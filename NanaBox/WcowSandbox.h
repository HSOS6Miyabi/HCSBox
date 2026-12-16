// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowSandboxPlan.h"
#include "WcowGuestStorageNativeIds.h"
#include "HcsVmGroupFileAccessManagement.h"
#include "HcsHostedSystemParentLease.h"

namespace NanaBox::WcowSandbox
{
using HcsLayers::Store;
struct Proof
{
    std::string Id,Path,Identity;
    Json Witness;
    std::vector<std::string> Parents;
};
// One protected record per sandbox. The enclosing Store owns catalog.lock for
// this entire transaction, including native calls and protected CAS publishes.
inline std::filesystem::path RecordPath(Store& store,std::string const& id)
{Id(id);return store.RootPath()/(L"wcow-sandbox."+std::wstring(winrt::to_hstring(id))+L".json");}
inline Json Read(Store& store,std::string const& id)
{
    auto path=RecordPath(store,id);
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
    auto row=Json::parse(RuntimeStorage::ReadProtectedText(path,1024*1024));
    if(row.at("Version")!=1||row.at("Kind")!="WcowSandbox"||row.at("Id")!=id||
        !row.at("References").is_array()||row.at("References").size()>1)
        throw winrt::hresult_access_denied();
    return row;
}
inline void Cas(Store& store,std::string const& id,Json const& before,Json next)
{
    if(Read(store,id)!=before)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto revision=before.is_null()?0:HcsLayers::Unsigned(before.at("Revision"));
    if(revision==UINT64_MAX)throw winrt::hresult_invalid_argument();
    next["Revision"]=revision+1;store.WriteMetadata(RecordPath(store,id),next);
    if(Read(store,id)!=next)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}
inline Proof ReadProof(Store& store,std::string const& id)
{
    auto row=Read(store,id);
    if(row.is_null()||row.at("Phase")!="Ready"||!row.at("Pending").is_null())throw winrt::hresult_access_denied();
    return {id,winrt::to_string((store.LayerPath(id)/L"sandbox.vhdx").wstring()),
        row.at("FileIdentity").get<std::string>(),row.at("Witness"),row.at("Parents").get<std::vector<std::string>>()};
}
inline winrt::handle PinFile(Store& store,Proof const& p)
{
    auto row=Read(store,p.Id);auto path=store.LayerPath(p.Id)/L"sandbox.vhdx";
    RuntimeStorage::CheckNoReparse(path);
    winrt::handle file(::CreateFileW(path.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    if(CheckpointArtifacts::Inspect(file.get()).Identity!=p.Identity||HcsVmGroupFiles::Acl(file.get())!=row.at("FileAcl"))
        throw winrt::hresult_access_denied();
    if(!row.at("Grant").is_null()&&row.at("Grant").at("Phase")!="Granted")
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    return file;
}
class Pins
{
    std::vector<winrt::handle> Handles;
public:
    Pins(Store& store,Proof const& p)
    {
        auto expected=ReadProof(store,p.Id);
        if(expected.Path!=p.Path||expected.Identity!=p.Identity||expected.Witness!=p.Witness||expected.Parents!=p.Parents)
            throw winrt::hresult_access_denied();
        Handles.push_back(store.PinOwnedDirectory(p.Witness));
        for(auto const& parent:p.Parents)Handles.push_back(store.PinOwnedDirectory(store.ReadWitness(parent)));
        Handles.push_back(PinFile(store,p));
    }
};
inline void Reference(Store& store,Proof const& p,std::string const& receipt,bool acquire)
{
    Id(receipt);Pins pins(store,p);auto before=Read(store,p.Id),next=before;
    auto& refs=next["References"];
    if(!refs.empty()&&refs.at(0)!=receipt)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    if(!acquire&&!next.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    if(acquire)refs=Json::array({receipt});else refs=Json::array();
    if(next!=before)Cas(store,p.Id,before,next);
}
// Confirmed guest teardown returns a sandbox directly to its registration.
// There is never a published unowned gap, including a crash before the outer
// child dependency is settled. Only the same transfer may be read back.
inline void ReturnToRegistration(Store& store,Proof const& p,std::string const& receipt,std::string const& registration)
{
    (void)Id(receipt);(void)Id(registration);
    if(receipt==registration)throw winrt::hresult_invalid_argument();
    Pins pins(store,p);auto before=Read(store,p.Id);auto registered=Json::array({registration});
    if(!before.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    if(before.at("References")==registered)return;
    if(before.at("References")!=Json::array({receipt}))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto next=before;next["References"]=std::move(registered);Cas(store,p.Id,before,next);
}
inline void AcquireReference(Store& s,Proof const& p,std::string const& r){Reference(s,p,r,true);}
inline void ReleaseReference(Store& s,Proof const& p,std::string const& r){Reference(s,p,r,false);}
// ABI pinned to Microsoft hcsshim, not a stable Learn ComputeStorage API.
// Go's driverInfo.Flavour is pointer-sized int; descriptor Flags is uint32.
// Keep natural pointer alignment (do not pack these structures).
class Native
{
    struct DriverInfo {std::intptr_t Flavour;PCWSTR HomeDir;};
    struct Descriptor {GUID LayerId;std::uint32_t Flags;PCWSTR Path;};
    using CreateFn=HRESULT (WINAPI*)(DriverInfo const*,PCWSTR,ULONG_PTR,Descriptor const*,ULONG_PTR);
    using DestroyFn=HRESULT (WINAPI*)(DriverInfo const*,PCWSTR);
    HMODULE Module=nullptr;CreateFn CreateLayer=nullptr;DestroyFn DestroyLayer=nullptr;
public:
    Native()
    {
        Module=::LoadLibraryExW(L"vmcompute.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(Module){CreateLayer=reinterpret_cast<CreateFn>(::GetProcAddress(Module,"CreateSandboxLayer"));
            DestroyLayer=reinterpret_cast<DestroyFn>(::GetProcAddress(Module,"DestroyLayer"));}
        if(!CreateLayer||!DestroyLayer)
        {if(Module)::FreeLibrary(Module);Module=nullptr;throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"WCOW sandbox exports are unavailable on this host.");}
    }
    ~Native(){if(Module)::FreeLibrary(Module);}
    Native(Native const&)=delete;Native& operator=(Native const&)=delete;
    void Create(Store& store,std::string const& id,std::vector<std::string> const& parents)
    {
        WcowGuestStorage::NativeLayerIds ids;std::vector<std::wstring> paths;
        for(auto const& parent:parents)paths.push_back(store.LayerPath(parent).wstring());
        std::vector<Descriptor> descriptors;
        for(size_t i=0;i<parents.size();++i)
        {auto text=L"{"+std::wstring(winrt::to_hstring(ids.Get(store,parents[i])))+L"}";GUID guid{};
            winrt::check_hresult(::CLSIDFromString(text.c_str(),&guid));descriptors.push_back({guid,0,paths[i].c_str()});}
        DriverInfo info{1,L""};auto path=store.LayerPath(id).wstring();
        winrt::check_hresult(CreateLayer(&info,path.c_str(),0,descriptors.data(),descriptors.size()));
    }
    void Destroy(Store& store,std::string const& id)
    {DriverInfo info{1,L""};auto path=store.LayerPath(id).wstring();winrt::check_hresult(DestroyLayer(&info,path.c_str()));}
};
// Parent chain is full top-most -> base, exactly matching wcow_parse.go. An
// existing layer's Parents must be the suffix following it, preventing partial
// or arbitrary reordered WCIFS ancestry from entering the native descriptor.
inline std::vector<winrt::handle> PinParents(Store& store,std::vector<std::string> const& parents)
{
    auto catalog=store.Read().Snapshot();std::vector<winrt::handle> pins;
    for(size_t i=0;i<parents.size();++i)
    {
        bool found=false;Json suffix=Json::array();for(size_t j=i+1;j<parents.size();++j)suffix.push_back(parents[j]);
        for(auto const& row:catalog.at("Layers"))if(row.at("Id")==parents[i])
        {if(row.at("Kind")!="ReadOnly"||row.at("Phase")!="Ready"||row.at("Parents")!=suffix)throw winrt::hresult_access_denied();found=true;break;}
        if(!found)throw winrt::hresult_access_denied();
        pins.push_back(store.PinOwnedDirectory(store.ReadWitness(parents[i])));
    }
    return pins;
}
inline void ParentReferences(Store& store,Json const& row,bool acquire)
{
    auto catalog=store.Read();
    for(auto const& p:row.at("Parents"))catalog.Reference(p.get<std::string>(),row.at("Id").get<std::string>(),acquire,
        HcsLayers::Unsigned(catalog.Snapshot().at("Revision")));
    store.Publish(catalog);
}
inline std::string InspectFile(Store& store,std::string const& id)
{
    auto file=RuntimeStorage::RequireProtectedStorage(store.LayerPath(id)/L"sandbox.vhdx");
    return CheckpointArtifacts::Inspect(file.get()).Identity;
}
inline Json SealFileAcl(Store& store,std::string const& id)
{
    auto path=store.LayerPath(id)/L"sandbox.vhdx";
    auto protectedPin=RuntimeStorage::RequireProtectedStorage(path);
    winrt::handle file(::CreateFileW(path.c_str(),READ_CONTROL|WRITE_DAC|FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    if(CheckpointArtifacts::Inspect(file.get()).Identity!=CheckpointArtifacts::Inspect(protectedPin.get()).Identity)
        throw winrt::hresult_access_denied();
    PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
    winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&acl,nullptr,&descriptor));
    struct Free{PSECURITY_DESCRIPTOR Value;~Free(){::LocalFree(Value);}} free{descriptor};
    winrt::check_win32(::SetSecurityInfo(file.get(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,nullptr,nullptr,acl,nullptr));
    return HcsVmGroupFiles::Acl(file.get());
}
inline std::string Create(Store& store,std::vector<std::string> const& parents)
{
    Native native;WcowGuestStorage::NativeLayerIds ids;auto id=HcsNamespaceIdentity::NewKernelId();
    (void)PureEffects(id,parents);auto pins=PinParents(store,parents);
    auto existingLayers=store.Read().Snapshot();
    for(auto const& existing:existingLayers.at("Layers"))if(existing.at("Id")==id)throw winrt::hresult_access_denied();
    if(!Read(store,id).is_null())throw winrt::hresult_access_denied();
    for(auto const& p:parents)(void)ids.Get(store,p); // fail availability before durable/native mutation
    Json row={{"Version",1},{"Kind","WcowSandbox"},{"Id",id},{"Revision",0},{"Parents",parents},
        {"References",Json::array()},{"Phase","Referencing"},{"Pending",nullptr},{"Witness",nullptr},{"FileIdentity",""},
        {"FileAcl",nullptr},{"Grant",nullptr}};
    Cas(store,id,nullptr,row);row=Read(store,id);ParentReferences(store,row,true);
    auto next=row;next["Phase"]="Creating";next["Pending"]="CreateOwnedDirectory";Cas(store,id,row,next);row=Read(store,id);
    auto witness=store.CreateOwnedDirectory(id);auto pin=store.PinOwnedDirectory(witness);
    next=row;next["Witness"]=witness;next["Pending"]="CreateSandboxLayer";Cas(store,id,row,next);row=Read(store,id);
    // Failure/crash deliberately leaves Pending, retains parents, never retries.
    native.Create(store,id,parents);
    next=row;next["FileIdentity"]=InspectFile(store,id);next["FileAcl"]=SealFileAcl(store,id);next["Phase"]="Ready";next["Pending"]=nullptr;
    Cas(store,id,row,next);return id;
}
// Recovery is an explicit observation, never a replay of an uncertain create.
// A caller may abandon an unprovable orphan; it may not claim Ready from just
// finding a file at the expected pathname after a failed native operation.
inline void RecoverMetadata(Store& store,std::string const& id)
{
    auto row=Read(store,id);if(row.is_null()||row.at("Phase")!="Referencing"||!row.at("Pending").is_null())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto pins=PinParents(store,row.at("Parents").get<std::vector<std::string>>());ParentReferences(store,row,true);
    auto next=row;next["Phase"]="Uncertain";Cas(store,id,row,next);
}
// Owned destroy only: no caller path and no directory recursion. References
// block destruction even after the mapper process exits. Unknown create needs
// explicit recovery proving ownership before this API can be used.
inline void Destroy(Store& store,Proof const& proof)
{
    Native native;auto row=Read(store,proof.Id);
    {Pins pins(store,proof);if(!row.at("References").empty()||!row.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));}
    auto next=row;next["Phase"]="Deleting";next["Pending"]="DestroyLayer";Cas(store,proof.Id,row,next);row=Read(store,proof.Id);
    auto pin=store.PinOwnedDirectory(proof.Witness);pin.close();native.Destroy(store,proof.Id);
    if(::GetFileAttributesW(store.LayerPath(proof.Id).c_str())!=INVALID_FILE_ATTRIBUTES||::GetLastError()!=ERROR_FILE_NOT_FOUND)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    next=row;next["Phase"]="Dereferencing";next["Pending"]=nullptr;Cas(store,proof.Id,row,next);row=Read(store,proof.Id);
    ParentReferences(store,row,false);next=row;next["Phase"]="Deleted";Cas(store,proof.Id,row,next);
}
inline std::string VmSid(std::string const& runtimeId)
{
    // HCS compute-system ID and Hyper-V VM GUID differ. ParentLease verifies
    // RuntimeId on the held native handle; use that VM GUID for account lookup.
    Id(runtimeId);auto name=L"NT VIRTUAL MACHINE\\"+std::wstring(winrt::to_hstring(runtimeId));
    DWORD sidSize=0,domainSize=0;SID_NAME_USE use{};
    ::LookupAccountNameW(nullptr,name.c_str(),nullptr,&sidSize,nullptr,&domainSize,&use);
    if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||!sidSize||sidSize>SECURITY_MAX_SID_SIZE||domainSize>32768)
        winrt::throw_last_error();
    std::vector<unsigned char> sid(sidSize);std::vector<wchar_t> domain(domainSize);
    winrt::check_bool(::LookupAccountNameW(nullptr,name.c_str(),sid.data(),&sidSize,domain.data(),&domainSize,&use));
    return HcsVmGroupFiles::Sid(sid.data());
}
inline void RequireGrant(Store& store,Proof const& proof,HostedSystems::ParentIdentity const& parent,std::string const& receipt)
{
    Pins pins(store,proof);auto row=Read(store,proof.Id);
    if(row.at("Grant").is_null()||row.at("Grant").at("Phase")!="Granted"||
        row.at("Grant").at("Parent")!=parent.Describe()||row.at("Grant").at("Receipt")!=receipt||
        row.at("References")!=Json::array({receipt}))throw winrt::hresult_access_denied();
}
inline void GrantVmAccess(Store& store,Proof const& proof,HostedSystems::ParentLease& parent,std::string const& receipt)
{
    Id(receipt);parent.Check();Pins pins(store,proof);auto row=Read(store,proof.Id);
    if(row.at("References")!=Json::array({receipt})||!row.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto sid=VmSid(parent.Get().Instance.at("RuntimeId").get<std::string>());auto before=PinFile(store,proof);auto baseline=HcsVmGroupFiles::Acl(before.get());
    for(auto const& ace:baseline.at("Aces"))if(ace.at("Sid")==sid)throw winrt::hresult_access_denied();
    auto next=row;next["Grant"]={{"Parent",parent.Get().Describe()},{"Receipt",receipt},{"Sid",sid},{"Baseline",baseline},{"Phase","Granting"}};
    Cas(store,proof.Id,row,next);row=Read(store,proof.Id);
    auto path=winrt::to_hstring(proof.Path),vm=winrt::to_hstring(parent.Get().KernelId);
    winrt::check_hresult(::HcsGrantVmAccess(vm.c_str(),path.c_str()));parent.Check();
    auto after=HcsVmGroupFiles::Acl(before.get());
    if(StripVm(after,sid)!=baseline||CheckpointArtifacts::Inspect(before.get()).Identity!=proof.Identity)throw winrt::hresult_access_denied();
    next=row;next["FileAcl"]=after;next["Grant"]["Phase"]="Granted";Cas(store,proof.Id,row,next);
}
inline void RevokeVmAccess(Store& store,Proof const& proof,HostedSystems::ParentLease& parent,std::string const& receipt,
    std::function<void()> requireDetached)
{
    if(!requireDetached)throw winrt::hresult_invalid_argument();requireDetached();parent.Check();RequireGrant(store,proof,parent.Get(),receipt);
    auto file=PinFile(store,proof);auto row=Read(store,proof.Id),next=row;
    next["Grant"]["Phase"]="Revoking";Cas(store,proof.Id,row,next);row=Read(store,proof.Id);
    auto path=winrt::to_hstring(proof.Path),vm=winrt::to_hstring(parent.Get().KernelId);
    winrt::check_hresult(::HcsRevokeVmAccess(vm.c_str(),path.c_str()));parent.Check();
    auto after=HcsVmGroupFiles::Acl(file.get());if(after!=row.at("Grant").at("Baseline"))throw winrt::hresult_access_denied();
    next=row;next["FileAcl"]=after;next["Grant"]=nullptr;Cas(store,proof.Id,row,next);
}
// Explicit ACL observation resolves only exact before/after states. It never
// calls Grant/Revoke again and cannot bless unrelated ACL changes.
inline void RecoverVmAccess(Store& store,std::string const& id,HostedSystems::ParentLease& parent,
    std::string const& receipt,std::function<void()> requireDetached)
{
    parent.Check();Id(receipt);auto row=Read(store,id);
    if(row.at("Phase")!="Ready"||row.at("Grant").is_null()||row.at("Grant").at("Parent")!=parent.Get().Describe()||
        row.at("Grant").at("Receipt")!=receipt||row.at("References")!=Json::array({receipt}))throw winrt::hresult_access_denied();
    auto phase=row.at("Grant").at("Phase").get<std::string>();
    if(phase!="Granting"&&phase!="Revoking")throw winrt::hresult_invalid_argument();
    if(phase=="Revoking"){if(!requireDetached)throw winrt::hresult_invalid_argument();requireDetached();}
    auto directory=store.PinOwnedDirectory(row.at("Witness"));auto path=store.LayerPath(id)/L"sandbox.vhdx";
    RuntimeStorage::CheckNoReparse(path);
    winrt::handle file(::CreateFileW(path.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    if(CheckpointArtifacts::Inspect(file.get()).Identity!=row.at("FileIdentity").get<std::string>())throw winrt::hresult_access_denied();
    auto observed=HcsVmGroupFiles::Acl(file.get()),next=row;
    if(observed==row.at("Grant").at("Baseline"))next["Grant"]=nullptr;
    else
    {
        if(phase=="Revoking"&&observed!=row.at("FileAcl"))throw winrt::hresult_access_denied();
        if(StripVm(observed,row.at("Grant").at("Sid").get<std::string>())!=row.at("Grant").at("Baseline"))
            throw winrt::hresult_access_denied();
        next["Grant"]["Phase"]="Granted";
    }
    next["FileAcl"]=observed;parent.Check();Cas(store,id,row,next);
}
inline void RecoverDeleted(Store& store,std::string const& id)
{
    auto row=Read(store,id);
    if(row.is_null()||(row.at("Phase")!="Deleting"&&row.at("Phase")!="Dereferencing")||
        !row.at("References").empty()||!row.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    if(::GetFileAttributesW(store.LayerPath(id).c_str())!=INVALID_FILE_ATTRIBUTES||::GetLastError()!=ERROR_FILE_NOT_FOUND)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto next=row;next["Phase"]="Dereferencing";next["Pending"]=nullptr;Cas(store,id,row,next);row=Read(store,id);
    ParentReferences(store,row,false);next=row;next["Phase"]="Deleted";Cas(store,id,row,next);
}
// Explicit discard of an interrupted creation. A trusted directory witness is
// mandatory; filename existence alone never authorizes native destruction.
inline void DiscardUnknown(Store& store,std::string const& id,std::function<void()> requireUnused)
{
    if(!requireUnused)throw winrt::hresult_invalid_argument();requireUnused();Native native;
    auto row=Read(store,id);
    if(row.is_null()||(row.at("Phase")!="Creating"&&row.at("Phase")!="Uncertain")||
        !row.at("References").empty()||!row.at("Grant").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto witness=row.at("Witness").is_null()?store.ReadWitness(id):row.at("Witness");
    auto pin=store.PinOwnedDirectory(witness);
    auto next=row;next["Witness"]=witness;next["Phase"]="Deleting";next["Pending"]="DestroyLayer";
    Cas(store,id,row,next);pin.close();native.Destroy(store,id);RecoverDeleted(store,id);
}
}
