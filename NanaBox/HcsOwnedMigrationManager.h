// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationRequest.h"
#include "HcsNamespaceApi.h"
#include "HcsLayerStore.h"
#include <functional>

namespace NanaBox::HcsMigration
{
// Internal service contract, never deserialized from management JSON. A target
// agent must authenticate the owner, reserve storage/devices/identity, create a
// migration destination, and retain its socket before it issues a lease.
struct PeerState
{
    std::string TargetId,SessionId,SourceRuntimeId,TargetRuntimeId;
    std::uint32_t NativeSessionId=0;
    bool Authenticated=false,AdmissionVerified=false,DestinationStarted=false;
    bool TransferCompleted=false,DestinationRunning=false,DestinationFenced=false;
    HANDLE Socket=nullptr;
    std::shared_ptr<void> SocketLifetime;
};
class TargetLease
{
public:
    virtual ~TargetLease()=default;
    virtual void Prepare(Action){throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));}
    virtual void SourceStopped(std::string const&,std::string const&){throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));}
    virtual PeerState Inspect(std::string const& sessionId,std::string const& sourceRuntimeId)=0;
};
class NativeApi
{
    HMODULE Module=nullptr;
    using Call=decltype(&::HcsInitializeLiveMigrationOnSource);
    using WaitCall=decltype(&::HcsWaitForComputeSystemExit);
    Call Initialize=nullptr,Start=nullptr,Transfer=nullptr,Finalize=nullptr,Resume=nullptr;
    WaitCall WaitExit=nullptr;
    bool ResourceExport=false;
    NativeApi()
    {
        Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
        Initialize=reinterpret_cast<Call>(::GetProcAddress(Module,"HcsInitializeLiveMigrationOnSource"));
        Start=reinterpret_cast<Call>(::GetProcAddress(Module,"HcsStartLiveMigrationOnSource"));
        Transfer=reinterpret_cast<Call>(::GetProcAddress(Module,"HcsStartLiveMigrationTransfer"));
        Finalize=reinterpret_cast<Call>(::GetProcAddress(Module,"HcsFinalizeLiveMigration"));
        Resume=reinterpret_cast<Call>(::GetProcAddress(Module,"HcsResumeComputeSystem"));
        WaitExit=reinterpret_cast<WaitCall>(::GetProcAddress(Module,"HcsWaitForComputeSystemExit"));
        ResourceExport=::GetProcAddress(Module,"HcsAddResourceToOperation")!=nullptr;
    }
public:
    static NativeApi& Instance(){static auto value=new NativeApi;return *value;}
    bool Supported()const noexcept{return Initialize&&Start&&Transfer&&Finalize&&ResourceExport&&Resume&&WaitExit;}
    Json Capabilities()const{return {{"InitializeExport",Initialize!=nullptr},{"StartExport",Start!=nullptr},{"TransferExport",Transfer!=nullptr},{"FinalizeExport",Finalize!=nullptr},
        {"SocketResourceExport",ResourceExport},{"RecoveryResumeExport",Resume!=nullptr},{"ExitWaitExport",WaitExit!=nullptr},{"HostOperationVerified",false}};}
    HRESULT WaitForExit(HCS_SYSTEM system,DWORD timeout,PWSTR* document)const noexcept
    {return WaitExit?WaitExit(system,timeout,document):HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);}
    HRESULT Submit(Action action,HCS_SYSTEM system,HCS_OPERATION operation,PCWSTR options)const
    {
        if(!Supported())return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        switch(action){case Action::Initialize:return Initialize(system,operation,options);case Action::Start:return Start(system,operation,options);
        case Action::Transfer:return Transfer(system,operation,options);case Action::Finalize:case Action::Recover:return Finalize(system,operation,options);
        case Action::ResumeRecovered:return Resume?Resume(system,operation,options):HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);default:return E_INVALIDARG;}
    }
};
// The runtime owner queue exclusively calls this object after ExpectedInstance
// validation. Its retained HCS handle prevents name-based reopen across stages.
class OwnedMigrationManager
{
    std::string Name,Namespace,Epoch;
    HCS_SYSTEM System=nullptr;
    std::shared_ptr<TargetLease> Peer;
    std::unique_ptr<HcsWorkflows::Operation> Pending;
    std::string PendingRequest;
    bool Restricted=false;
    bool CommittedTarget=false;
    static constexpr wchar_t JournalName[]=L"native-live-migration.json";
    static bool Unfinished(HRESULT status)
    {return status==E_PENDING||status==HRESULT_FROM_WIN32(ERROR_TIMEOUT)||status==static_cast<HRESULT>(0x80370117)||status==static_cast<HRESULT>(0x80370118);}
    Json Read(HcsLayers::Store& store)
    {
        auto path=store.RootPath()/JournalName;auto attributes=::GetFileAttributesW(path.c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES){auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND)return {{"Version",1},{"Revision",0},{"Sessions",Json::array()}};winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        if(!value.is_object()||value.size()!=3||value.at("Version")!=1||!value.at("Sessions").is_array()||value.at("Sessions").size()>256)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        (void)HcsLayers::Unsigned(value.at("Revision"));
        std::set<std::string> epochs;
        for(auto const& entry:value.at("Sessions"))
        {
            if(!entry.is_object()||entry.size()!=11)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            for(auto key:{"SessionId","TargetId","SourceRuntimeId","RequestId"})(void)CanonicalNativeCheckpointId(entry.at(key).get<std::string>());
            for(auto key:{"SourceKernelId","NamespaceId","Phase","PendingAction","NextPhase"})if(!entry.at(key).is_string())throw winrt::hresult_invalid_argument();
            if(HcsLayers::Unsigned(entry.at("HResult"))>UINT32_MAX||!entry.at("NativeSubmitted").is_boolean())throw winrt::hresult_invalid_argument();
            auto key=entry.at("NamespaceId").get<std::string>()+"\n"+entry.at("SourceKernelId").get<std::string>()+"\n"+entry.at("SourceRuntimeId").get<std::string>();
            if(!epochs.emplace(key).second)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
            auto phase=entry.at("Phase").get<std::string>();
            if(phase!="Idle"&&phase!="Intent"&&phase!="Pending"&&phase!="Initialized"&&phase!="Started"&&phase!="Transferred"&&phase!="SourceStopped"&&
                phase!="Uncertain"&&phase!="RecoveryFinalized"&&phase!="Recovered"&&phase!="TargetCommitIntent"&&phase!="TargetCommitUncertain"&&
                phase!="TargetActivating"&&phase!="Completed")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        }
        return value;
    }
    void Publish(HcsLayers::Store& store,Json& journal)
    {
        auto revision=HcsLayers::Unsigned(journal.at("Revision"));if(revision==UINT64_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        journal["Revision"]=revision+1;store.WriteMetadata(store.RootPath()/JournalName,journal);
        if(Read(store)!=journal)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    bool Matches(Json const& item)const{return item.at("SourceRuntimeId")==Epoch&&item.at("SourceKernelId")==Name&&item.at("NamespaceId")==Namespace;}
    Json Query()
    {
        HcsWorkflows::Operation operation;winrt::check_hresult(::HcsGetComputeSystemProperties(System,operation.get(),L"{}"));operation.MarkSubmitted();
        HcsWorkflows::Document document;winrt::check_hresult(operation.Wait(5000,document));auto result=document.Parse();
        if(result.value("SystemType",std::string())!="VirtualMachine"||CanonicalNativeCheckpointId(result.at("RuntimeId").get<std::string>())!=Epoch||
            (result.contains("Id")&&result.at("Id")!=Name))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return result;
    }
    PeerState VerifyPeer(Request const& request)
    {
        if(!Peer)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"No authenticated target agent and migration transport are enrolled. No source migration call was submitted.");
        auto peer=Peer->Inspect(request.SessionId,Epoch);
        if(!peer.Authenticated||!peer.AdmissionVerified||peer.TargetId!=request.TargetId||peer.SessionId!=request.SessionId||peer.SourceRuntimeId!=Epoch||
            peer.TargetRuntimeId.empty()||peer.TargetRuntimeId==Epoch)throw winrt::hresult_access_denied(L"Target admission does not match this source epoch and migration session.");
        (void)CanonicalNativeCheckpointId(peer.TargetRuntimeId);return peer;
    }
    HRESULT ObserveSourceExit()
    {
        // A fresh exit query on the retained exact-epoch system handle is the
        // authority. API acceptance, names and a peer-provided boolean are not.
        HcsWorkflows::Document document;return NativeApi::Instance().WaitForExit(System,0,document.put());
    }
public:
    OwnedMigrationManager(std::string const& name,std::string const& epoch,std::string const& namespaceId,std::shared_ptr<TargetLease> peer={}):Name(name),Namespace(namespaceId),Epoch(CanonicalNativeCheckpointId(epoch)),Peer(std::move(peer))
    {winrt::check_hresult(HcsNamespaceApi::Instance().Open(Namespace,Name,&System));try{(void)Query();}catch(...){::HcsCloseComputeSystem(System);System=nullptr;throw;}}
    ~OwnedMigrationManager()
    {
        // No implicit cancel/resume/terminate on disconnect. Keep the operation,
        // attached socket and system alive if completion remains unobserved.
        if(Pending)
        {
            struct Retained {std::unique_ptr<HcsWorkflows::Operation> Operation;std::shared_ptr<TargetLease> Lease;HCS_SYSTEM System;};
            (void)new Retained{std::move(Pending),std::move(Peer),System};System=nullptr;
        }
        if(System)::HcsCloseComputeSystem(System);
    }
    OwnedMigrationManager(OwnedMigrationManager const&)=delete;
    OwnedMigrationManager& operator=(OwnedMigrationManager const&)=delete;
    bool HasSubmitted()const noexcept{return Restricted;}
    bool HasPendingOperation()const noexcept{return Pending!=nullptr;}
    bool HasTargetLease()const noexcept{return Peer!=nullptr;}
    bool HasCommittedTarget()const noexcept{return CommittedTarget;}
    void InstallTargetLease(std::shared_ptr<TargetLease> peer)
    {
        if(!peer||Peer||Pending||Restricted)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        Peer=std::move(peer);
    }
    Json Execute(Request const& request,bool safeHardware,std::function<std::shared_ptr<TargetLease>()> acquire={})
    {
        if(request.RuntimeId!=Epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        HcsLayers::Store store;auto journal=Read(store);
        for(auto const& item:journal.at("Sessions"))if(Matches(item))Restricted=item.at("Phase")!="Recovered";
        if(Pending)
        {
            HcsWorkflows::Document document;auto status=Pending->Result(document);
            if(SUCCEEDED(status))for(auto const& item:journal.at("Sessions"))if(Matches(item)&&item.at("RequestId")==PendingRequest&&item.at("NextPhase")=="SourceStopped")
                status=ObserveSourceExit();
            if(!Unfinished(status))
            {
                for(auto& item:journal["Sessions"])if(Matches(item)&&item.at("RequestId")==PendingRequest)
                {
                    if(SUCCEEDED(status)&&item.at("NextPhase")=="Recovered")
                    {try{if(Query().value("State",std::string())!="Running")status=HRESULT_FROM_WIN32(ERROR_INVALID_STATE);}catch(...){status=winrt::to_hresult();}}
                    item["Phase"]=SUCCEEDED(status)?item.at("NextPhase"):Json("Uncertain");item["HResult"]=static_cast<std::uint32_t>(status);
                }
                Publish(store,journal);Pending.reset();PendingRequest.clear();
                for(auto const& item:journal.at("Sessions"))if(Matches(item))Restricted=item.at("Phase")!="Recovered";
            }
        }
        // Inspect may observe already-authorized work. It never authorizes a
        // target state change or invokes SourceStopped/Prepare.
        for(auto& item:journal["Sessions"])if(Matches(item))
        {
            if(item.at("Phase")=="TargetActivating"&&Peer)
            {
                Request binding;binding.TargetId=item.at("TargetId").get<std::string>();binding.SessionId=item.at("SessionId").get<std::string>();
                auto state=VerifyPeer(binding);
                if(state.DestinationRunning&&state.TransferCompleted)
                {item["Phase"]="Completed";Publish(store,journal);}
            }
            CommittedTarget=item.at("Phase")=="Completed";
        }
        auto visible=Json::array();for(auto const& item:journal.at("Sessions"))if(Matches(item))visible.push_back(item);
        if(request.Operation==Action::Plan||request.Operation==Action::Inspect)
            return {{"Version",1},{"Success",true},{"Revision",journal.at("Revision")},{"Sessions",visible},{"NativeApis",NativeApi::Instance().Capabilities()},
                {"TargetAgentEnrolled",Peer!=nullptr},{"HardwareEligible",safeHardware},{"RequireConfirmation",true},{"HostOperationVerified",false},
                {"StorageConsistencyVerified",false},{"ForwardMigrationEligible",false},
                {"StorageConsistencyLimitation","No shared-storage consistency or replication final-cut provider is installed. HCS memory transfer and local disk pre-copy do not establish a consistent destination disk."},
                {"SourceSideEffect","Initialize restricts the source to migration operations; successful commit stops the source. Recovery requires destination fencing."}};
        // HCS live transfer moves memory, not a crash-consistent final disk
        // cut. Until an actual storage handoff provider can prove that cut,
        // prevent all forward side effects, including peer acquisition and
        // target activation. No request/admin boolean can waive this gate.
        // Inspection and fenced recovery of the original source remain usable.
        if(request.Operation!=Action::Recover&&request.Operation!=Action::ResumeRecovered)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                L"Native live migration requires a verified shared-storage or replication final-cut provider. Local disk pre-copy and HCS memory transfer do not prove storage consistency; no forward migration action was submitted.");
        if(!safeHardware||!NativeApi::Instance().Supported())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"Native live migration requires supported hardware and all four HCS exports.");
        if(!request.Confirmed||journal.at("Revision")!=request.ExpectedRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(Pending)throw winrt::hresult_error(E_PENDING,L"Poll the retained migration operation; it must not be replayed.");
        Json* entry=nullptr;for(auto& item:journal["Sessions"])if(Matches(item))
        {if(item.at("SessionId")!=request.SessionId)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));entry=&item;}
        if(entry&&entry->at("TargetId")!=request.TargetId)throw winrt::hresult_access_denied();
        if(entry&&entry->at("RequestId")==request.RequestId&&request.Operation!=Action::CommitTarget)return {{"Version",1},{"Success",false},{"Duplicate",true},{"Session",*entry},{"Revision",journal.at("Revision")}};
        auto phase=entry?entry->at("Phase").get<std::string>():"Idle";
        if(phase!=request.ExpectedPhase)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto acquirePeer=[&]
        {
            if(Peer)return;
            // A stale client must never consume a single-use enrollment. A
            // missing lease after durable source mutation requires operator
            // reconciliation, not a new peer identity substituted mid-flight.
            if(Restricted||Pending)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            if(!acquire)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
            InstallTargetLease(acquire());
        };
        // Persisted Intent/Pending after owner loss is never inferred complete.
        // A surviving operation can be polled; a lost operation needs recovery.
        if(request.Operation==Action::CommitTarget)
        {
            if(!entry||(phase!="SourceStopped"&&phase!="TargetCommitIntent"&&phase!="TargetCommitUncertain"&&phase!="TargetActivating"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            winrt::check_hresult(ObserveSourceExit());acquirePeer();(void)VerifyPeer(request);
            (*entry)["RequestId"]=request.RequestId;(*entry)["Phase"]="TargetCommitIntent";(*entry)["PendingAction"]="CommitTarget";(*entry)["NextPhase"]="Completed";
            Publish(store,journal);
            try{Peer->SourceStopped(request.SessionId,Epoch);(*entry)["Phase"]="TargetActivating";Publish(store,journal);}
            catch(...){auto error=winrt::to_hresult();(*entry)["Phase"]="TargetCommitUncertain";(*entry)["HResult"]=static_cast<std::uint32_t>(error);Publish(store,journal);throw;}
            return {{"Version",1},{"Success",true},{"Accepted",true},{"Completed",false},{"Session",*entry},{"Revision",journal.at("Revision")}};
        }
        // Validate local phase before authorizing even a target-side operation.
        if((request.Operation==Action::Initialize&&(entry||Query().value("State",std::string())!="Running"))||
            (request.Operation==Action::Start&&phase!="Initialized")||(request.Operation==Action::Transfer&&phase!="Started")||
            (request.Operation==Action::Finalize&&phase!="Transferred")||
            (request.Operation==Action::ResumeRecovered&&phase!="RecoveryFinalized")||
            (request.Operation==Action::Recover&&phase=="RecoveryFinalized")||
            ((request.Operation==Action::Recover||request.Operation==Action::ResumeRecovered)&&
                (!entry||phase=="SourceStopped"||phase=="Recovered"||phase=="TargetCommitIntent"||phase=="TargetCommitUncertain"||phase=="TargetActivating"||phase=="Completed")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        acquirePeer();
        Peer->Prepare(request.Operation);auto peer=VerifyPeer(request);Json options;std::string next,action;
        switch(request.Operation)
        {
        case Action::Initialize:
            if(entry||Query().value("State",std::string())!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            if(!peer.NativeSessionId||!peer.Socket||peer.Socket==INVALID_HANDLE_VALUE||!peer.SocketLifetime)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"An authenticated migration socket must be retained before restricting the source.");
            options={{"Origin","Source"},{"MemoryTransport","TCP"}};next="Initialized";action="Initialize";break;
        case Action::Start:
            if(phase!="Initialized"||!peer.DestinationStarted||!peer.NativeSessionId||!peer.Socket||peer.Socket==INVALID_HANDLE_VALUE||!peer.SocketLifetime)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
            options={{"NetworkSettings",{{"SessionId",peer.NativeSessionId}}}};next="Started";action="Start";break;
        case Action::Transfer:
            if(phase!="Started"||!peer.DestinationStarted)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            options={{"Origin","Source"}};next="Transferred";action="Transfer";break;
        case Action::Finalize:
            if(phase!="Transferred"||!peer.TransferCompleted||peer.DestinationRunning)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
            options={{"Origin","Source"},{"FinalizedOperation","Stop"}};next="SourceStopped";action="Finalize";break;
        case Action::Recover:
            if(!entry||phase=="SourceStopped"||phase=="Recovered"||!peer.DestinationFenced||peer.DestinationRunning)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            options={{"Origin","Source"},{"FinalizedOperation","Resume"}};next="RecoveryFinalized";action="Recover";break;
        case Action::ResumeRecovered:
            if(phase!="RecoveryFinalized"||!peer.DestinationFenced||peer.DestinationRunning||Query().value("State",std::string())!="Paused")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            options=Json::object();next="Recovered";action="ResumeRecovered";break;
        default:throw winrt::hresult_invalid_argument();
        }
        if(!entry)
        {
            if(journal.at("Sessions").size()>=256)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_LOG_FULL));
            journal["Sessions"].push_back({{"SessionId",request.SessionId},{"TargetId",request.TargetId},{"SourceRuntimeId",Epoch},{"SourceKernelId",Name},{"NamespaceId",Namespace},
                {"RequestId",request.RequestId},{"Phase","Idle"},{"PendingAction",""},{"NextPhase",""},{"NativeSubmitted",false},{"HResult",0}});entry=&journal["Sessions"].back();
        }
        else if(entry->at("TargetId")!=request.TargetId)throw winrt::hresult_access_denied();
        (*entry)["RequestId"]=request.RequestId;(*entry)["PendingAction"]=action;(*entry)["NextPhase"]=next;(*entry)["Phase"]="Intent";(*entry)["NativeSubmitted"]=false;Publish(store,journal);Restricted=true;
        try
        {
            Pending=std::make_unique<HcsWorkflows::Operation>();PendingRequest=request.RequestId;
            if(request.Operation==Action::Start)Pending->KeepResource(HcsResourceTypeSocket,L"hcs:/VirtualMachine/LiveMigrationSocket",peer.Socket,peer.SocketLifetime);
            (*entry)["NativeSubmitted"]=true;(*entry)["Phase"]="Pending";Publish(store,journal);
            auto status=NativeApi::Instance().Submit(request.Operation,System,Pending->get(),winrt::to_hstring(options.dump()).c_str());
            winrt::check_hresult(status);Pending->MarkSubmitted();
            // Submission is acceptance only. Inspection observes native completion.
            return {{"Version",1},{"Success",true},{"Accepted",true},{"Completed",false},{"Session",*entry},{"Revision",journal.at("Revision")}};
        }
        catch(...)
        {
            auto status=winrt::to_hresult();(*entry)["Phase"]="Uncertain";(*entry)["HResult"]=static_cast<std::uint32_t>(status);Publish(store,journal);
            // Retain resources even for ambiguous synchronous failure.
            throw;
        }
    }
};
}
