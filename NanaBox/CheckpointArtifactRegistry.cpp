// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "CheckpointArtifactRegistry.h"
#include "CheckpointCatalog.h"
#include "NativeCheckpointRecoveryPolicy.h"
#include "CheckpointArtifactFile.h"
#include "CheckpointArtifactIdentity.h"
#include "CheckpointArtifactCensus.h"
#include "CheckpointArtifactConfiguration.h"
#include "ConfigurationManager.h"
#include "CheckpointDiskConsolidation.h"
#include "HostCompute.h"
#include "Utils.h"
#include "HcsNamespaceApi.h"
#include "HcsNamespaceReference.h"
#include "CheckpointArtifactCreationOwner.h"
#include "CheckpointArtifactMaintenance.h"
#include "HcsLayerStore.h"
#include "HcsLayerOverlayCatalog.h"
#include "HcsLayerLegacyCatalog.h"
#include "HcsLayerBaseOSGuard.h"
#include "HcsLayerVmStorageScope.h"
#include <computecore.h>
#include <algorithm>
#include <mutex>

namespace
{
    using Json=nlohmann::json;namespace Files=NanaBox::CheckpointArtifacts;
    std::string Id(){GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    std::wstring Full(std::wstring const& value)
    {if(value.empty()||value.size()>32767||value.find(L'\0')!=value.npos)throw winrt::hresult_invalid_argument();return ::GetAbsolutePath(value);}
    bool Same(std::string const& left,std::wstring const& right)
    {return !::_wcsicmp(Full(winrt::to_hstring(left).c_str()).c_str(),Full(right).c_str());}
    std::uint64_t ProcessCreation()
    {FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exited,&kernel,&user));return(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime;}
    std::string Kind(NanaBox::CheckpointArtifactKind kind)
    {NanaBox::CheckpointArtifact value;value.Kind=kind;return NanaBox::CheckpointArtifactStore::Describe(value).at("Kind").get<std::string>();}
    NanaBox::CheckpointArtifactKind ParseKind(std::string const& value)
    {
        using K=NanaBox::CheckpointArtifactKind;
        if(value=="VirtualDisk")return K::VirtualDisk;if(value=="GuestState")return K::GuestState;if(value=="RuntimeState")return K::RuntimeState;if(value=="MemoryState")return K::MemoryState;
        throw winrt::hresult_invalid_argument();
    }
    std::string Identity(std::wstring const& path)
    {
        winrt::handle file(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_ID_INFO identity{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
        if(attributes.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileIdInfo,&identity,sizeof(identity)));std::string result=std::to_string(identity.VolumeSerialNumber)+":";
        constexpr char hex[]="0123456789abcdef";for(auto byte:identity.FileId.Identifier){result+=hex[byte>>4];result+=hex[byte&15];}return result;
    }
    std::set<std::string> References(std::vector<NanaBox::CheckpointArtifactReference> const& files)
    {
        std::set<std::string> result;
        for(auto const& file:files)
        {
            if(file.Path.empty())continue;auto path=Full(file.Path);winrt::guid expected{};std::set<std::string> chain;
            for(;;)
            {
                auto identity=Identity(path);if(!chain.emplace(identity).second||chain.size()>256)throw winrt::hresult_invalid_argument(L"Invalid artifact reference chain.");
                result.emplace(identity);if(result.size()>131072)throw winrt::hresult_invalid_argument();
                if(file.Kind!=NanaBox::CheckpointArtifactKind::VirtualDisk)break;
                auto info=NanaBox::QueryCheckpointDisk(path);if(info.BackingIdentity!=identity||(expected!=winrt::guid{}&&expected!=info.Identifier))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                auto disk=NanaBox::CheckpointConsolidation::Open(path);auto subtype=NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if(subtype==2||subtype==3)break;if(subtype!=4)throw winrt::hresult_not_implemented();
                expected=winrt::guid(NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
                if(expected==winrt::guid{})throw winrt::hresult_invalid_argument();path=NanaBox::CheckpointConsolidation::Parent(disk.get());
            }
        }
        return result;
    }
    void AllowReferences(Json const& ledger,std::set<std::string> const& identities)
    {
        NanaBox::CheckpointMaintenance::RequireIdentitiesAllowed(ledger,identities);
        for(auto const& entry:ledger.at("Artifacts"))if(identities.count(entry.at("BackingIdentity").get<std::string>())&&entry.at("State")=="PendingDelete")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the reserved artifact deletion before creating a new reference.");
    }
    void Enroll(Json& ledger,std::wstring const& path)
    {
        auto configuration=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Full(path)));
        if(configuration.HcsIdentity.HasKernelId()&&ledger.at("ArtifactLedgerSchema").get<std::uint64_t>()<2)ledger["ArtifactLedgerSchema"]=2;
        for(auto const& entry:ledger.at("Configurations"))if(Same(entry.at("Path").get<std::string>(),path))return;
        if(ledger.at("Configurations").size()>=4096)throw winrt::hresult_invalid_argument();
        ledger["Configurations"].push_back({{"Path",winrt::to_string(Full(path))},{"ReferenceProtocol",1}});
    }
}

