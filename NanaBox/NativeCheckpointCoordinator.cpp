#include "pch.h"
#include "NativeCheckpointCoordinator.h"
#include "RuntimeErrorDetail.h"
#include "NativeCheckpointRecoveryPolicy.h"
#include "NativeCheckpointRequest.h"
#include "NativeCheckpointStateCapability.h"
#include "NativeCheckpointFreshState.h"
#include "NativeCheckpointConsolidation.h"
#include "NativeCheckpointGraph.h"
#include "CheckpointStorageLocation.h"
#include "CheckpointDisk.h"
#include "CheckpointTree.h"
#include "CheckpointArtifactNative.h"
#include "ConfigurationManager.h"
#include "RuntimeControl.h"
#include "ScsiTopology.h"
#include "Utils.h"
#include <filesystem>
#include <map>
#include <set>
#include <computecore.h>
#include "HcsStoppedOwnership.h"
#include <virtdisk.h>
#include <Mile.Helpers.h>

namespace
{
    using Json=nlohmann::json;
    std::wstring Absolute(std::string const& path){return ::GetAbsolutePath(winrt::to_hstring(path).c_str());}
    std::string Guid()
    {GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    std::string Time()
    {
        SYSTEMTIME now{};::GetSystemTime(&now);char text[32]{};
        sprintf_s(text,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        return text;
    }
    using Ownership=NanaBox::HcsStoppedOwnership;
    struct Directory
    {
        std::wstring Path;
        winrt::handle Guard;
        explicit Directory(std::wstring path):Path(std::move(path))
        {
            NanaBox::CheckpointArtifacts::CreationSecurity security;
            winrt::check_bool(::CreateDirectoryW(Path.c_str(),&security.Attributes));
            Guard.attach(::CreateFileW(Path.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            winrt::check_bool(Guard.get()!=INVALID_HANDLE_VALUE);
            FILE_ATTRIBUTE_TAG_INFO info{};
            winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(),FileAttributeTagInfo,&info,sizeof(info)));
            if(!(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Checkpoint storage cannot traverse a reparse point.");
        }
        std::wstring File(std::wstring const& name)const{return Path+L"\\"+name;}
    };
    Json DiskInfo(NanaBox::CheckpointDiskInformation const& value)
    {return {{"Identifier",winrt::to_string(::FromGuid(value.Identifier))},{"BackingIdentity",value.BackingIdentity},
        {"VirtualSize",value.VirtualSize},{"PhysicalSize",value.PhysicalSize},{"StorageType",value.StorageType},{"SectorSize",value.SectorSize}};}
    NanaBox::CheckpointDiskInformation ParseDisk(Json const& value)
    {return {winrt::guid(value.at("Identifier").get<std::string>()),value.at("BackingIdentity").get<std::string>(),
        value.at("VirtualSize").get<std::uint64_t>(),value.at("PhysicalSize").get<std::uint64_t>(),
        value.at("StorageType").get<std::uint32_t>(),value.at("SectorSize").get<std::uint32_t>()};}
    void VerifyDisk(std::string const& path,Json const& expected)
    {
        auto current=NanaBox::QueryCheckpointDisk(Absolute(path));auto saved=ParseDisk(expected);
        if(current.BackingIdentity!=saved.BackingIdentity||current.Identifier!=saved.Identifier||
            current.VirtualSize!=saved.VirtualSize||current.StorageType!=saved.StorageType||current.SectorSize!=saved.SectorSize)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Checkpoint disk identity changed.");
    }
    std::string CopyState(std::string const& source,Directory const& target,wchar_t const* leaf,
        std::wstring const& configuration,std::string const& operation,std::wstring const& storageRoot,NanaBox::CheckpointArtifactKind kind)
    {
        if(source.empty())return {};
        auto original=Absolute(source),destination=target.File(leaf);
        winrt::handle file(::CreateFileW(original.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        winrt::check_bool(file.get()!=INVALID_HANDLE_VALUE);
        FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileStandardInfo,&standard,sizeof(standard)));
        if((attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||standard.Directory||standard.NumberOfLinks!=1)
            throw winrt::hresult_access_denied(L"Checkpoint state must be a regular unlinked file.");
        NanaBox::RequireCheckpointStateCopySpace(original,destination);NanaBox::CheckpointArtifactRegistry registry;
        auto intent=registry.BeginCreation(configuration,operation,storageRoot,destination,kind,{{original,kind}});
        winrt::check_bool(::CopyFileW(original.c_str(),destination.c_str(),TRUE));
        (void)NanaBox::AcknowledgeNativeCheckpointFile(registry,intent,destination);
        return winrt::to_string(destination);
    }
    void ValidateStorage(NanaBox::VirtualMachineConfiguration& config)
    {
        NanaBox::NormalizeScsiTopology(config);
        if(!config.AdditionalHcsSettings.empty())
            throw winrt::hresult_not_implemented(L"Expert HCS devices require a checkpoint capability audit before capture.");
        if(config.Gpu.AssignmentMode!=NanaBox::GpuAssignmentMode::Disabled&&!config.SaveStateFile.empty())
            throw winrt::hresult_not_implemented(L"Assigned GPU devices cannot capture or restore saved execution state. Shut down the guest before taking a disk-only checkpoint.");
        bool disk=false;
        for(auto const& device:config.ScsiDevices)
        {
            if(device.Type==NanaBox::ScsiDeviceType::PhysicalDevice)
                throw winrt::hresult_not_implemented(L"Physical passthrough disks cannot be checkpointed.");
            if(device.Type==NanaBox::ScsiDeviceType::VirtualDisk)
            {if(device.Path.empty())throw winrt::hresult_invalid_argument();(void)NanaBox::QueryCheckpointDisk(Absolute(device.Path));disk=true;}
        }
        if(!disk)throw winrt::hresult_invalid_argument(L"A checkpoint needs at least one supported virtual disk.");
    }
    void ValidateDiskBindings(NanaBox::VirtualMachineConfiguration const& configuration,Json const& bindings,bool active)
    {
        auto normalized=configuration;NanaBox::NormalizeScsiTopology(normalized);
        using Address=std::pair<std::string,std::uint32_t>;
        std::map<Address,std::wstring> expected;std::set<Address> seen;
        for(auto const& disk:normalized.ScsiDevices)
            if(disk.Type==NanaBox::ScsiDeviceType::VirtualDisk)
                expected.emplace(Address{NanaBox::ScsiControllerKey(disk.ControllerId),disk.Location},Absolute(disk.Path));
        if(!bindings.is_array()||expected.empty()||bindings.size()!=expected.size())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"The checkpoint does not bind every virtual disk exactly once.");
        for(auto const& binding:bindings)
        {
            auto const& location=binding.at("Location");
            if(!location.is_number_integer()||(!location.is_number_unsigned()&&location.get<std::int64_t>()<0)||location.get<std::uint64_t>()>=64)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Invalid checkpoint disk address.");
            Address address{NanaBox::ScsiControllerKey(binding.at("ControllerId").get<std::string>()),location.get<std::uint32_t>()};
            auto found=expected.find(address);
            if(found==expected.end()||!seen.emplace(address).second||
                ::_wcsicmp(found->second.c_str(),Absolute(binding.at(active?"Child":"Parent").get<std::string>()).c_str()))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"The checkpoint disk binding does not match its saved configuration.");
        }
    }
    void EnsureNoPending(NanaBox::CheckpointCatalogStore const& store)
    {if(store.ReadOperation().Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint journal before starting the VM or another operation.");}
    Json& Find(Json& catalog,std::string const& id)
    {
        for(auto& entry:catalog.at("Checkpoints"))if(NanaBox::NormalizeCheckpointTreeId(entry.at("Id").get<std::string>())==id)return entry;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"The checkpoint no longer exists.");
    }
    void PublishConfiguration(std::wstring const& path,std::string const& expected,NanaBox::VirtualMachineConfiguration const& config)
    {
        NanaBox::RequireCheckpointConfigurationPublication(path,config,NanaBox::CheckpointArtifactWorkingDirectory());
        ::WriteAllTextToUtf8TextFile(path,NanaBox::SerializeConfiguration(config),&expected);
    }
}

NanaBox::NativeCheckpointCoordinator::NativeCheckpointCoordinator(std::wstring const& path)
    :ConfigurationPath(::GetAbsolutePath(path)),Store(ConfigurationPath){}

nlohmann::json NanaBox::NativeCheckpointCoordinator::List()const
{
    auto catalog=Store.Read().Value;auto pending=Store.ReadOperation();
    catalog["PendingOperation"]=pending.Exists?pending.Value:Json(nullptr);return catalog;
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::CaptureStopped(
    std::string const& name,CheckpointPolicy const& policy,NativeCheckpointConsistency consistency,std::optional<std::uint64_t> revision,
    std::optional<std::string> expectedConfigurationContent,std::string const& continuationOperationId,
    std::function<void()> const& checkDeadline)
{
    char const* stage="validate policy";
    try
    {
    (void)SerializeCheckpointPolicy(policy);
    if(!policy.Enabled||name.empty()||name.size()>4096||name.find('\0')!=std::string::npos)throw winrt::hresult_invalid_argument();
    stage="read source configuration";
    auto expected=::ReadAllTextFromUtf8TextFile(ConfigurationPath);auto original=DeserializeConfiguration(expected);
    if(expectedConfigurationContent&&expected!=*expectedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed before checkpoint capture. Reload it before retrying.");
    stage="acquire stopped HCS ownership";
    Ownership owner(original);
    stage="enroll source configuration";
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=expected)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed while acquiring checkpoint ownership.");
    stage="read continuation journal";
    auto continuation=Store.ReadOperation();
    if(continuationOperationId.empty())EnsureNoPending(Store);
    else
    {
        if(!continuation.Exists||policy.Mode!=CheckpointMode::Production||consistency!=NativeCheckpointConsistency::GuestQuiesced||original.SaveStateFile.empty())
            throw winrt::hresult_illegal_method_call(L"The production continuation journal does not prove this saved, guest-quiesced cut.");
        RequireNativeProductionContinuationJournal(continuation.Value,continuationOperationId,expected);
    }
    stage="validate source storage";
    ValidateStorage(original);if(checkDeadline)checkDeadline();
    if(consistency==NativeCheckpointConsistency::SavedExecutionState&&
        (policy.Mode!=CheckpointMode::Standard||original.SaveStateFile.empty()))
        throw winrt::hresult_invalid_argument(L"Standard running capture requires a saved execution state.");
    if(consistency==NativeCheckpointConsistency::GuestQuiesced&&policy.Mode!=CheckpointMode::Production)
        throw winrt::hresult_invalid_argument(L"Guest-quiesced capture requires production mode.");
    stage="read checkpoint catalog";
    auto catalog=Store.Read();
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    auto id=continuationOperationId.empty()?Guid():continuation.Value.at("Payload").at("CheckpointId").get<std::string>();
    Json payload={{"CheckpointId",id},{"OriginalConfiguration",Json::parse(expected)},{"ExpectedConfigurationContent",expected},
        {"Consistency",consistency==NativeCheckpointConsistency::Offline?"Offline":consistency==NativeCheckpointConsistency::SavedExecutionState?"SavedExecutionState":"GuestQuiesced"},
        {"CreatedDisks",Json::array()},{"ArtifactReferenceProtocol",1}};
    stage="select checkpoint bulk storage";
    CheckpointStorageLocation storage(ConfigurationPath,policy.Location,Store.Directory());
    if(!continuationOperationId.empty())payload=continuation.Value.at("Payload");
    stage="begin checkpoint operation";
    auto operation=continuationOperationId.empty()?Store.BeginOperation(catalog,"Create",payload):continuation;
    stage="create capture directory";
    Directory directory(storage.Path+L"\\Capture-"+winrt::to_hstring(id).c_str());
    auto frozen=original,next=original;
    auto operationId=operation.Value.at("Id").get<std::string>();CheckpointArtifactRegistry artifacts;
    try
    {
    stage="copy saved state files";
    frozen.GuestStateFile=CopyState(original.GuestStateFile,directory,L"Guest.vmgs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::GuestState);
    if(checkDeadline)checkDeadline();
    frozen.RuntimeStateFile=CopyState(original.RuntimeStateFile,directory,L"Runtime.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::RuntimeState);
    if(checkDeadline)checkDeadline();
    // A production cut may use temporary RAM solely to continue the original
    // running guest. Its retained checkpoint configuration never contains RAM.
    // The active next configuration keeps the temporary source until Start()
    // consumes it; that is not a production restore payload.
    frozen.SaveStateFile=policy.Mode==CheckpointMode::Production?std::string():CopyState(original.SaveStateFile,directory,L"Memory.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::MemoryState);
    }
    catch(winrt::hresult_error const& error)
    {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_DISK_QUOTA_EXCEEDED))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
    Json disks=Json::array();
    for(std::size_t i=0;i<original.ScsiDevices.size();++i)
    {
        auto const& device=original.ScsiDevices[i];if(device.Type!=ScsiDeviceType::VirtualDisk)continue;
        if(checkDeadline)checkDeadline();
        stage="inspect source disk";
        auto parent=Absolute(device.Path);auto information=QueryCheckpointDisk(parent);
        auto child=directory.File(L"Current-"+std::to_wstring(i)+(information.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx"));
        Json intent={{"ControllerId",device.ControllerId},{"Location",device.Location},{"Parent",winrt::to_string(parent)},
            {"ParentInfo",DiskInfo(information)},{"Child",winrt::to_string(child)}};
        payload["CreatedDisks"].push_back(intent);operation=Store.AdvanceOperation(operation,"CreatingDisks",payload);
        try
        {
            RequireCheckpointAvailableSpace(child,64ull*1024*1024);
            stage="reserve child disk creation";
            auto creation=artifacts.BeginCreation(ConfigurationPath,operationId,storage.Path,child,CheckpointArtifactKind::VirtualDisk,{{parent,CheckpointArtifactKind::VirtualDisk}});
            stage="create and acknowledge child disk";
            auto created=CreateCheckpointDiskChild(parent,child,true);(void)AcknowledgeNativeCheckpointFile(artifacts,creation,child,created.BackingIdentity);intent["ChildInfo"]=DiskInfo(created);
        }
        catch(winrt::hresult_error const& error)
        {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_DISK_QUOTA_EXCEEDED))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
        payload["CreatedDisks"].back()=intent;operation=Store.AdvanceOperation(operation,"DisksCreated",payload);
        frozen.ScsiDevices[i].Path=winrt::to_string(parent);next.ScsiDevices[i].Path=winrt::to_string(child);disks.push_back(intent);
    }
    auto record=Json{{"Id",id},{"ParentId",catalog.Value.value("CurrentParentId",std::string())},{"Name",name},{"CreatedUtc",Time()},
        {"Mode",CheckpointModeName(policy.Mode)},{"Automatic",policy.Automatic},{"Consistency",payload.at("Consistency")},
        {"Configuration",Json::parse(SerializeConfiguration(frozen))},{"StateCapture",NativeCheckpointStateCaptureWitness(frozen)},{"Disks",disks}};
    if(!continuationOperationId.empty())
    {
        record["CaptureMethod"]="SavedContinuation";record["PausedCutConfirmed"]=true;
        record["SourceRuntimeEpoch"]=payload.at("SourceRuntimeEpoch");
        record["SourceRuntimeGeneration"]=payload.at("SourceRuntimeGeneration");
    }
    payload["NextConfiguration"]=Json::parse(SerializeConfiguration(next));payload["Checkpoint"]=record;
    if(checkDeadline)checkDeadline();
    stage="prepare configuration publication";
    operation=Store.AdvanceOperation(operation,"PublishingConfiguration",payload);
    CheckpointArtifactStore::Guard publication;
    CheckpointMaintenance::RequireConfigurationAllowed(frozen,CheckpointArtifactWorkingDirectory());
    stage="publish active configuration";
    PublishConfiguration(ConfigurationPath,expected,next);
    operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto updated=catalog.Value;updated["Checkpoints"].push_back(record);updated["CurrentParentId"]=id;updated["ActiveDisks"]=disks;
    stage="publish checkpoint artifacts and catalog";
    auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated),!continuationOperationId.empty());
    return {id,published.Value,std::move(next)};
    }
    catch(...) {RuntimeErrors::Rethrow("NativeCheckpointCreate",stage);}
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::CaptureRunningProduction(
    std::string const& name,CheckpointPolicy const& policy,std::string const& expected,
    std::string const& runtimeEpoch,std::uint64_t generation,std::function<void()> const& beginCut,
    NativeCheckpointDiskPivot const& pivot,std::function<void()> const& confirmCut,
    std::function<void()> const& finishCut,std::optional<std::uint64_t> revision)
{
    (void)SerializeCheckpointPolicy(policy);
    if(!policy.Enabled||policy.Mode!=CheckpointMode::Production||name.empty()||name.size()>4096||
        name.find('\0')!=std::string::npos||!beginCut||!pivot||!confirmCut||!finishCut)throw winrt::hresult_invalid_argument();
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=expected)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto original=DeserializeConfiguration(expected);ValidateStorage(original);EnsureNoPending(Store);
    RequireNativeOnlineProductionStateCapture(original);
    if(!original.SaveStateFile.empty())throw winrt::hresult_illegal_method_call(L"A live production checkpoint cannot contain saved RAM.");
    CheckpointArtifactRegistry artifacts;artifacts.EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    auto catalog=Store.Read();
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    // Policy storage is still validated for catalog/state storage. Each writable
    // child is placed beside its parent volume until cross-volume live binding
    // has an independently verified implementation.
    CheckpointStorageLocation storage(ConfigurationPath,policy.Location,Store.Directory());
    auto id=Guid();Json payload={{"CheckpointId",id},{"ExpectedConfigurationContent",expected},
        {"OriginalConfiguration",Json::parse(expected)},{"Consistency","GuestQuiesced"},
        {"OnlineCapture",true},{"RuntimeEpoch",runtimeEpoch},{"RuntimeGeneration",generation},
        {"CreatedDisks",Json::array()},{"ArtifactReferenceProtocol",1},{"CutConfirmed",false}};
    auto operation=Store.BeginOperation(catalog,"Create",payload);
    auto operationId=operation.Value.at("Id").get<std::string>();auto frozen=original,next=original;
    frozen.SaveStateFile.clear();frozen.RuntimeStateFile.clear();frozen.GuestStateFile.clear();
    for(std::size_t i=0;i<original.ScsiDevices.size();++i)
    {
        auto const& device=original.ScsiDevices[i];if(device.Type!=ScsiDeviceType::VirtualDisk)continue;
        auto parent=Absolute(device.Path);auto info=QueryCheckpointDisk(parent);
        auto root=std::filesystem::path(parent).parent_path().wstring()+L"\\NanaBox-Checkpoint-"+winrt::to_hstring(id).c_str()+L"-"+std::to_wstring(i);
        Directory directory(root);auto staging=directory.File(L"Staging.vhdx"),child=directory.File(L"Current.vhdx");
        Json disk={{"ControllerId",device.ControllerId},{"Location",device.Location},{"Parent",winrt::to_string(parent)},
            {"ParentInfo",DiskInfo(info)},{"Child",winrt::to_string(child)},{"StagingParent",winrt::to_string(staging)},
            {"DeviceIndex",i},{"PivotState","Prepared"}};
        payload["CreatedDisks"].push_back(disk);operation=Store.AdvanceOperation(operation,"PreparingOnlineDisks",payload);
        RequireCheckpointAvailableSpace(child,128ull*1024*1024);
        auto stageIntent=artifacts.BeginCreation(ConfigurationPath,operationId,root,staging,CheckpointArtifactKind::VirtualDisk);
        auto childIntent=artifacts.BeginCreation(ConfigurationPath,operationId,root,child,CheckpointArtifactKind::VirtualDisk,{{parent,CheckpointArtifactKind::VirtualDisk}});
        auto created=PrepareOnlineCheckpointDiskChild(parent,staging,child);
        (void)AcknowledgeNativeCheckpointFile(artifacts,stageIntent,staging);
        (void)AcknowledgeNativeCheckpointFile(artifacts,childIntent,child,created.BackingIdentity);
        disk["ChildInfo"]=DiskInfo(created);payload["CreatedDisks"].back()=disk;
        next.ScsiDevices[i].Path=winrt::to_string(child);
        operation=Store.AdvanceOperation(operation,"OnlineDisksPrepared",payload);
    }
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=expected)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    beginCut();
    for(auto& disk:payload["CreatedDisks"])
    {
        confirmCut();auto parent=Absolute(disk.at("Parent").get<std::string>()),child=Absolute(disk.at("Child").get<std::string>());
        BindOnlineCheckpointDiskChild(parent,child,ParseDisk(disk.at("ParentInfo")),ParseDisk(disk.at("ChildInfo")));
        disk["ParentInfo"]=DiskInfo(QueryCheckpointDisk(parent));
        // HCS wiring calls these after local request admission and on observed
        // terminal success. A failed local precondition must not pretend that
        // this disk was submitted; a failed post-pivot lease probe must not
        // discard a terminal native result.
        confirmCut();
        bool attempted=false, confirmed=false;
        pivot(next.ScsiDevices[disk.at("DeviceIndex").get<std::size_t>()],
            [&]
            {
                if (attempted || confirmed) throw winrt::hresult_illegal_method_call();
                disk["PivotState"]="Attempted";
                operation=Store.AdvanceOperation(operation,"PivotingOnlineDisk",payload);
                attempted=true;
            },
            [&]
            {
                if (!attempted || confirmed) throw winrt::hresult_illegal_method_call();
                disk["PivotState"]="Confirmed";
                operation=Store.AdvanceOperation(operation,"OnlineDiskPivoted",payload);
                confirmed=true;
            });
        if (!confirmed)
            throw winrt::hresult_error(E_UNEXPECTED,L"The native disk pivot returned without its durable result.");
        confirmCut();
    }
    confirmCut();finishCut();payload["CutConfirmed"]=true;
    auto disks=payload.at("CreatedDisks");
    auto record=Json{{"Id",id},{"ParentId",catalog.Value.value("CurrentParentId",std::string())},{"Name",name},{"CreatedUtc",Time()},
        {"Mode","Production"},{"Automatic",policy.Automatic},{"Consistency","GuestQuiesced"},
        {"Configuration",Json::parse(SerializeConfiguration(frozen))},{"StateCapture",NativeCheckpointStateCaptureWitness(frozen)},{"Disks",disks}};
    payload["NextConfiguration"]=Json::parse(SerializeConfiguration(next));payload["Checkpoint"]=record;
    operation=Store.AdvanceOperation(operation,"OnlineCutConfirmed",payload);
    CheckpointArtifactStore::Guard publication;
    CheckpointMaintenance::RequireConfigurationAllowed(frozen,CheckpointArtifactWorkingDirectory());
    PublishConfiguration(ConfigurationPath,expected,next);
    // Config and catalog can commit before guest thaw (release permits
    // writes), but keep the original operation and its artifact intents until
    // the exact owner receives a thaw acknowledgement.
    operation=Store.AdvanceOperation(operation,NativeOnlineThawPendingPhase,payload);
    auto updated=catalog.Value;updated["Checkpoints"].push_back(record);updated["CurrentParentId"]=id;updated["ActiveDisks"]=disks;
    auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated),true);
    return {id,published.Value,std::move(next)};
}

nlohmann::json NanaBox::NativeCheckpointCoordinator::FinishRunningProductionThaw(
    std::string const& operationId, std::string const& epoch, std::uint64_t generation,
    std::uint64_t revision, std::string const& content, std::function<void()> const& confirmThaw)
{
    auto catalog = Store.Read();
    auto operation = Store.ReadOperation();
    auto conflict = []()
    {
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The online checkpoint publication or runtime changed. Its recovery files were retained.");
    };
    if (!operation.Exists || catalog.Value.at("Revision") != revision ||
        ::ReadAllTextFromUtf8TextFile(ConfigurationPath) != content) conflict();
    auto stage = ClassifyNativeOnlineThaw(catalog.Value, operation.Value, content, operationId, epoch, generation);
    if (stage == NativeOnlineThawState::Conflict) conflict();
    // Do not hold the artifact or catalog lock across the guest round-trip.
    // No request ever supplies or reconstitutes a guest capability from disk.
    if (stage == NativeOnlineThawState::Awaiting)
    {
        if (!confirmThaw) throw winrt::hresult_invalid_argument();
        confirmThaw();
    }

    CheckpointArtifactStore::Guard publication;
    auto liveCatalog = Store.Read();
    auto liveOperation = Store.ReadOperation();
    if (::ReadAllTextFromUtf8TextFile(ConfigurationPath) != content ||
        liveCatalog.Content != catalog.Content || liveOperation.Content != operation.Content) conflict();
    if (stage == NativeOnlineThawState::Awaiting)
    {
        auto payload = operation.Value.at("Payload");
        payload["GuestThawConfirmed"] = true;
        operation = Store.AdvanceOperation(operation, NativeOnlineThawRecordedPhase, std::move(payload));
    }
    Store.CompleteOperation(operation);
    if (!CompleteCheckpointArtifactPublication(ConfigurationPath, operation))
        liveCatalog.Value["ArtifactMaintenancePending"] = true;
    return std::move(liveCatalog.Value);
}

NanaBox::CheckpointCatalogSnapshot NanaBox::NativeCheckpointCoordinator::Rename(
    std::string const& id, std::string const& name, std::uint64_t revision,
    std::optional<std::string> const& liveConfiguration)
{
    auto content = ::ReadAllTextFromUtf8TextFile(ConfigurationPath);
    std::optional<Ownership> stopped;
    if (!liveConfiguration)
        stopped.emplace(DeserializeConfiguration(content));
    else if (*liveConfiguration != content)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The active VM configuration changed; refresh before renaming a checkpoint.");

    auto catalog = Store.Read();
    if (catalog.Value.at("Revision").get<std::uint64_t>() != revision ||
        ::ReadAllTextFromUtf8TextFile(ConfigurationPath) != content)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The VM configuration or checkpoint catalog changed; refresh before renaming.");
    auto next = catalog.Value;
    if (!RenameNativeCheckpointLabel(next, id, name))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), L"The checkpoint no longer exists.");
    // Commit compares the exact catalog and excludes a concurrent journal
    // under the same lock. No disk or runtime configuration is written.
    return Store.Commit(catalog, std::move(next));
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RestoreStopped(std::string const& requested,std::optional<std::uint64_t> revision)
{
    auto id=NormalizeCheckpointTreeId(requested);auto expected=::ReadAllTextFromUtf8TextFile(ConfigurationPath);
    auto current=DeserializeConfiguration(expected);Ownership owner(current);EnsureNoPending(Store);
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    auto catalog=Store.Read();
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    auto record=Find(catalog.Value,id);auto frozen=DeserializeConfiguration(record.at("Configuration").dump());ValidateStorage(frozen);
    if(record.contains("StateCapture"))RequireNativeCheckpointStateCaptureWitness(record.at("StateCapture"),frozen);
    else RequireNativeLegacyCheckpointStateRestore(frozen,current);
    ValidateDiskBindings(frozen,record.at("Disks"),false);
    if(frozen.HcsIdentity.KernelName(frozen.Name)!=current.HcsIdentity.KernelName(current.Name)||
        !SameHcsNamespaceIdentity(frozen.HcsIdentity,current.HcsIdentity))
        throw winrt::hresult_access_denied(L"Checkpoint identity does not match this VM.");
    CheckpointStorageLocation storage(ConfigurationPath,current.HasCheckpointSettings?current.CheckpointSettings.Location:std::string(),Store.Directory());
    NativeCheckpointFreshState freshState(frozen.GuestStateFile.empty(),frozen.RuntimeStateFile.empty());
    auto operation=Store.BeginOperation(catalog,"Restore",{{"CheckpointId",id},{"ExpectedConfigurationContent",expected},
        {"CreatedDisks",Json::array()},{"ArtifactReferenceProtocol",1},{"RestoreDiskJournalVersion",1},{"RestoreStateArtifactProtocol",1}});
    auto payload=operation.Value.at("Payload");
    Directory directory(storage.Path+L"\\Restore-"+winrt::to_hstring(Guid()).c_str());
    auto next=frozen;next.Name=current.Name;next.HasCheckpointSettings=current.HasCheckpointSettings;next.CheckpointSettings=current.CheckpointSettings;Json active=Json::array();
    auto operationId=operation.Value.at("Id").get<std::string>();CheckpointArtifactRegistry artifacts;
    try
    {
    next.GuestStateFile=frozen.GuestStateFile.empty()?
        freshState.CreateArtifact(ConfigurationPath,operationId,storage.Path,directory.File(L"Guest.vmgs"),CheckpointArtifactKind::GuestState):
        CopyState(frozen.GuestStateFile,directory,L"Guest.vmgs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::GuestState);
    next.RuntimeStateFile=frozen.RuntimeStateFile.empty()?
        freshState.CreateArtifact(ConfigurationPath,operationId,storage.Path,directory.File(L"Runtime.vmrs"),CheckpointArtifactKind::RuntimeState):
        CopyState(frozen.RuntimeStateFile,directory,L"Runtime.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::RuntimeState);
    next.SaveStateFile=CopyState(frozen.SaveStateFile,directory,L"Memory.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::MemoryState);
    }
    catch(winrt::hresult_error const& error)
    {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_DISK_QUOTA_EXCEEDED))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
    for(auto const& disk:record.at("Disks"))
    {
        auto parent=disk.at("Parent").get<std::string>();VerifyDisk(parent,disk.at("ParentInfo"));bool found=false;
        for(std::size_t i=0;i<next.ScsiDevices.size();++i)
        {
            auto& device=next.ScsiDevices[i];
            if(device.ControllerId!=disk.at("ControllerId").get<std::string>()||
                device.Location!=disk.at("Location").get<std::uint32_t>())continue;
            auto info=ParseDisk(disk.at("ParentInfo"));auto child=directory.File(L"Current-"+std::to_wstring(i)+(info.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx"));
            auto binding=disk;
            binding["Child"]=winrt::to_string(child);binding.erase("ChildInfo");
            payload["CreatedDisks"].push_back(binding);
            operation=Store.AdvanceOperation(operation,"CreatingDisks",payload);
            try
            {
                RequireCheckpointAvailableSpace(child,64ull*1024*1024);
                auto creation=artifacts.BeginCreation(ConfigurationPath,operationId,storage.Path,child,CheckpointArtifactKind::VirtualDisk,{{Absolute(parent),CheckpointArtifactKind::VirtualDisk}});
                auto created=CreateCheckpointDiskChild(Absolute(parent),child,true);
                (void)AcknowledgeNativeCheckpointFile(artifacts,creation,child,created.BackingIdentity);
                binding["ChildInfo"]=DiskInfo(created);
            }
            catch(winrt::hresult_error const& error)
            {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_DISK_QUOTA_EXCEEDED))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
            payload["CreatedDisks"].back()=binding;
            operation=Store.AdvanceOperation(operation,"DisksCreated",payload);
            device.Path=winrt::to_string(child);active.push_back(std::move(binding));found=true;break;
        }
        if(!found)throw winrt::hresult_access_denied(L"Checkpoint disk address is missing from its saved configuration.");
    }
    payload["NextConfiguration"]=Json::parse(SerializeConfiguration(next));payload["ActiveDisks"]=active;
    RequireNativeRestoreDiskJournal(payload,record.at("Disks"));
    operation=Store.AdvanceOperation(operation,"PublishingConfiguration",payload);
    CheckpointArtifactStore::Guard publication;
    auto statePins=PinNativeRestoreStateArtifacts(publication,ConfigurationPath,operationId,next,!frozen.SaveStateFile.empty());
    PublishConfiguration(ConfigurationPath,expected,next);operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto updated=catalog.Value;updated["CurrentParentId"]=id;updated["ActiveDisks"]=active;auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated));
    return {id,published.Value,std::move(next)};
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RemoveCurrentLeafStopped(std::string const& requested,std::optional<std::uint64_t> revision)
{
    return ConsolidateCurrentNativeCheckpointStopped(ConfigurationPath,requested,revision);
}
NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RecoverStopped(std::optional<std::uint64_t> revision,
    std::optional<std::string> expectedCaptureConfigurationContent)
{
    auto content=::ReadAllTextFromUtf8TextFile(ConfigurationPath);auto current=DeserializeConfiguration(content);
    if(expectedCaptureConfigurationContent&&(DeserializeConfiguration(*expectedCaptureConfigurationContent).Name!=current.Name||
        !SameHcsNamespaceIdentity(DeserializeConfiguration(*expectedCaptureConfigurationContent).HcsIdentity,current.HcsIdentity)))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The saved runtime configuration belongs to another VM identity.");
    Ownership owner(current);
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=content)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed while acquiring checkpoint recovery ownership.");
    auto catalog=Store.Read();auto operation=Store.ReadOperation();
    if(expectedCaptureConfigurationContent)
    {
        // Automatic continuation may recover only the capture transaction
        // derived from its own saved runtime, never an unrelated disk edit.
        bool matches=operation.Exists?
            operation.Value.value("Kind",std::string())=="Create"&&
                operation.Value.at("Payload").value("ExpectedConfigurationContent",std::string())==*expectedCaptureConfigurationContent:
            content==*expectedCaptureConfigurationContent;
        if(!matches)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The configuration or checkpoint transaction changed outside this saved runtime. Automatic continuation was refused.");
    }
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    if(!operation.Exists)return {"",catalog.Value,std::move(current)};
    auto payload=operation.Value.at("Payload");auto id=payload.at("CheckpointId").get<std::string>();
    if(payload.value("ContinuationCapture",false)&&!expectedCaptureConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE),
            L"This production operation owns a saved guest freeze lease. The current process has no proof that it owns the original thaw token. Its journal and continuation RAM were retained; automatic recovery cannot report success.");
    auto kind=operation.Value.at("Kind").get<std::string>();
    if(kind=="Consolidate")return RecoverNativeCheckpointConsolidationStopped(ConfigurationPath,revision);
    if(kind=="RemoveGraph")return RecoverNativeCheckpointGraphStopped(ConfigurationPath,
        revision.value_or(catalog.Value.at("Revision").get<std::uint64_t>()));
    auto publicationState = NativeCheckpointPublicationState(catalog.Value, operation.Value, content);
    if (publicationState == NativePublicationState::Conflict)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The checkpoint journal, active configuration and catalog do not agree. All recovery files were retained.");
    if(payload.value("OnlineCapture",false))
    {
        try
        {
            if(kind!="Create")throw std::invalid_argument("Unexpected online checkpoint operation kind");
            RequireNativeOnlineCheckpointRecoveryState(payload);
        }
        catch(std::exception const&)
        {
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RECOVERY_FAILURE),
                L"The online disk cut is unknown, partial or malformed. Retain all files and obtain authoritative attachment evidence before recovery.");
        }
    }
    auto before=payload.at("ExpectedConfigurationContent").get<std::string>();
    auto beforeConfig=DeserializeConfiguration(before);
    if(beforeConfig.Name!=current.Name || !SameHcsNamespaceIdentity(beforeConfig.HcsIdentity,current.HcsIdentity) ||
        beforeConfig.HcsIdentity.KernelName(beforeConfig.Name)!=current.HcsIdentity.KernelName(current.Name))
        throw winrt::hresult_access_denied(L"Recovery VM identity changed.");
    auto next=payload.contains("NextConfiguration")?DeserializeConfiguration(payload.at("NextConfiguration").dump()):beforeConfig;
    auto nextContent=std::string("\xEF\xBB\xBF")+SerializeConfiguration(next);
    if(content!=before&&content!=nextContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed outside the pending checkpoint transaction.");
    if(next.Name!=current.Name || !SameHcsNamespaceIdentity(next.HcsIdentity,current.HcsIdentity) ||
        next.HcsIdentity.KernelName(next.Name)!=current.HcsIdentity.KernelName(current.Name))
        throw winrt::hresult_access_denied(L"Recovered checkpoint configuration changed the VM identity.");
    std::optional<bool> restoreMemoryExpected;
    if(payload.contains("NextConfiguration")&&(kind=="Create"||kind=="Restore"))
    {
        auto const& disks=kind=="Create"?payload.at("Checkpoint").at("Disks"):payload.at("ActiveDisks");
        ValidateDiskBindings(next,disks,true);
        auto frozen=DeserializeConfiguration((kind=="Create"?payload.at("Checkpoint"):Find(catalog.Value,id)).at("Configuration").dump());
        auto const& checkpoint=kind=="Create"?payload.at("Checkpoint"):Find(catalog.Value,id);
        if(checkpoint.contains("StateCapture"))RequireNativeCheckpointStateCaptureWitness(checkpoint.at("StateCapture"),frozen);
        else if(kind=="Restore")RequireNativeLegacyCheckpointStateRestore(frozen,beforeConfig);
        if(payload.value("OnlineCapture",false))RequireNativeOnlineCheckpointRetainedState(beforeConfig,frozen);
        ValidateDiskBindings(frozen,disks,false);
        if(kind=="Create"&&disks!=payload.at("CreatedDisks"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Checkpoint creation records disagree about the new disks.");
        if(kind=="Restore")
        {
            RequireNativeRestoreDiskJournal(payload,checkpoint.at("Disks"));
            if(payload.contains("RestoreStateArtifactProtocol"))
            {
                auto const& protocol=payload.at("RestoreStateArtifactProtocol");
                if(!protocol.is_number_integer()||protocol!=1)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Invalid restore state-artifact protocol.");
                restoreMemoryExpected=!frozen.SaveStateFile.empty();
            }
        }
        for(auto const& disk:disks)
        {
            VerifyDisk(disk.at("Parent").get<std::string>(),disk.at("ParentInfo"));
            VerifyDisk(disk.at("Child").get<std::string>(),disk.at("ChildInfo"));
        }
    }
    auto pinRestoredState=[&](CheckpointArtifactStore::Guard const& publication)
    {
        if(!restoreMemoryExpected.has_value())return std::vector<winrt::handle>{};
        auto operationId=CanonicalNativeCheckpointId(operation.Value.at("Id").get<std::string>());
        return PinNativeRestoreStateArtifacts(publication,ConfigurationPath,operationId,next,*restoreMemoryExpected);
    };
    if(publicationState == NativePublicationState::Committed)
    {
        CheckpointArtifactStore::Guard publication;
        auto statePins=pinRestoredState(publication);
        if (::ReadAllTextFromUtf8TextFile(ConfigurationPath) != content)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(!payload.value("ContinuationCapture",false))
        {
            Store.CompleteOperation(operation);
            if(!CompleteCheckpointArtifactPublication(ConfigurationPath,operation))
                catalog.Value["ArtifactMaintenancePending"]=true;
        }
        return {id,catalog.Value,std::move(current)};
    }
    if(!payload.contains("NextConfiguration")&&(kind=="Create"||kind=="Restore"))
    {
        if(payload.contains("Checkpoint")||payload.contains("ActiveDisks")||content!=before)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Incomplete checkpoint preparation does not match the original configuration.");
        CheckpointArtifactStore::Guard publication;
        if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=before)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(payload.contains("NoOpCatalog"))
        {
            if(operation.Value.at("Phase")!="AbandonedPreparationReady"||payload.at("NoOpCatalog")!=catalog.Value)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Abandoned checkpoint preparation no longer matches its catalog.");
        }
        else
        {
            payload["NoOpCatalog"]=catalog.Value;
            operation=Store.AdvanceOperation(operation,"AbandonedPreparationReady",payload);
        }
        if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=before)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The original configuration changed before no-op checkpoint publication.");
        auto settled=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,catalog.Value,payload.value("ContinuationCapture",false));
        return {id,std::move(settled.Value),std::move(current)};
    }
    if(payload.contains("NoOpCatalog"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"A no-op journal contains conflicting checkpoint publication data.");
    auto updated=catalog.Value;
    if(kind=="Delete")
        throw winrt::hresult_not_implemented(
            L"The pending deletion needs ownership-aware consolidation recovery. Its files and journal were retained; an ambiguous merge was not retried.");
    if(payload.contains("NextConfiguration"))
    {
        if(kind=="Create")
        {
            auto const& record=payload.at("Checkpoint");
            for(auto const& disk:payload.at("CreatedDisks"))
            {VerifyDisk(disk.at("Parent").get<std::string>(),disk.at("ParentInfo"));VerifyDisk(disk.at("Child").get<std::string>(),disk.at("ChildInfo"));}
            updated["Checkpoints"].push_back(record);updated["CurrentParentId"]=id;updated["ActiveDisks"]=record.at("Disks");
        }
        else if(kind=="Restore")
        {
            updated["CurrentParentId"]=id;updated["ActiveDisks"]=payload.at("ActiveDisks");
        }
        else throw winrt::hresult_access_denied(L"Unknown checkpoint recovery operation.");
    }
    else throw winrt::hresult_access_denied();
    CheckpointArtifactStore::Guard publication;
    auto statePins=pinRestoredState(publication);
    if(kind=="Create"&&payload.contains("Checkpoint"))
        CheckpointMaintenance::RequireConfigurationAllowed(DeserializeConfiguration(payload.at("Checkpoint").at("Configuration").dump()),CheckpointArtifactWorkingDirectory());
    if (content != nextContent) PublishConfiguration(ConfigurationPath,content,next);
    else RequireCheckpointConfigurationPublication(ConfigurationPath,next,CheckpointArtifactWorkingDirectory());
    if (::ReadAllTextFromUtf8TextFile(ConfigurationPath) != nextContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated),payload.value("ContinuationCapture",false));
    return {id,published.Value,std::move(next)};
}
