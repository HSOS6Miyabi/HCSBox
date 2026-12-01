// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationRequest.h"
#include "CheckpointArtifactFile.h"
#include <virtdisk.h>
#include <functional>
#include <memory>
#include <mutex>
#include <cstdint>
#include <string>
#include <vector>
#pragma comment(lib, "virtdisk.lib")

namespace NanaBox::HcsMigration::StorageMirror
{
// Broker-only primitive. No request parser, HCS admission or VM-wide consistency
// assertion is supplied here. All paths originate in protected owner metadata.
struct Binding
{
    std::string SessionId, SourceRuntimeId, OperationId, SourceFileIdentity;
    std::wstring SourcePath, TargetRoot;
};
enum class Action { Admit, Start, Cancel, Break };
struct Request
{
    Action Operation=Action::Admit;
    std::string SessionId, SourceRuntimeId, OperationId, ExpectedPhase;
    std::uint64_t ExpectedRevision=0;
    bool Confirmed=false;
};
struct Progress
{
    DWORD Error=ERROR_IO_PENDING;
    std::uint64_t Current=0, Completion=0;
};
// A fake backend can implement this interface without opening files or disks.
// An operation owns its asynchronous native state at a stable address.
class Operation
{
public:
    virtual ~Operation()=default;
    virtual std::string SourceIdentity()=0;
    virtual Json Evidence()=0;
    virtual DWORD Start()=0;
    virtual Progress Poll()=0;
    virtual DWORD Cancel()=0;
    virtual DWORD Break()=0;
};
class Backend
{
public:
    virtual ~Backend()=default;
    virtual std::unique_ptr<Operation> Admit(Binding const&)=0;
};

class WindowsOperation final:public Operation
{
    std::vector<winrt::handle> Pins;
    winrt::handle Source, Disk, Event;
    std::unique_ptr<OVERLAPPED> Async=std::make_unique<OVERLAPPED>();
    std::filesystem::path Target;
    std::string Identity;
    GUID DiskIdentifier{};
    std::uint64_t Capacity=0;
    bool Submitted=false, Settled=false;
public:
    explicit WindowsOperation(Binding const& binding)
    {
        auto source=CheckpointArtifacts::Canonical(winrt::to_string(binding.SourcePath));
        auto root=CheckpointArtifacts::Canonical(winrt::to_string(binding.TargetRoot));
        Pins=CheckpointArtifacts::PinAncestors(source);
        Source.attach(::CreateFileW(source.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(Source.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(Source.get());
        Identity=CheckpointArtifacts::Inspect(Source.get()).Identity;
        if(Identity!=binding.SourceFileIdentity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN,VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN};
        OPEN_VIRTUAL_DISK_PARAMETERS open{};open.Version=OPEN_VIRTUAL_DISK_VERSION_2;
        open.Version2.GetInfoOnly=FALSE;open.Version2.ReadOnly=FALSE;
        HANDLE raw=nullptr;
        winrt::check_win32(::OpenVirtualDisk(&type,source.c_str(),VIRTUAL_DISK_ACCESS_NONE,
            OPEN_VIRTUAL_DISK_FLAG_NONE,&open,&raw));Disk.attach(raw);
        GET_VIRTUAL_DISK_INFO info{};ULONG size=sizeof(info);info.Version=GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE;
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(),&size,&info,nullptr));
        if(info.VirtualStorageType.DeviceId!=VIRTUAL_STORAGE_TYPE_DEVICE_VHD&&info.VirtualStorageType.DeviceId!=VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        info={};size=sizeof(info);info.Version=GET_VIRTUAL_DISK_INFO_IDENTIFIER;
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(),&size,&info,nullptr));DiskIdentifier=info.Identifier;
        info={};size=sizeof(info);info.Version=GET_VIRTUAL_DISK_INFO_SIZE;
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(),&size,&info,nullptr));Capacity=info.Size.VirtualSize;
        auto rootAncestors=CheckpointArtifacts::PinAncestors(root);
        for(auto& pin:rootAncestors)Pins.push_back(std::move(pin));
        auto rootPin=RuntimeStorage::RequireProtectedStorage(root);
        FILE_STANDARD_INFO directory{};
        winrt::check_bool(::GetFileInformationByHandleEx(rootPin.get(),FileStandardInfo,&directory,sizeof(directory)));
        if(!directory.Directory)throw winrt::hresult_invalid_argument();
        Pins.push_back(std::move(rootPin));
        // CREATE_NEW semantics for the entire namespace. Never adopt, overwrite
        // or remove a previous operation's directory or partial mirror.
        auto owned=std::filesystem::path(root)/winrt::to_hstring(binding.OperationId).c_str();
        CheckpointArtifacts::CreationSecurity security;
        winrt::check_bool(::CreateDirectoryW(owned.c_str(),&security.Attributes));
        Pins.push_back(RuntimeStorage::RequireProtectedStorage(owned));
        // type was UNKNOWN on input. Use the queried format, not the suffix of
        // an untrusted source filename, for the newly created mirror filename.
        info={};size=sizeof(info);info.Version=GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE;
        winrt::check_win32(::GetVirtualDiskInformation(Disk.get(),&size,&info,nullptr));
        auto suffix=info.VirtualStorageType.DeviceId==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L"mirror.vhd":L"mirror.vhdx";
        Target=owned/suffix;
        ULARGE_INTEGER available{};
        winrt::check_bool(::GetDiskFreeSpaceExW(owned.c_str(),&available,nullptr,nullptr));
        // A preflight, never a reservation or guarantee. Native disk-full after
        // this point leaves the journal and partial target for reconciliation.
        if(!Capacity||available.QuadPart<Capacity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DISK_FULL));
        Event.attach(::CreateEventW(nullptr,TRUE,FALSE,nullptr));winrt::check_pointer(Event.get());
        Async->hEvent=Event.get();
        if(SourceIdentity()!=binding.SourceFileIdentity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    ~WindowsOperation()override
    {
        // Session normally retains the whole operation if unsettled. This
        // defensive fallback also prevents direct use from invalidating an
        // OVERLAPPED still owned by the driver; never cancel on destruction.
        if(Submitted&&!Settled)
        {
            struct Retained
            {
                std::vector<winrt::handle> Pins;
                winrt::handle Source,Disk,Event;
                std::unique_ptr<OVERLAPPED> Async;
            };
            (void)new Retained{std::move(Pins),std::move(Source),std::move(Disk),std::move(Event),std::move(Async)};
        }
    }
    std::string SourceIdentity()override{return CheckpointArtifacts::Inspect(Source.get()).Identity;}
    Json Evidence()override
    {
        return {{"SourceFileIdentity",SourceIdentity()},{"SourceDiskIdentifier",winrt::to_string(::FromGuid(DiskIdentifier))},
            {"TargetPath",winrt::to_string(Target.wstring())},{"VirtualSize",Capacity},
            {"IdentityScope","LocalSourceFileOnly"},{"VmStorageConsistencyVerified",false}};
    }
    DWORD Start()override
    {
        if(Submitted)return ERROR_INVALID_STATE;
        MIRROR_VIRTUAL_DISK_PARAMETERS parameters{};parameters.Version=MIRROR_VIRTUAL_DISK_VERSION_1;
        parameters.Version1.MirrorVirtualDiskPath=Target.c_str();
        // Deliberately no EXISTING_FILE, IS_LIVE_MIGRATION or SKIP_ACTIVATION.
        auto error=::MirrorVirtualDisk(Disk.get(),MIRROR_VIRTUAL_DISK_FLAG_NONE,&parameters,Async.get());
        Submitted=error==ERROR_SUCCESS||error==ERROR_IO_PENDING;return error;
    }
    Progress Poll()override
    {
        VIRTUAL_DISK_PROGRESS progress{};
        auto error=::GetVirtualDiskOperationProgress(Disk.get(),Async.get(),&progress);
        if(error!=ERROR_SUCCESS)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        if(progress.OperationStatus!=ERROR_IO_PENDING)Settled=true;
        return {progress.OperationStatus,progress.CurrentValue,progress.CompletionValue};
    }
    DWORD Cancel()override
    {if(::CancelIoEx(Disk.get(),Async.get()))return ERROR_SUCCESS;return ::GetLastError();}
    DWORD Break()override{return ::BreakMirrorVirtualDisk(Disk.get());}
};
class WindowsBackend final:public Backend
{
public:
    std::unique_ptr<Operation> Admit(Binding const& binding)override
    {return std::make_unique<WindowsOperation>(binding);}
};