void NanaBox::CheckpointArtifactRegistry::EnrollConfiguration(std::wstring const& configuration,std::wstring const& workingDirectory)
{
    CheckpointMaintenance::RequireConfigurationAllowed(DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Full(configuration))),
        workingDirectory.empty()?std::filesystem::path(Full(configuration)).parent_path().wstring():workingDirectory);
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto next=snapshot.Value;Enroll(next,configuration);
    if(!workingDirectory.empty())for(auto& entry:next.at("Configurations"))if(Same(entry.at("Path").get<std::string>(),configuration))
        entry["WorkingDirectory"]=winrt::to_string(Full(workingDirectory));
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
std::string NanaBox::CheckpointArtifactRegistry::BeginCreation(std::wstring const& configuration,std::string const& operation,
    std::wstring const& storageRoot,std::wstring const& target,CheckpointArtifactKind kind,std::vector<CheckpointArtifactReference> const& sourceFiles,
    bool retainUnpublishedOutput)
{
    auto op=CanonicalNativeCheckpointId(operation);auto root=Files::Canonical(winrt::to_string(storageRoot)),path=Files::Canonical(winrt::to_string(target));
    if(!Files::Below(path,root))throw winrt::hresult_access_denied();auto ancestors=Files::PinAncestors(path,true);
    auto rootPin=RuntimeStorage::RequireProtectedStorage(root);auto parentPin=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(path).parent_path());
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto references=References(sourceFiles);AllowReferences(snapshot.Value,references);
    CheckpointMaintenance::RequireFileAllowed(path);
    for(auto const& file:sourceFiles)CheckpointMaintenance::RequireFileAllowed(file.Path);
    auto attributes=::GetFileAttributesW(path.c_str());auto error=::GetLastError();
    if(attributes!=INVALID_FILE_ATTRIBUTES)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),L"An existing file cannot become a checkpoint creation proof.");
    if(error!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    auto next=snapshot.Value;Enroll(next,configuration);if(next.at("CreationIntents").size()>=65536)throw winrt::hresult_invalid_argument();
    auto rootVolume=Files::VolumePath(rootPin.get()),parentVolume=Files::VolumePath(parentPin.get());
    auto id=Id();next["CreationIntents"].push_back({{"Id",id},{"Operation",op},{"Configuration",winrt::to_string(Full(configuration))},
        {"StorageRoot",winrt::to_string(root)},{"Target",winrt::to_string(path)},{"Kind",Kind(kind)},{"SourceReferences",references},
        {"ObservedAbsent",true},{"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",ProcessCreation()},{"State","Creating"}});
    if(retainUnpublishedOutput)next["CreationIntents"].back()["RetainUnpublishedOutput"]=true;
    next["CreationIntents"].back()["StorageRootVolumePath"]=winrt::to_string(rootVolume);next["CreationIntents"].back()["ParentVolumePath"]=winrt::to_string(parentVolume);
    next["CreationIntents"].back()["MaintenanceProtocol"]=1;
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
std::string NanaBox::CheckpointArtifactRegistry::AcknowledgeCreation(std::string const& requested,std::string const& expectedBackingIdentity)
{
    auto id=CanonicalNativeCheckpointId(requested);ValidateCheckpointArtifactIdentity(expectedBackingIdentity);
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;Json* intent=nullptr;
    for(auto& entry:next.at("CreationIntents"))if(entry.at("Id").get<std::string>()==id){intent=&entry;break;}
    CheckpointMaintenance::RequireIdentitiesAllowed(snapshot.Value,{expectedBackingIdentity});
    if(intent)CheckpointMaintenance::RequireFileAllowed(Full(std::wstring(winrt::to_hstring(intent->at("Target").get<std::string>()).c_str())));
    if(!intent||!intent->at("ObservedAbsent").is_boolean()||!intent->at("ObservedAbsent").get<bool>()||intent->at("State")!="Creating")throw winrt::hresult_access_denied();
    if(intent->at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||intent->at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())
        throw winrt::hresult_access_denied(L"A creation acknowledgement requires its actual native creator process.");
    auto path=Files::Canonical(intent->at("Target").get<std::string>()),root=Files::Canonical(intent->at("StorageRoot").get<std::string>());
    if(!Files::Below(path,root))throw winrt::hresult_access_denied();auto ancestors=Files::PinAncestors(root);
    auto rootPin=RuntimeStorage::RequireProtectedStorage(root);auto parentPin=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(path).parent_path());
    winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE|READ_CONTROL|WRITE_DAC|WRITE_OWNER,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    auto before=Files::Inspect(file.get());if(before.Identity!=expectedBackingIdentity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto volumePath=Files::VolumePath(file.get()),rootVolumePath=Files::VolumePath(rootPin.get());
    if(rootVolumePath!=Files::ValidateVolumePath(intent->at("StorageRootVolumePath").get<std::string>())||
        Files::VolumePath(parentPin.get())!=Files::ValidateVolumePath(intent->at("ParentVolumePath").get<std::string>())||!Files::Below(volumePath,rootVolumePath))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The creation volume or private directory identity changed.");
    for(auto const& entry:next.at("Artifacts"))if(entry.at("BackingIdentity").get<std::string>()==before.Identity&&entry.at("State")!="Deleted")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    Files::CreationSecurity security;PSID owner=nullptr;BOOL defaulted=FALSE,present=FALSE;PACL acl=nullptr;
    winrt::check_bool(::GetSecurityDescriptorOwner(security.Descriptor,&owner,&defaulted));winrt::check_bool(::GetSecurityDescriptorDacl(security.Descriptor,&present,&acl,&defaulted));
    if(!present||!acl)throw winrt::hresult_access_denied();
    winrt::check_win32(::SetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,owner,nullptr,acl,nullptr));
    winrt::check_bool(::FlushFileBuffers(file.get()));Files::PrivateAcl(file.get());auto observed=Files::Inspect(file.get());
    if(observed.Identity!=before.Identity||observed.Creation!=before.Creation)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    CheckpointArtifact artifact;artifact.Id=id;artifact.Path=winrt::to_string(path);artifact.StorageRoot=winrt::to_string(root);artifact.BackingIdentity=observed.Identity;
    artifact.OwnerConfiguration=intent->at("Configuration").get<std::string>();artifact.CreationOperation=intent->at("Operation").get<std::string>();
    artifact.Kind=ParseKind(intent->at("Kind").get<std::string>());artifact.Origin=CheckpointArtifactOrigin::AcknowledgedCreation;
    artifact.Exposure=CheckpointArtifactExposure::ClosedManaged;artifact.CreationTime=observed.Creation;artifact.AllocatedBytes=observed.Allocated;artifact.CreationFlushed=true;
    for(auto const& exposure:next.value("DirectoryExposures",Json::array()))
    {
        auto scope=Files::Canonical(exposure.at("Path").get<std::string>());
        auto actual=Files::ValidateVolumePath(exposure.at("VolumePath").get<std::string>());
        if(Files::Below(path,scope)||!::_wcsicmp(path.c_str(),scope.c_str())||Files::Below(volumePath,actual)||!::_wcsicmp(volumePath.c_str(),actual.c_str()))
            artifact.Exposure=CheckpointArtifactExposure::Unknown;
    }
    auto record=CheckpointArtifactStore::Describe(artifact);record["VolumePath"]=winrt::to_string(volumePath);record["StorageRootVolumePath"]=winrt::to_string(rootVolumePath);
    next["Artifacts"].push_back(std::move(record));(*intent)["State"]="Acknowledged";(*intent)["ArtifactId"]=id;
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
void NanaBox::CheckpointArtifactRegistry::CompleteCreationOperation(std::string const& operation)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto next=PlanCheckpointCreationOperationCompletion(snapshot.Value,id);
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::TransferCreationOperationOwner(std::string const& operation,
    std::wstring const& expectedSource,std::wstring const& newOwner,std::wstring const& workingDirectory)
{
    auto id=CanonicalNativeCheckpointId(operation);auto source=Full(expectedSource),target=Full(newOwner);
    if(!::_wcsicmp(source.c_str(),target.c_str())||workingDirectory.empty())throw winrt::hresult_invalid_argument();
    auto sourceParents=Files::PinAncestors(source),targetParents=Files::PinAncestors(target);
    auto sourceSecurity=RuntimeStorage::RequireProtectedStorage(source);
    auto targetSecurity=RuntimeStorage::RequireProtectedStorage(target);
    // Deny configuration writes until ownership and its enrolled reference
    // witness are committed together. These files are protected broker output.
    winrt::handle sourcePin(::CreateFileW(source.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    winrt::handle targetPin(::CreateFileW(target.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(sourcePin.get()==INVALID_HANDLE_VALUE||targetPin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    auto from=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(source,16*1024*1024));
    auto to=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(target,16*1024*1024));
    if(!to.HcsIdentity.HasKernelId()||(to.HcsIdentity.Scoped()&&to.HcsIdentity.NamespaceId==from.HcsIdentity.NamespaceId)||
        to.HcsIdentity.KernelId==from.HcsIdentity.KernelName(from.Name)||!to.SaveStateFile.empty()||!to.AdditionalHcsSettings.empty())
        throw winrt::hresult_access_denied(L"A clone owner requires a fresh protected cold-boot HCS identity.");
    for(auto const& device:to.ScsiDevices)if(device.Type!=ScsiDeviceType::VirtualDisk&&device.Type!=ScsiDeviceType::VirtualImage)
        throw winrt::hresult_access_denied();
    std::vector<std::vector<winrt::handle>> parents;std::vector<winrt::handle> files;
    std::map<std::string,std::string> references;std::map<std::string,std::uint64_t> creations;
    for(auto const& reference:CheckpointConfigurationReferences(to,workingDirectory))
    {
        auto path=Full(reference.Path);auto attributes=::GetFileAttributesW(path.c_str());auto error=::GetLastError();
        if(attributes==INVALID_FILE_ATTRIBUTES)
        {
            if(reference.Kind!=CheckpointArtifactKind::VirtualDisk&&(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND))continue;
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        parents.push_back(Files::PinAncestors(path));
        winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();Files::PrivateAcl(file.get());auto stamp=Files::Inspect(file.get());
        if(!references.emplace(stamp.Identity,winrt::to_string(path)).second)
            throw winrt::hresult_access_denied(L"Clone devices cannot share a writable backing identity.");
        creations.emplace(stamp.Identity,stamp.Creation);
        if(reference.Kind==CheckpointArtifactKind::VirtualDisk)
        {
            auto disk=CheckpointConsolidation::Open(path);
            if(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype!=3||
                QueryCheckpointDisk(path).StorageType!=VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
                throw winrt::hresult_access_denied(L"Clone publication requires independent dynamic VHDX outputs.");
        }
        files.push_back(std::move(file));
    }
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    CheckpointMaintenance::RequireConfigurationAllowed(to,workingDirectory);
    {std::set<std::string> identities;for(auto const& item:references)identities.emplace(item.first);CheckpointMaintenance::RequireIdentitiesAllowed(snapshot.Value,identities);}
    for(auto const& artifact:snapshot.Value.at("Artifacts"))
        if(auto found=creations.find(artifact.at("BackingIdentity").get<std::string>());artifact.at("State")!="Deleted"&&found!=creations.end()&&
            artifact.at("CreationTime").get<std::uint64_t>()!=found->second)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A clone creation identity was replaced before owner publication.");
    auto next=PlanCheckpointCreationOwnerTransfer(snapshot.Value,id,winrt::to_string(source),winrt::to_string(target),references);
    Enroll(next,target);
    for(auto& entry:next.at("Configurations"))if(Same(entry.at("Path").get<std::string>(),target))
        entry["WorkingDirectory"]=winrt::to_string(Full(workingDirectory));
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::RetirePublished(std::wstring const& configuration,std::string const& operation,std::vector<std::wstring> const& paths)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto configurationPath=Full(configuration);auto content=::ReadAllTextFromUtf8TextFile(configurationPath);
    auto current=DeserializeConfiguration(content);
    auto requireStopped=[&]()
    {
        HcsSystem system;auto status=OpenScopedHcsSystem(current.HcsIdentity,current.Name,system.put());
        if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(::ReadAllTextFromUtf8TextFile(configurationPath)!=content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    };
    requireStopped();auto catalog=CheckpointCatalogStore(configurationPath).Read();
    if(!catalog.Exists||catalog.Value.value("LastOperationId",std::string())!=id)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    // The global policy guard excludes new managed references while witnesses
    // pin published metadata. Retirement never removes access based on a path
    // list or one configuration's tree alone.
    auto proof=BuildCheckpointArtifactCensus(snapshot.Value);
    if(!proof.Census.Complete||!proof.Census.IncompleteReasons.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A complete current reference census is required before retiring VM access.");
    auto references=CheckpointReferencedClosure(proof.Census);auto next=snapshot.Value;
    for(auto const& path:paths)for(auto& entry:next.at("Artifacts"))if(Same(entry.at("Path").get<std::string>(),path)&&entry.at("State")!="Deleted")
    {
        if(entry.at("State")=="PendingDelete")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(!Same(entry.at("OwnerConfiguration").get<std::string>(),configurationPath)||
            entry.at("Origin")!="AcknowledgedCreation"||!entry.at("CreationFlushed").get<bool>()||entry.at("Exposure")!="ClosedManaged")continue;
        if(references.count(entry.at("BackingIdentity").get<std::string>()))continue;
        auto canonical=Files::Canonical(entry.at("Path").get<std::string>());auto parents=Files::PinAncestors(canonical);
        winrt::handle file(::CreateFileW(canonical.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();auto before=Files::Inspect(file.get());
        if(before.Identity!=entry.at("BackingIdentity").get<std::string>()||before.Creation!=entry.at("CreationTime").get<std::uint64_t>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        proof.Verify();requireStopped();
        try {Files::PrivateAcl(file.get());}
        catch(winrt::hresult_error const& error)
        {
            if(error.code()!=E_ACCESSDENIED)throw;
            // Local owner/user ACEs do not prevent retirement. Preserve the
            // DACL and revoke only this stopped VM's explicit access.
            PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
            winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor));
            struct Local {PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} storage{descriptor};
            if(!acl||!::IsValidAcl(acl))throw;
            // The official API removes only the account derived from this
            // stopped compute-system ID. Never reset the DACL or revoke a
            // whole VM group; unrelated VM/user ACEs must remain observable.
            winrt::check_hresult(::HcsRevokeVmAccess(winrt::to_hstring(current.HcsIdentity.KernelName(current.Name)).c_str(),canonical.c_str()));
            Files::PrivateAcl(file.get());
        }
        auto observed=Files::Inspect(file.get());
        if(observed.Identity!=before.Identity||observed.Creation!=before.Creation||observed.Write!=before.Write||observed.Length!=before.Length)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        entry["State"]="Retired";entry["RetirementOperation"]=id;entry["RetiredWriteTime"]=observed.Write;entry["RetiredChangeTime"]=observed.Change;
        entry["RetiredLength"]=observed.Length;entry["AllocatedBytes"]=observed.Allocated;
    }
    proof.Verify();requireStopped();
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::ReconcilePublishedRetirement(std::wstring const& configuration,std::string const& operation,std::wstring const& workingDirectory)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto path=Full(configuration);auto text=::ReadAllTextFromUtf8TextFile(path);auto current=DeserializeConfiguration(text);
    HcsSystem system;auto status=OpenScopedHcsSystem(current.HcsIdentity,current.Name,system.put());
    if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto catalog=CheckpointCatalogStore(path).Read();
    if(!catalog.Exists||catalog.Value.value("LastOperationId",std::string())!=id)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto references=References(CheckpointConfigurationReferences(current,workingDirectory));
    for(auto const& checkpoint:catalog.Value.at("Checkpoints"))
    {
        auto frozen=DeserializeConfiguration(checkpoint.at("Configuration").dump());
        auto additional=References(CheckpointConfigurationReferences(frozen,workingDirectory));references.insert(additional.begin(),additional.end());
    }
    std::vector<std::wstring> retired;
    for(auto const& artifact:CheckpointArtifactStore::Artifacts(snapshot.Value))
        if(artifact.State==CheckpointArtifactState::Live&&Same(artifact.OwnerConfiguration,path)&&!references.count(artifact.BackingIdentity))
            retired.push_back(std::wstring(winrt::to_hstring(artifact.Path).c_str()));
    if(::ReadAllTextFromUtf8TextFile(path)!=text)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    // The named policy mutex is recursive on this thread. Keep its outer
    // acquisition held through the final protected catalog/readback check.
    RetirePublished(path,id,retired);
}
std::string NanaBox::CheckpointArtifactRegistry::AcquireReferences(std::wstring const& configuration,std::vector<CheckpointArtifactReference> const& files,
    std::string const& role,std::string const& kernelId,std::optional<std::string> runtimeId,std::string const& namespaceId)
{
    if(role!="Runtime"&&role!="Creation"&&role!="Export")throw winrt::hresult_invalid_argument();
    if(runtimeId)(void)CanonicalNativeCheckpointId(*runtimeId);if(role=="Runtime"&&(kernelId.empty()||kernelId.size()>4096||kernelId.find('\0')!=kernelId.npos))throw winrt::hresult_invalid_argument();
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto references=References(files);AllowReferences(snapshot.Value,references);
    auto next=snapshot.Value;Enroll(next,configuration);auto id=Id();
    auto persisted=DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Full(configuration)));
    auto actualKernel=persisted.HcsIdentity.KernelName(persisted.Name);
    if(role=="Runtime"&&(kernelId!=actualKernel||namespaceId!=persisted.HcsIdentity.NamespaceId))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Json lease={{"Id",id},{"Configuration",winrt::to_string(Full(configuration))},{"Role",role},{"KernelId",kernelId},
        {"RuntimeId",runtimeId?Json(*runtimeId):Json(nullptr)},{"References",references},{"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",ProcessCreation()},{"ReferenceProtocol",1}};
    HcsNamespaceReferenceTarget{persisted.HcsIdentity.HasKernelId()?persisted.HcsIdentity.NamespaceId:namespaceId,
        persisted.HcsIdentity.HasKernelId()?actualKernel:kernelId,persisted.HcsIdentity.HasKernelId()}.Publish(next,lease);
    lease["MaintenanceProtocol"]=1;
    next["ReferenceLeases"].push_back(std::move(lease));
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
void NanaBox::CheckpointArtifactRegistry::ReleaseStoppedReferences(std::string const& requested)
{
    auto id=CanonicalNativeCheckpointId(requested);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    auto& leases=next.at("ReferenceLeases");
    for(auto entry=leases.begin();entry!=leases.end();++entry)if(entry->at("Id").get<std::string>()==id)
    {
        if(entry->at("Role")=="Runtime")
        {
            CheckpointCatalogStore catalog(winrt::to_hstring(entry->at("Configuration").get<std::string>()).c_str());
            auto checkJournal=[](CheckpointCatalogSnapshot const& pending)
            {
                if(PendingCheckpointJournalRetainsRuntimeReferences(pending.Exists?&pending.Value:nullptr))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TRANSACTIONAL_CONFLICT),
                        L"An online checkpoint or production continuation journal remains unresolved. Source absence does not authorize releasing its references.");
            };
            auto pending=catalog.ReadOperation();checkJournal(pending);
            auto target=HcsNamespaceReferenceTarget::Parse(*entry); HcsSystem system;auto status=HcsNamespaceApi::Instance().Open(target.NamespaceId,target.KernelId,system.put());
            if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The stopped HCS identity has not been proved absent.");
            auto after=catalog.ReadOperation();checkJournal(after);
            if(after.Exists!=pending.Exists||after.Content!=pending.Content)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint journal changed during reference recovery.");
        }
        else if(entry->at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||entry->at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        leases.erase(entry);(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
}
void NanaBox::CheckpointArtifactRegistry::ExtendReferences(std::string const& requested,std::vector<CheckpointArtifactReference> const& files)
{
    auto id=CanonicalNativeCheckpointId(requested);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto references=References(files);AllowReferences(snapshot.Value,references);auto next=snapshot.Value;
    for(auto& lease:next.at("ReferenceLeases"))if(lease.at("Id").get<std::string>()==id)
    {
        if(lease.at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||lease.at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        for(auto const& reference:lease.at("References"))references.emplace(reference.get<std::string>());
        CheckpointMaintenance::RequireIdentitiesAllowed(snapshot.Value,references);
        lease["References"]=references;if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}
void NanaBox::CheckpointArtifactRegistry::ActivateRuntimeReferences(std::string const& requested,std::string const& runtime)
{
    auto id=CanonicalNativeCheckpointId(requested),epoch=CanonicalNativeCheckpointId(runtime);
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    for(auto& lease:next.at("ReferenceLeases"))if(lease.at("Id").get<std::string>()==id)
    {
        std::set<std::string> identities;for(auto const& identity:lease.at("References"))identities.emplace(identity.get<std::string>());
        CheckpointMaintenance::RequireIdentitiesAllowed(snapshot.Value,identities);
        if(lease.at("Role")!="Runtime"||lease.at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||
            lease.at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        auto target=HcsNamespaceReferenceTarget::Parse(lease); HcsSystem system;winrt::check_hresult(HcsNamespaceApi::Instance().Open(target.NamespaceId,target.KernelId,system.put()));
        HcsOperation operation(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(operation.get());
        winrt::check_hresult(::HcsGetComputeSystemProperties(system.get(),operation.get(),nullptr));struct OperationDocument {PWSTR Value=nullptr;~OperationDocument(){::LocalFree(Value);}} document;
        winrt::check_hresult(::HcsWaitForOperationResult(operation.get(),5000,&document.Value));if(!document.Value)throw winrt::hresult_access_denied();
        auto actual=Json::parse(winrt::to_string(document.Value));
        if(CanonicalNativeCheckpointId(actual.at("RuntimeId").get<std::string>())!=epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        lease["RuntimeId"]=epoch;(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}
void NanaBox::CheckpointArtifactRegistry::RegisterExternalDisk(std::wstring const& disk)
{
    auto path=Full(disk);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto references=References({CheckpointArtifactReference{path,CheckpointArtifactKind::VirtualDisk}});AllowReferences(snapshot.Value,references);
    auto next=snapshot.Value;
    for(auto& entry:next.at("Artifacts"))if(references.count(entry.at("BackingIdentity").get<std::string>())&&entry.at("Exposure")=="ClosedManaged")entry["Exposure"]="KnownExternal";
    for(auto const& entry:next.at("ExternalConsumers"))if(Same(entry.at("Path").get<std::string>(),path))
    {if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));return;}
    next["ExternalConsumers"].push_back({{"Id",Id()},{"Path",winrt::to_string(path)},{"Kind","VirtualDisk"},
        {"BackingIdentity",Identity(path)},{"References",references},{"State","Tracked"}});
    (void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::RegisterDirectoryExposure(std::wstring const& directory)
{
    auto path=Files::Canonical(winrt::to_string(Full(directory)));CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    CheckpointMaintenance::RequireDirectoryAllowed(path);
    // Resolve the actual directory as well as retaining the lexical scope. A
    // drive alias or a directory junction must not conceal an exported owner.
    winrt::handle handle(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    if(handle.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO attributes{};
    winrt::check_bool(::GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
    if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY))throw winrt::hresult_invalid_argument();auto actual=Files::VolumePath(handle.get());
    auto next=snapshot.Value;
    for(auto& entry:next.at("Artifacts"))if(entry.at("State")!="Deleted")
    {
        auto lexical=Files::Canonical(entry.at("Path").get<std::string>());bool exposed=Files::Below(lexical,path)||!::_wcsicmp(lexical.c_str(),path.c_str());
        if(entry.contains("VolumePath"))
        {auto physical=Files::ValidateVolumePath(entry.at("VolumePath").get<std::string>());exposed=exposed||Files::Below(physical,actual)||!::_wcsicmp(physical.c_str(),actual.c_str());}
        if(exposed)
        {
            if(entry.at("State")=="PendingDelete")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            entry["Exposure"]="Unknown";
        }
    }
    if(!next.contains("DirectoryExposures"))next["DirectoryExposures"]=Json::array();
    bool found=false;for(auto const& exposure:next.at("DirectoryExposures"))if(Same(exposure.at("Path").get<std::string>(),path)&&
        !::_wcsicmp(winrt::to_hstring(exposure.at("VolumePath").get<std::string>()).c_str(),actual.c_str()))found=true;
    if(!found)
    {
        if(next.at("DirectoryExposures").size()>=4096)throw winrt::hresult_invalid_argument();
        next["DirectoryExposures"].push_back({{"Path",winrt::to_string(path)},{"VolumePath",winrt::to_string(actual)}});
    }
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}

namespace NanaBox::CheckpointMaintenance
{
namespace
{
    namespace NativeFiles=NanaBox::CheckpointArtifacts;
    struct Scope{std::wstring Path,Volume;std::string Identity;bool Exists=false,Directory=false;};
    bool SamePath(std::wstring const& a,std::wstring const& b){return !::_wcsicmp(a.c_str(),b.c_str());}
    bool Contains(std::wstring const& scope,std::wstring const& item)
    {
        if(SamePath(scope,item))return true;
        return !scope.empty()&&item.size()>scope.size()&&!::_wcsnicmp(item.c_str(),scope.c_str(),scope.size())&&
            (scope.back()==L'\\'||scope.back()==L'/'||item[scope.size()]==L'\\');
    }
    Scope Resolve(std::wstring const& requested)
    {
        Scope result;result.Path=NativeFiles::Canonical(winrt::to_string(requested));
        RuntimeStorage::CheckNoReparse(result.Path);
        auto current=std::filesystem::path(result.Path);std::vector<std::wstring> missing;
        for(;;)
        {
            auto attributes=::GetFileAttributesW(current.c_str());
            if(attributes!=INVALID_FILE_ATTRIBUTES)
            {
                if(attributes&FILE_ATTRIBUTE_REPARSE_POINT)throw winrt::hresult_access_denied();
                winrt::handle file(::CreateFileW(current.c_str(),FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
                if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
                FILE_ATTRIBUTE_TAG_INFO tag{};winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
                if(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)throw winrt::hresult_access_denied();
                result.Volume=NativeFiles::VolumePath(file.get());
                if(missing.empty())
                {
                    result.Exists=true;result.Directory=(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
                    if(!result.Directory)result.Identity=NativeFiles::Inspect(file.get()).Identity;
                }
                else
                {
                    if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY))throw winrt::hresult_access_denied();
                    for(auto part=missing.rbegin();part!=missing.rend();++part)
                    {if(result.Volume.back()!=L'\\')result.Volume+=L'\\';result.Volume+=*part;}
                }
                return result;
            }
            auto error=::GetLastError();if(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            auto parent=current.parent_path();if(parent.empty()||parent==current||missing.size()>128)throw winrt::hresult_access_denied();
            auto leaf=current.filename().wstring();if(leaf.empty()||leaf==L"."||leaf==L"..")throw winrt::hresult_access_denied();
            missing.push_back(std::move(leaf));current=std::move(parent);
        }
    }
    void CheckScope(Json const& ledger,Scope const& scope,bool directory)
    {
        if(!HasActive(ledger))return;
        if(!scope.Identity.empty())RequireIdentitiesAllowed(ledger,{scope.Identity});
        for(auto const& row:ledger.at("MaintenanceReservations"))if(Active(row))
        {
            auto source=NativeFiles::Canonical(row.at("Source").at("Path").get<std::string>());
            auto sourceVolume=NativeFiles::ValidateVolumePath(row.at("Source").at("VolumePath").get<std::string>());
            auto target=NativeFiles::Canonical(row.at("TargetDirectory").at("Path").get<std::string>());
            auto targetVolume=NativeFiles::ValidateVolumePath(row.at("TargetDirectory").at("VolumePath").get<std::string>());
            bool conflict=SamePath(scope.Path,source)||SamePath(scope.Volume,sourceVolume)||Contains(target,scope.Path)||Contains(targetVolume,scope.Volume);
            if(directory)conflict=conflict||Contains(scope.Path,source)||Contains(scope.Volume,sourceVolume)||
                Contains(scope.Path,target)||Contains(scope.Volume,targetVolume);
            if(conflict)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The requested storage scope intersects an unresolved maintenance reservation.");
        }
    }
    void CheckFile(Json const& ledger,std::wstring const& path)
    {if(HasActive(ledger))CheckScope(ledger,Resolve(path),false);}
    void CheckDirectory(Json const& ledger,std::wstring const& path)
    {if(HasActive(ledger))CheckScope(ledger,Resolve(path),true);}
    void CheckDisk(Json const& ledger,std::wstring const& requested)
    {
        if(!HasActive(ledger))return;
        std::set<std::string> chain;auto current=requested;winrt::guid expected{};
        for(;;)
        {
            auto scope=Resolve(current);CheckScope(ledger,scope,false);
            if(!scope.Exists)
            {
                if(expected!=winrt::guid{})throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
                return; // A top-level planned file still has protected scope.
            }
            if(scope.Directory||!chain.emplace(scope.Identity).second||chain.size()>256)throw winrt::hresult_access_denied();
            auto info=QueryCheckpointDisk(scope.Path);
            if(info.BackingIdentity!=scope.Identity||(expected!=winrt::guid{}&&expected!=info.Identifier))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto disk=CheckpointConsolidation::Open(scope.Path);
            auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            if(subtype==2||subtype==3)return;if(subtype!=4)throw winrt::hresult_access_denied();
            expected=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            if(expected==winrt::guid{})throw winrt::hresult_access_denied();current=CheckpointConsolidation::Parent(disk.get());
        }
    }
    Json OwnerIdentity()
    {return {{"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",ProcessCreation()},{"Incarnation",CanonicalNativeCheckpointId(Id())}};}
    Json& Find(Json& ledger,std::string const& id)
    {for(auto& row:ledger.at("MaintenanceReservations"))if(row.at("Id")==id)return row;throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));}
}
void RequireDiskAllowed(std::wstring const& path)
{CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;CheckDisk(store.Read(guard).Value,path);}
void RequireFileAllowed(std::wstring const& path)
{CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;CheckFile(store.Read(guard).Value,path);}
void RequireDirectoryAllowed(std::wstring const& path)
{CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;CheckDirectory(store.Read(guard).Value,path);}
void RequireConfigurationAllowed(VirtualMachineConfiguration const& configuration,std::wstring const& workingDirectory)
{
    // Permanent internal namespace exclusion does not take the HCS Store lock.
    HcsLayers::VmStorageScope vmStorage;
    vmStorage.Document(Json::parse(SerializeConfiguration(configuration)),workingDirectory);
    CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto ledger=store.Read(guard).Value;
    if(!HasActive(ledger))return;
    if(workingDirectory.empty()||!configuration.AdditionalHcsSettings.empty())
        throw winrt::hresult_access_denied(L"Opaque or unresolved storage settings cannot bypass a maintenance reservation.");
    for(auto const& disk:configuration.ScsiDevices)if(!disk.Path.empty())
    {
        auto path=ResolveCheckpointArtifactPath(disk.Path,workingDirectory);
        if(disk.Type==ScsiDeviceType::VirtualDisk)CheckDisk(ledger,path);
        else if(disk.Type==ScsiDeviceType::VirtualImage)CheckFile(ledger,path);
        else throw winrt::hresult_access_denied(L"Physical device storage cannot be verified against maintenance reservations.");
    }
    for(auto const& path:{configuration.GuestStateFile,configuration.RuntimeStateFile,configuration.SaveStateFile})
        if(!path.empty())CheckFile(ledger,ResolveCheckpointArtifactPath(path,workingDirectory));
    for(auto const& share:configuration.Plan9Shares)CheckDirectory(ledger,ResolveCheckpointArtifactPath(share.Path,workingDirectory));
    for(auto const& share:configuration.VirtualSmbShares)CheckDirectory(ledger,ResolveCheckpointArtifactPath(share.Path,workingDirectory));
}

struct Reservation::State
{
    std::string Id;Json Owner;
    std::vector<winrt::handle> Pins;
    winrt::handle Source;
    std::mutex Gate;
    bool Released=false;
    void Verify(Json const& record)const
    {
        if(record.at("Id")!=Id||record.at("Owner")!=Owner||Owner.at("ProcessId")!=::GetCurrentProcessId()||
            Owner.at("ProcessCreationTime")!=ProcessCreation()||
            NativeFiles::Inspect(Source.get()).Identity!=record.at("Source").at("BackingIdentity").get<std::string>())
            throw winrt::hresult_access_denied(L"The maintenance operation is not owned by this retained process incarnation.");
    }
};
Reservation::Reservation(std::unique_ptr<State> value):Value(std::move(value)){}
Json Reservation::Capabilities()
{
    return {{"Version",1},{"ReservationPolicyImplemented",true},{"GlobalVmmsLifecycleSupported",false},
        {"ReserveSupported",false},{"ManagementStartSupported",false},{"VmStorageConsistencyVerified",false},
        {"Limitation","A complete VMMS mutation lifecycle and exact native settlement/reconciliation are not implemented. Existing reference census alone cannot authorize a new reservation."}};
}
Json Reservation::InspectReservations()
{
    CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
    return {{"Version",1},{"Success",true},{"LedgerRevision",snapshot.Value.at("Revision")},
        {"Reservations",snapshot.Value.value("MaintenanceReservations",Json::array())},{"Capabilities",Capabilities()},
        {"NativeOutcomeProven",false},{"VmStorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
}
std::unique_ptr<Reservation> Reservation::ReserveManagedScratchMirror(ReserveRequest const& request)
{
    if(!request.Confirmed||CanonicalNativeCheckpointId(request.ManagedDiskId)!=request.ManagedDiskId||
        CanonicalNativeCheckpointId(request.OperationId)!=request.OperationId)throw winrt::hresult_invalid_argument();
    // A public reference census does not enumerate or serialize every VMMS
    // mutation. Until that independent boundary is implemented, never create
    // a reservation, touch host storage, or submit native work through this API.
    // This is a capability gate, never a caller/admin override.
    if(!Capabilities().at("ReserveSupported").get<bool>())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Exclusive maintenance reservation admission requires a complete VMMS lifecycle provider. No storage side effect was submitted.");
    // Same order as layer consumers: layer Store -> short global policy guard.
    // Neither lock nor the census is retained for the asynchronous operation.
    HcsLayers::Store layers;
    auto disks=HcsLayers::Catalog(Json::parse(RuntimeStorage::ReadProtectedText(layers.RootPath()/L"disks.json",4*1024*1024))).Snapshot();
    if(disks.at("Revision").get<std::uint64_t>()!=request.ExpectedDisksRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Json selected=nullptr;
    for(auto const& item:disks.at("Layers"))if(item.at("Id")==request.ManagedDiskId)selected=item;
    if(selected.is_null()||selected.at("Phase")!="Ready"||selected.at("Kind")!="Writable"||!selected.at("Parents").empty())
        throw winrt::hresult_access_denied(L"Only an independent Ready managed scratch disk can be reserved.");
    HcsLayers::RequireBaseOSUnreferenced(layers,request.ManagedDiskId,true);
    HcsLayers::OverlayCatalog::Read(layers).RequireUnreferenced(request.ManagedDiskId,true);
    HcsLayers::LegacyCatalog::Read(layers).RequireUnreferenced(request.ManagedDiskId,true);
    auto state=std::make_unique<State>();state->Id=CanonicalNativeCheckpointId(Id());state->Owner=OwnerIdentity();
    auto witness=layers.ReadWitness(request.ManagedDiskId);state->Pins.push_back(layers.PinOwnedDirectory(witness));
    auto path=layers.LayerPath(request.ManagedDiskId)/L"scratch.vhdx";
    auto ancestors=NativeFiles::PinAncestors(path);for(auto& pin:ancestors)state->Pins.push_back(std::move(pin));
    state->Source=RuntimeStorage::RequireProtectedStorage(path);NativeFiles::PrivateAcl(state->Source.get());
    auto identity=NativeFiles::Inspect(state->Source.get()).Identity;
    auto metadata=Json::parse(RuntimeStorage::ReadProtectedText(layers.RootPath()/(std::wstring(winrt::to_hstring(request.ManagedDiskId))+L".disk.json"),4096));
    if(metadata.size()!=5||metadata.at("Version")!=1||metadata.at("Id")!=request.ManagedDiskId||metadata.at("FileIdentity")!=identity||!metadata.at("Formatted").is_boolean())
        throw winrt::hresult_access_denied();
    auto disk=CheckpointConsolidation::Open(path.wstring());
    if(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_IS_LOADED).IsLoaded)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
    if(subtype!=2&&subtype!=3)throw winrt::hresult_access_denied();
    auto diskId=CanonicalNativeCheckpointId(winrt::to_string(::FromGuid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_IDENTIFIER).Identifier)));
    auto sourceScope=Resolve(path.wstring());
    auto target=layers.RootPath()/(L"mirror-"+std::wstring(winrt::to_hstring(request.OperationId)));
    auto targetScope=Resolve(target.wstring());if(targetScope.Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
    if(snapshot.Value.at("Revision").get<std::uint64_t>()!=request.ExpectedLedgerRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    CheckScope(snapshot.Value,sourceScope,false);CheckScope(snapshot.Value,targetScope,true);
    for(auto const& owner:snapshot.Value.at("ReferenceLeases"))
        if(owner.value("MaintenanceProtocol",0)!=1)throw winrt::hresult_access_denied(L"An old or unknown reference owner prevents exclusive maintenance admission.");
    for(auto const& intent:snapshot.Value.at("CreationIntents"))if(intent.at("State")!="Closed"&&intent.value("MaintenanceProtocol",0)!=1)
        throw winrt::hresult_access_denied(L"An old or unknown creation owner prevents exclusive maintenance admission.");
    for(auto const& intent:snapshot.Value.at("CreationIntents"))if(intent.at("State")!="Closed")
    {
        auto pending=Resolve(std::wstring(winrt::to_hstring(intent.at("Target").get<std::string>()).c_str()));
        if(SamePath(pending.Path,sourceScope.Path)||SamePath(pending.Volume,sourceScope.Volume)||
            Contains(targetScope.Path,pending.Path)||Contains(targetScope.Volume,pending.Volume)||
            Contains(pending.Path,targetScope.Path)||Contains(pending.Volume,targetScope.Volume))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"An unfinished creation intent overlaps the maintenance namespace.");
    }
    for(auto const& exposure:snapshot.Value.value("DirectoryExposures",Json::array()))
    {
        auto lexical=NativeFiles::Canonical(exposure.at("Path").get<std::string>());
        auto physical=NativeFiles::ValidateVolumePath(exposure.at("VolumePath").get<std::string>());
        if(Contains(lexical,sourceScope.Path)||Contains(physical,sourceScope.Volume)||Contains(lexical,targetScope.Path)||Contains(physical,targetScope.Volume))
            throw winrt::hresult_access_denied(L"An existing directory exposure prevents exclusive maintenance admission.");
    }
    auto proof=BuildCheckpointArtifactCensus(snapshot.Value,{},5000,{path.wstring()});
    if(!proof.Census.Complete||CheckpointReferencedClosure(proof.Census).count(identity))
        throw winrt::hresult_access_denied(L"The complete global census did not establish an unreferenced scratch disk.");
    proof.Verify();
    if(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_IS_LOADED).IsLoaded||NativeFiles::Inspect(state->Source.get()).Identity!=identity)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto next=snapshot.Value;
    if(!next.contains("MaintenanceReservations"))next["MaintenanceReservations"]=Json::array();
    if(next.at("MaintenanceReservations").size()>=4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_NAMES));
    for(auto const& row:next.at("MaintenanceReservations"))if(row.at("OperationId")==request.OperationId)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    next["ArtifactLedgerSchema"]=3;
    next["MaintenanceReservations"].push_back({{"Version",1},{"Kind","OfflineVhdMirror"},{"Id",state->Id},{"OperationId",request.OperationId},
        {"ManagedDiskId",request.ManagedDiskId},{"Owner",state->Owner},{"Source",{{"Path",winrt::to_string(sourceScope.Path)},
            {"VolumePath",winrt::to_string(sourceScope.Volume)},{"BackingIdentity",identity},{"DiskIdentifier",diskId}}},
        {"TargetDirectory",{{"Path",winrt::to_string(targetScope.Path)},{"VolumePath",winrt::to_string(targetScope.Volume)}}},
        {"DirectoryWitness",witness},{"InitialLedgerRevision",request.ExpectedLedgerRevision},{"Revision",0},{"Phase","Reserved"},{"NativeIntent","None"},{"NativeOutcome",nullptr}});
    (void)store.Commit(guard,snapshot,std::move(next));
    return std::unique_ptr<Reservation>(new Reservation(std::move(state)));
}
Reservation::~Reservation()
{
    if(!Value||Value->Released)return;
    try
    {
        std::lock_guard<std::mutex> lock(Value->Gate);CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
        auto next=snapshot.Value;auto& row=Find(next,Value->Id);Value->Verify(row);
        if(Active(row)&&row.at("Phase")!="OwnerLost")
        {
            auto revision=row.at("Revision").get<std::uint64_t>();if(revision==UINT64_MAX)return;
            row["Revision"]=revision+1;row["Phase"]="OwnerLost";(void)store.Commit(guard,snapshot,std::move(next));
        }
    }
    catch(...){} // The pre-existing durable reservation still blocks admission.
}
Json Reservation::Inspect()
{
    std::lock_guard<std::mutex> lock(Value->Gate);CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
    auto& row=Find(snapshot.Value,Value->Id);Value->Verify(row);
    return {{"Version",1},{"Success",true},{"LedgerRevision",snapshot.Value.at("Revision")},{"Reservation",row},
        {"NativeOutcomeProven",false},{"VmStorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
}
Json Reservation::PublishNativeIntent(NativeIntent intent,std::uint64_t expected)
{
    std::lock_guard<std::mutex> lock(Value->Gate);CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
    auto next=snapshot.Value;auto& row=Find(next,Value->Id);Value->Verify(row);
    if(row.at("Revision").get<std::uint64_t>()!=expected||expected==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    std::string name;
    switch(intent){case NativeIntent::Start:name="Start";break;case NativeIntent::Cancel:name="Cancel";break;case NativeIntent::Break:name="Break";break;default:throw winrt::hresult_invalid_argument();}
    if((name=="Start"&&row.at("Phase")!="Reserved")||(name!="Start"&&row.at("Phase")!="StartIntent"))throw winrt::hresult_illegal_method_call();
    row["Revision"]=expected+1;row["NativeIntent"]=name;row["Phase"]=name+"Intent";
    auto committed=store.Commit(guard,snapshot,std::move(next));return Find(committed.Value,Value->Id);
}
Json Reservation::ReleaseUnsubmitted(std::uint64_t expected)
{
    std::lock_guard<std::mutex> lock(Value->Gate);CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
    auto next=snapshot.Value;auto& row=Find(next,Value->Id);Value->Verify(row);
    if(row.at("Revision").get<std::uint64_t>()!=expected||expected==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if(row.at("Phase")!="Reserved"||row.at("NativeIntent")!="None")throw winrt::hresult_illegal_method_call();
    row["Revision"]=expected+1;row["Phase"]="ReleasedUnsubmitted";
    auto committed=store.Commit(guard,snapshot,std::move(next));Value->Released=true;return Find(committed.Value,Value->Id);
}
} // namespace NanaBox::CheckpointMaintenance

void NanaBox::CheckpointArtifactRegistry::UpdateFailedSaveReference(std::string const& requested,
    std::string const& expectedRuntimeEpoch,std::string const& identity,bool release,bool allowAlreadyReleased)
{
    auto id=CanonicalNativeCheckpointId(requested),epoch=CanonicalNativeCheckpointId(expectedRuntimeEpoch);
    if(identity.empty()||identity.size()>128)throw winrt::hresult_invalid_argument();
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    for(auto& lease:next.at("ReferenceLeases"))if(lease.at("Id").get<std::string>()==id)
    {
        if(lease.at("Role")!="Runtime"||lease.at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||
            lease.at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation()||
            !lease.at("RuntimeId").is_string()||CanonicalNativeCheckpointId(lease.at("RuntimeId").get<std::string>())!=epoch)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(!release)
        {
            for(auto const& other:next.at("ReferenceLeases"))if(other.at("Id")!=lease.at("Id"))
                for(auto const& reference:other.at("References"))if(reference==identity)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Another retained owner references the failed save target.");
            for(auto const& artifact:next.at("Artifacts"))if(artifact.at("BackingIdentity")==identity&&artifact.at("State")!="Deleted")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The failed save target has another catalog ownership record.");
        }
        auto& references=lease.at("References");bool found=false;
        for(auto at=references.begin();at!=references.end();++at)if(at->get<std::string>()==identity)
        {
            found=true;if(release)references.erase(at);break;
        }
        if(!found&&!release&&!allowAlreadyReleased)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The failed native save target is not the exact retained runtime reference.");
        if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}
