// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactNative.h"
#include "HcsStoppedOwnership.h"
#include "ConfigurationManager.h"
#include "ScsiTopology.h"
#include <functional>
#include <memory>

namespace NanaBox::HcsClone
{
using Json = nlohmann::json;

// The broker supplies only its already registered, protected source snapshot.
// Target and journal names are broker-generated, never caller-selected files.
struct StorageRequest
{
    std::wstring SourceConfigurationPath, SourceWorkingDirectory;
    std::wstring TargetConfigurationPath, StorageDirectory, JournalPath;
    std::string TargetName, OperationId;
    Json ResumeJournal = Json::object();
};
struct StorageResult
{
    VirtualMachineConfiguration Configuration;
    Json Journal;
    bool Ready = false;
};

// Shared by the broker's read-only plan and the execution blueprint before
// any creation intent/output. VHD1 consolidation has a separate identity model.
inline void RequireIndependentCloneDisk(CheckpointDiskInformation const& information)
{
    if(information.StorageType!=VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
            L"Independent disk clones currently require VHDX. Legacy VHD remains supported by checkpoint consolidation.");
}

inline Json DescribeDisk(CheckpointDiskInformation const& value)
{
    return {{"Identifier",winrt::to_string(::FromGuid(value.Identifier))},{"BackingIdentity",value.BackingIdentity},
        {"VirtualSize",value.VirtualSize},{"PhysicalSize",value.PhysicalSize},
        {"StorageType",value.StorageType},{"SectorSize",value.SectorSize}};
}
inline Json DescribeFile(HANDLE file)
{
    auto value = CheckpointArtifacts::Inspect(file);
    return {{"BackingIdentity",value.Identity},{"Creation",value.Creation},{"Write",value.Write},
        {"Change",value.Change},{"Length",value.Length}};
}

// Source handles deny writes/deletion for the whole multi-disk transaction.
// Keeping every ancestor pinned also protects names passed to the native API.
class SourceFile
{
    std::vector<winrt::handle> Directories;
public:
    std::wstring Path;
    winrt::handle File;
    explicit SourceFile(std::wstring path):Path(std::move(path))
    {
        RuntimeStorage::CheckNoReparse(Path);
        for(auto directory=std::filesystem::path(Path).parent_path();!directory.empty();)
        {
            winrt::handle pin(::CreateFileW(directory.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
            if(pin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO tag{};
            winrt::check_bool(::GetFileInformationByHandleEx(pin.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
            if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Clone sources cannot traverse linked directories.");
            Directories.push_back(std::move(pin));
            if(Directories.size()>128)throw winrt::hresult_invalid_argument();
            auto parent=directory.parent_path();if(parent==directory)break;directory=std::move(parent);
        }
        File.attach(::CreateFileW(Path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(File.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        (void)DescribeFile(File.get());
    }
};

inline void CopyRegularFile(SourceFile& source,std::wstring const& target)
{
    CheckpointArtifacts::CreationSecurity security;
    winrt::handle output(::CreateFileW(target.c_str(),GENERIC_WRITE|GENERIC_READ,FILE_SHARE_READ,
        &security.Attributes,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(output.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    LARGE_INTEGER beginning{};
    winrt::check_bool(::SetFilePointerEx(source.File.get(),beginning,nullptr,FILE_BEGIN));
    std::vector<char> buffer(1024*1024);
    for(;;)
    {
        DWORD read=0;winrt::check_bool(::ReadFile(source.File.get(),buffer.data(),static_cast<DWORD>(buffer.size()),&read,nullptr));
        if(!read)break;
        for(DWORD offset=0;offset<read;)
        {
            DWORD written=0;winrt::check_bool(::WriteFile(output.get(),buffer.data()+offset,read-offset,&written,nullptr));
            if(!written)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
            offset+=written;
        }
    }
    winrt::check_bool(::FlushFileBuffers(output.get()));
}

// persistJournal MUST flush protected broker metadata before it returns. It is
// called before native creation and after each acknowledgement. It must never
// publish a target registration until Ready=true. ResumeJournal is read only
// from that protected metadata; no management request may supply its contents.
inline StorageResult ExecuteStoppedCloneStorage(StorageRequest const& request,
    std::function<void(Json const&)> const& persistJournal)
{
    if(!persistJournal||request.TargetName.empty()||request.TargetName.size()>1024||
        request.TargetName.find('\0')!=request.TargetName.npos||request.SourceWorkingDirectory.empty())
        throw winrt::hresult_invalid_argument();
    auto operation=CanonicalNativeCheckpointId(request.OperationId);
    auto sourcePath=CheckpointArtifacts::Canonical(winrt::to_string(request.SourceConfigurationPath));
    auto targetPath=CheckpointArtifacts::Canonical(winrt::to_string(request.TargetConfigurationPath));
    auto storage=CheckpointArtifacts::Canonical(winrt::to_string(request.StorageDirectory));
    auto journalPath=CheckpointArtifacts::Canonical(winrt::to_string(request.JournalPath));
    if(!::_wcsicmp(sourcePath.c_str(),targetPath.c_str())||
        !::_wcsicmp(sourcePath.c_str(),journalPath.c_str())||!::_wcsicmp(targetPath.c_str(),journalPath.c_str()))
        throw winrt::hresult_invalid_argument();
    auto sourceAncestors=CheckpointArtifacts::PinAncestors(sourcePath);
    auto sourceSecurity=RuntimeStorage::RequireProtectedStorage(sourcePath);
    SourceFile sourceConfiguration(sourcePath);
    auto sourceContent=RuntimeStorage::ReadProtectedText(sourcePath,16*1024*1024);
    auto original=DeserializeConfiguration(sourceContent);
    HcsStoppedOwnership owner(original);
    CheckpointCatalogStore catalog(sourcePath);
    if(catalog.ReadOperation().Exists)
        throw winrt::hresult_error(E_PENDING,L"Recover the source checkpoint transaction before cloning.");
    auto destinationAncestors=CheckpointArtifacts::PinAncestors(storage);
    auto destination=RuntimeStorage::RequireProtectedStorage(storage);
    auto metadataAncestors=CheckpointArtifacts::PinAncestors(targetPath);
    auto metadataDirectory=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(targetPath).parent_path());
    auto journalAncestors=CheckpointArtifacts::PinAncestors(journalPath);
    auto journalDirectory=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(journalPath).parent_path());

    Json binding={{"OperationId",operation},{"SourceConfigurationPath",winrt::to_string(sourcePath)},
        {"SourceWorkingDirectory",winrt::to_string(request.SourceWorkingDirectory)},
        {"TargetConfigurationPath",winrt::to_string(targetPath)},{"StorageDirectory",winrt::to_string(storage)},
        {"JournalPath",winrt::to_string(journalPath)},{"TargetName",request.TargetName}};
    StorageResult result;
    auto& journal=result.Journal;
    bool resume=!request.ResumeJournal.empty();
    if(resume)
    {
        journal=request.ResumeJournal;
        if(!journal.is_object()||journal.at("Version")!=1||journal.at("Binding")!=binding||
            journal.at("SourceConfigurationContent")!=sourceContent)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The clone recovery source or destination changed.");
        if(journal.value("Registered",false))throw winrt::hresult_illegal_method_call(L"This clone is already registered.");
    }
    else
    {
        journal={{"Version",1},{"Kind","StoppedIndependentClone"},{"Binding",binding},{"Phase","Preparing"},
            {"SourceConfigurationContent",sourceContent},{"SourceFiles",Json::array()},{"Outputs",Json::array()},
            {"RetainedPartialOutputs",Json::array()},{"Registered",false},{"HostAdmissionRequired",true},
            {"VideoMemorySnapshot",false},{"ExecutionStateCopied",false},{"PreparationComplete",false}};
        persistJournal(journal);
    }
    auto persist=[&](char const* phase){journal["Phase"]=phase;persistJournal(journal);};
    try
    {
        auto reject=[&](char const* resource)
        {
            journal["UnsupportedResource"]=resource;persist("RejectedUnsupportedResource");
            throw winrt::hresult_not_implemented(winrt::to_hstring(resource));
        };
        if(!original.AdditionalHcsSettings.empty())reject("AdditionalHcsSettings may contain DDA or opaque host/state bindings");
        if(!original.SaveStateFile.empty())reject("Saved execution state requires resume before a stopped disk clone");
        if(!original.ComPorts.ComPort1.empty()||!original.ComPorts.ComPort2.empty())reject("Host COM named-pipe bindings require separate clone configuration");
        for(auto const& share:original.Plan9Shares)if(!share.ReadOnly)reject("Writable Plan9 host shares cannot be independently cloned");
        for(auto const& share:original.VirtualSmbShares)if(!share.ReadOnly)reject("Writable VirtualSMB host shares cannot be independently cloned");
        for(auto const& disk:original.ScsiDevices)
            if(disk.Type!=ScsiDeviceType::VirtualDisk&&disk.Type!=ScsiDeviceType::VirtualImage)
                reject("Physical disks and unknown storage resources have no independent VHDX clone model");
        NormalizeScsiTopology(original);

        std::vector<std::unique_ptr<SourceFile>> pins;
        Json sourceFiles=Json::array();std::set<std::string> pinned;
        auto pin=[&](std::wstring const& path)->SourceFile&
        {
            auto file=std::make_unique<SourceFile>(path);auto stamp=DescribeFile(file->File.get());
            auto identity=stamp.at("BackingIdentity").get<std::string>();
            // Multiple logical devices may reference the same source. Each
            // device still receives its own independent writable output.
            if(pinned.emplace(identity).second)sourceFiles.push_back({{"Path",winrt::to_string(path)},{"Stamp",stamp}});
            pins.push_back(std::move(file));return *pins.back();
        };
        Json planned=Json::array();
        for(std::size_t index=0;index<original.ScsiDevices.size();++index)
        {
            auto const& device=original.ScsiDevices[index];
            if(device.Path.empty())
            {
                if(device.Type==ScsiDeviceType::VirtualDisk)reject("An attached virtual disk requires its source file");
                continue; // Empty optical drive.
            }
            auto path=ResolveCheckpointArtifactPath(device.Path,request.SourceWorkingDirectory);
            auto& file=pin(path);
            Json item={{"DeviceIndex",index},{"Source",winrt::to_string(path)},
                {"SourceStamp",DescribeFile(file.File.get())},{"Kind",device.Type==ScsiDeviceType::VirtualDisk?"VirtualDisk":"OpticalImage"}};
            if(device.Type==ScsiDeviceType::VirtualDisk)
            {
                auto info=QueryCheckpointDisk(path);
                if(info.StorageType!=VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
                {
                    journal["UnsupportedResource"]="Independent disk clones currently require VHDX";
                    persist("RejectedUnsupportedResource");
                }
                RequireIndependentCloneDisk(info);
                item["SourceInfo"]=DescribeDisk(info);
                std::set<std::string> chain;winrt::guid expectedParent{};
                for(auto current=path;;)
                {
                    auto information=QueryCheckpointDisk(current);
                    if(!chain.emplace(information.BackingIdentity).second||chain.size()>256||
                        (expectedParent!=winrt::guid{}&&expectedParent!=information.Identifier))throw winrt::hresult_invalid_argument();
                    if(current!=path)pin(current);
                    auto disk=CheckpointConsolidation::Open(current);
                    auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                    if(subtype==2||subtype==3)break;
                    if(subtype!=4)reject("Unsupported VHDX provider subtype");
                    expectedParent=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
                    if(expectedParent==winrt::guid{})throw winrt::hresult_invalid_argument();
                    current=CheckpointConsolidation::Parent(disk.get());
                }
            }
            planned.push_back(std::move(item));
        }
        if(!original.GuestStateFile.empty())
        {
            auto path=ResolveCheckpointArtifactPath(original.GuestStateFile,request.SourceWorkingDirectory);
            auto attributes=::GetFileAttributesW(path.c_str());
            if(attributes!=INVALID_FILE_ATTRIBUTES)
            {
                auto& file=pin(path);planned.push_back({{"Kind","GuestState"},{"Source",winrt::to_string(path)},
                    {"SourceStamp",DescribeFile(file.File.get())}});
            }
            else if(::GetLastError()!=ERROR_FILE_NOT_FOUND&&::GetLastError()!=ERROR_PATH_NOT_FOUND)winrt::throw_last_error();
            else if(original.Tpm)reject("TPM clone requires the existing guest state file");
        }
        else if(original.Tpm)reject("TPM clone requires an explicit guest state file");
        // Preparing is durable before planning opens any source disk. A crash
        // or transient planning failure can therefore leave no prepared payload.
        // Only a complete atomic preparation binds source identities forever;
        // an incomplete preparation has not created or acknowledged any output.
        bool prepared=resume&&journal.value("PreparationComplete",false);
        if(resume&&!prepared&&(!journal.at("Outputs").empty()||!journal.at("RetainedPartialOutputs").empty()))
            throw winrt::hresult_access_denied(L"An unprepared clone journal cannot contain created outputs.");
        if(prepared)
        {
            if(journal.at("SourceFiles")!=sourceFiles||journal.at("PlannedOutputs")!=planned)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A source disk chain or guest state changed after clone interruption.");
            result.Configuration=DeserializeConfiguration(journal.at("TargetConfiguration").dump());
            auto const& identity=result.Configuration.HcsIdentity;
            if(result.Configuration.Name!=request.TargetName||!identity.HasKernelId()||
                (identity.Scoped()&&identity.NamespaceId==original.HcsIdentity.NamespaceId)||
                identity.KernelId==original.HcsIdentity.KernelName(original.Name)||
                !result.Configuration.SaveStateFile.empty())
                throw winrt::hresult_access_denied(L"The recovered clone no longer has an independent HCS identity.");
        }
        else
        {
            result.Configuration=original;auto& target=result.Configuration;
            target.Name=request.TargetName;
            target.HcsIdentity=HcsNamespaceApi::Instance().CreateCloneIdentity();
            target.ChipsetInformation.UUID=HcsNamespaceIdentity::NewKernelId();
            target.ChipsetInformation.SerialNumber=target.HcsIdentity.KernelId;
            auto stateName=std::wstring(winrt::to_hstring(target.HcsIdentity.KernelId).c_str());
            target.GuestStateFile=winrt::to_string((std::filesystem::path(storage)/(stateName+L".vmgs")).wstring());
            target.RuntimeStateFile=winrt::to_string((std::filesystem::path(storage)/(stateName+L".vmrs")).wstring());
            target.SaveStateFile.clear();target.GuestFilesystemAccess={};
            target.MirroredFirewallCreatorId=HcsNamespaceIdentity::NewKernelId();
            for(auto& adapter:target.NetworkAdapters)
            {
                auto id=HcsNamespaceIdentity::NewKernelId();std::string hex;
                for(auto ch:id)if(ch!='-')hex+=ch;
                adapter.MacAddress="02-"+hex.substr(0,2)+"-"+hex.substr(2,2)+"-"+hex.substr(4,2)+"-"+hex.substr(6,2)+"-"+hex.substr(8,2);
                adapter.MacAddressMode="Static";adapter.EndpointId=HcsNamespaceIdentity::NewKernelId();
                adapter.FirewallCreatorId=HcsNamespaceIdentity::NewKernelId();
                if(adapter.HcsOptions.Configured)adapter.HcsOptions.InstanceId=HcsNamespaceIdentity::NewKernelId();
            }
            for(auto& share:target.Plan9Shares)share.Path=winrt::to_string(ResolveCheckpointArtifactPath(share.Path,request.SourceWorkingDirectory));
            for(auto& share:target.VirtualSmbShares)share.Path=winrt::to_string(ResolveCheckpointArtifactPath(share.Path,request.SourceWorkingDirectory));
            journal["SourceFiles"]=sourceFiles;journal["PlannedOutputs"]=planned;
            journal["GpuConfigurationCopied"]=target.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled;
            journal["GpuHostAdmissionRequired"]=target.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled;
            journal["TargetConfiguration"]=Json::parse(SerializeConfiguration(target));
            journal["PreparationComplete"]=true;
            persist("Prepared");
        }
        CheckpointArtifactRegistry registry;
        auto lease=registry.AcquireReferences(sourcePath,ExistingCheckpointConfigurationReferences(original,request.SourceWorkingDirectory),"Creation");
        struct Lease
        {
            CheckpointArtifactRegistry& Registry;std::string Id;
            ~Lease(){try{Registry.ReleaseStoppedReferences(Id);}catch(...){}}
        } sourceLease{registry,lease};
        journal["SourceLease"]=lease;persist("Copying");
        for(std::size_t index=0;index<planned.size();++index)
        {
            auto const& item=planned.at(index);auto kind=item.at("Kind").get<std::string>();
            Json* output=nullptr;
            for(auto& existing:journal["Outputs"])if(existing.at("Index")==index){output=&existing;break;}
            bool complete=output&&output->value("Acknowledged",false);
            if(complete)
            {
                auto completedPath=CheckpointArtifacts::Canonical(output->at("Target").get<std::string>());
                if(!CheckpointArtifacts::Below(completedPath,storage))throw winrt::hresult_access_denied();
                SourceFile completed(completedPath);
                CheckpointArtifacts::PrivateAcl(completed.File.get());
                auto stamp=DescribeFile(completed.File.get());
                if(pinned.count(stamp.at("BackingIdentity").get<std::string>())||
                    stamp!=output->at("TargetStamp")||!IsAcknowledgedCheckpointArtifact(completed.Path))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"An acknowledged clone output changed during recovery.");
            }
            else
            {
                if(output)
                {
                    journal["RetainedPartialOutputs"].push_back(*output);
                    for(auto iterator=journal["Outputs"].begin();iterator!=journal["Outputs"].end();++iterator)
                        if(iterator->at("Index")==index){journal["Outputs"].erase(iterator);break;}
                }
                auto extension=kind=="VirtualDisk"?L".vhdx":kind=="GuestState"?L".vmgs":L".iso";
                auto filename=std::wstring(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId()).c_str())+extension;
                auto target=(std::filesystem::path(storage)/filename).wstring();
                auto source=CheckpointArtifacts::Canonical(item.at("Source").get<std::string>());
                if(kind=="VirtualDisk")RequireCheckpointDiskCopySpace(source,target);
                else RequireCheckpointStateCopySpace(source,target);
                journal["Outputs"].push_back({{"Index",index},{"Target",winrt::to_string(target)},{"Acknowledged",false}});
                output=&journal["Outputs"].back();persist("CreatingOutput");
                auto artifactKind=kind=="VirtualDisk"?CheckpointArtifactKind::VirtualDisk:CheckpointArtifactKind::GuestState;
                auto intent=registry.BeginCreation(sourcePath,operation,storage,target,artifactKind,{{source,artifactKind}},true);
                (*output)["CreationIntent"]=intent;persist("CreatingOutput");
                if(kind=="VirtualDisk")
                {
                    auto created=CheckpointConsolidation::CreateStandalone(source,target,QueryCheckpointDisk(source),true);
                    (*output)["TargetInfo"]=DescribeDisk(created);
                    (*output)["ArtifactId"]=registry.AcknowledgeCreation(intent,created.BackingIdentity);
                }
                else
                {
                    SourceFile* file=nullptr;for(auto& candidate:pins)if(candidate->Path==source){file=candidate.get();break;}
                    if(!file)throw winrt::hresult_error(E_UNEXPECTED);
                    CopyRegularFile(*file,target);
                    (*output)["ArtifactId"]=AcknowledgeNativeCheckpointFile(registry,intent,target);
                }
                SourceFile copied(target);CheckpointArtifacts::PrivateAcl(copied.File.get());
                (*output)["TargetStamp"]=DescribeFile(copied.File.get());
                (*output)["Acknowledged"]=true;persist("OutputAcknowledged");
            }
            auto target=output->at("Target").get<std::string>();
            if(kind=="GuestState")result.Configuration.GuestStateFile=target;
            else result.Configuration.ScsiDevices.at(item.at("DeviceIndex").get<std::size_t>()).Path=target;
            journal["TargetConfiguration"]=Json::parse(SerializeConfiguration(result.Configuration));persist("Copying");
        }
        // New VMRS/VMGS paths may only be absent or files created above. Never
        // accept an existing destination state path as implicit clone input.
        for(auto const& state:{result.Configuration.RuntimeStateFile,result.Configuration.GuestStateFile})
        {
            auto statePath=CheckpointArtifacts::Canonical(state);
            if(!CheckpointArtifacts::Below(statePath,storage))throw winrt::hresult_access_denied();
            for(auto const& sourceState:{original.GuestStateFile,original.RuntimeStateFile,original.SaveStateFile})
                if(!sourceState.empty()&&!::_wcsicmp(statePath.c_str(),
                    ResolveCheckpointArtifactPath(sourceState,request.SourceWorkingDirectory).c_str()))
                    throw winrt::hresult_access_denied(L"A clone cannot reuse a source state path.");
            bool created=false;for(auto const& output:journal["Outputs"])if(output.at("Target")==state)created=true;
            if(!created)
            {
                auto attributes=::GetFileAttributesW(statePath.c_str());auto error=::GetLastError();
                if(attributes!=INVALID_FILE_ATTRIBUTES)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),L"A new clone state path already exists.");
                if(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
        }
        persist("AwaitingAdmission");result.Ready=true;return result;
    }
    catch(winrt::hresult_error const& error)
    {
        auto code=error.code();journal["LastError"]=static_cast<std::int32_t>(code);
        journal["LastErrorMessage"]=winrt::to_string(error.message());
        if(code==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||code==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)||code==HRESULT_FROM_WIN32(ERROR_DISK_QUOTA_EXCEEDED))
        {persist("WaitingForSpace");return result;}
        if(journal.value("Phase",std::string())!="RejectedUnsupportedResource")persist("RetainedFailure");
        throw;
    }
    catch(...)
    {
        persist("RetainedFailure");throw;
    }
}
}