// Explicit observation of process-owned orphans. This is not restart recovery:
// no request can resume or switch an orphan and no durable result is fabricated.
class RetainedOperations
{
    struct Entry{Binding Owner;std::shared_ptr<Backend> Api;std::unique_ptr<Operation> Native;};
    std::mutex Gate;
    std::vector<Entry> Entries;
public:
    static RetainedOperations& Instance(){static auto value=new RetainedOperations;return *value;}
    void Retain(Binding owner,std::shared_ptr<Backend> api,std::unique_ptr<Operation> native)
    {std::lock_guard<std::mutex> lock(Gate);Entries.push_back({std::move(owner),std::move(api),std::move(native)});}
    Json Inspect(std::function<void(Binding const&)> const& verifyOwner)
    {
        if(!verifyOwner)throw winrt::hresult_invalid_argument();
        std::lock_guard<std::mutex> lock(Gate);auto results=Json::array();
        for(auto entry=Entries.begin();entry!=Entries.end();)
        {
            verifyOwner(entry->Owner);
            Json result={{"OperationId",entry->Owner.OperationId},{"SourceRuntimeId",entry->Owner.SourceRuntimeId},
                {"SessionId",entry->Owner.SessionId},{"VmStorageConsistencyVerified",false},{"DurableOutcomeProven",false}};
            bool terminal=false;
            try
            {
                auto progress=entry->Native->Poll();terminal=progress.Error!=ERROR_IO_PENDING;
                result["NativeStatus"]=progress.Error;result["Current"]=progress.Current;result["Completion"]=progress.Completion;
                result["ResourcesReleased"]=terminal;
            }
            catch(...){result["ObservationHResult"]=static_cast<std::uint32_t>(winrt::to_hresult());result["ResourcesReleased"]=false;}
            results.push_back(std::move(result));
            if(terminal)entry=Entries.erase(entry);else ++entry;
        }
        return results;
    }
};

class Session
{
    Binding Owner;
    std::shared_ptr<Backend> Api;
    std::unique_ptr<Operation> Native;
    std::function<void(Binding const&)> VerifyOwner;
    std::function<void(Json const&)> Persist;
    std::mutex Gate;
    std::string Phase="New", Outcome;
    std::uint64_t Revision=0;
    bool InFlight=false, JournalUncertain=false;
    Progress Last{};
    Json NativeEvidence=nullptr;
    Json Description()const
    {
        return {{"Version",1},{"SessionId",Owner.SessionId},{"SourceRuntimeId",Owner.SourceRuntimeId},
            {"OperationId",Owner.OperationId},{"SourceFileIdentity",Owner.SourceFileIdentity},
            {"SourcePath",winrt::to_string(Owner.SourcePath)},{"TargetRoot",winrt::to_string(Owner.TargetRoot)},
            {"Revision",Revision},{"Phase",Phase},{"Outcome",Outcome},{"NativeInFlight",InFlight},
            {"JournalUncertain",JournalUncertain},{"NativeStatus",Last.Error},{"Current",Last.Current},{"Completion",Last.Completion},
            {"DiskEvidence",NativeEvidence},
            {"VmStorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
    }
    void Save(std::string phase)
    {
        if(Revision==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        Phase=std::move(phase);++Revision;
        try{Persist(Description());}catch(...){JournalUncertain=true;throw;}
    }
    void RecheckSource()
    {
        if(!Native||Native->SourceIdentity()!=Owner.SourceFileIdentity)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    void Observe()
    {
        if(!InFlight)return;
        Last=Native->Poll();
        if(Last.Error!=ERROR_IO_PENDING)
        {
            InFlight=false;
            if(Outcome=="Cancel"&&Last.Error==ERROR_OPERATION_ABORTED)Save("Cancelled");
            // CancelIoEx may lose a race to normal completion. Native success
            // proves settlement, not which backing disk is now active.
            else if(Outcome=="Cancel"&&Last.Error==ERROR_SUCCESS)Save("UncertainOutcome");
            else if(Outcome=="Break"&&Last.Error==ERROR_SUCCESS)Save("Broken");
            else Save("Failed");
        }
        else if(Outcome.empty())
        {
            if(Last.Current>Last.Completion)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            if(Last.Completion&&Last.Current==Last.Completion&&Phase!="Synchronized")Save("Synchronized");
            else if(Last.Current<Last.Completion&&Phase=="Synchronized")Save("Mirroring");
        }
    }
public:
    // persist must flush a NEW protected journal before returning; no restore
    // constructor exists. Process loss requires explicit external reconciliation.
    // verifyOwner checks retained broker ownership/epoch, never a request bool.
    Session(Binding binding,std::shared_ptr<Backend> backend,
        std::function<void(Binding const&)> verifyOwner,std::function<void(Json const&)> persist):
        Owner(std::move(binding)),Api(std::move(backend)),VerifyOwner(std::move(verifyOwner)),Persist(std::move(persist))
    {
        if(!Api||!VerifyOwner||!Persist||Owner.SourceFileIdentity.empty()||Owner.SourcePath.empty()||Owner.TargetRoot.empty())
            throw winrt::hresult_invalid_argument();
        Owner.SessionId=CanonicalNativeCheckpointId(Owner.SessionId);
        Owner.SourceRuntimeId=CanonicalNativeCheckpointId(Owner.SourceRuntimeId);
        Owner.OperationId=CanonicalNativeCheckpointId(Owner.OperationId);
    }
    ~Session()
    {
        if(InFlight)
        {
            // Keeping the operation and backend alive also keeps the source
            // pins, event, disk handle and OVERLAPPED alive. No implicit switch,
            // cancellation, deletion or claim that restart can resume polling.
            RetainedOperations::Instance().Retain(std::move(Owner),std::move(Api),std::move(Native));
        }
    }
    Session(Session const&)=delete;
    Session& operator=(Session const&)=delete;
    static Json InspectRetained(std::function<void(Binding const&)> const& verifyOwner)
    {return RetainedOperations::Instance().Inspect(verifyOwner);}
    Json Inspect()
    {
        std::lock_guard<std::mutex> lock(Gate);VerifyOwner(Owner);
        // Journal failure never grants further mutations; read-only native
        // observation remains possible but cannot repair durable evidence.
        if(!JournalUncertain)Observe();
        auto value=Description();
        if(JournalUncertain&&InFlight)
        {
            auto progress=Native->Poll();
            value["NativeObservation"]={{"NativeStatus",progress.Error},{"Current",progress.Current},{"Completion",progress.Completion},
                {"DurableOutcomeProven",false}};
            if(progress.Error!=ERROR_IO_PENDING){InFlight=false;value["NativeInFlight"]=false;}
        }
        if(Native)value["DiskEvidence"]=Native->Evidence();return value;
    }
    Json Execute(Request const& request)
    {
        std::lock_guard<std::mutex> lock(Gate);VerifyOwner(Owner);
        if(JournalUncertain)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        if(!request.Confirmed||request.SessionId!=Owner.SessionId||request.SourceRuntimeId!=Owner.SourceRuntimeId||
            request.OperationId!=Owner.OperationId)throw winrt::hresult_access_denied();
        if(request.ExpectedRevision!=Revision||request.ExpectedPhase!=Phase)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(request.Operation==Action::Admit)
        {
            if(Phase!="New")throw winrt::hresult_illegal_method_call();
            Save("AdmissionIntent");
            try{Native=Api->Admit(Owner);RecheckSource();NativeEvidence=Native->Evidence();Save("Admitted");}
            catch(...){if(!JournalUncertain)Save("AdmissionFailed");throw;}
        }
        else
        {
            RecheckSource();
            if(request.Operation==Action::Start)
            {
                if(Phase!="Admitted")throw winrt::hresult_illegal_method_call();
                Save("StartIntent");
                // Mark conservative ownership before calling an injectable API
                // so an exception cannot destroy potentially submitted state.
                InFlight=true;
                DWORD error;
                try{error=Native->Start();}catch(...){Save("Uncertain");throw;}
                Last.Error=error;
                if(error==ERROR_SUCCESS||error==ERROR_IO_PENDING)Save("Mirroring");
                else{InFlight=false;Save("StartFailed");winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
            }
            else
            {
                if(!InFlight||!Outcome.empty()||(Phase!="Mirroring"&&Phase!="Synchronized"))throw winrt::hresult_illegal_method_call();
                if(request.Operation!=Action::Cancel&&request.Operation!=Action::Break)throw winrt::hresult_invalid_argument();
                if(request.Operation==Action::Break)
                {
                    // Fresh native progress after revision validation; an old
                    // synchronized journal entry never authorizes a switch.
                    Last=Native->Poll();
                    if(Last.Error!=ERROR_IO_PENDING||!Last.Completion||Last.Current!=Last.Completion)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
                    Outcome="Break";
                }
                else Outcome="Cancel";
                Save(Outcome=="Break"?"BreakIntent":"CancelIntent");
                DWORD error;
                try{error=Outcome=="Break"?Native->Break():Native->Cancel();}
                catch(...){Save("Uncertain");throw;}
                Last.Error=error;
                // ERROR_NOT_FOUND from Cancel is not cancellation completion.
                // Every accepted outcome requires subsequent native progress.
                if(error!=ERROR_SUCCESS){Save("Uncertain");winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
                Save(Outcome=="Break"?"Breaking":"Cancelling");
            }
        }
        return Description();
    }
};
} // namespace NanaBox::HcsMigration::StorageMirror
