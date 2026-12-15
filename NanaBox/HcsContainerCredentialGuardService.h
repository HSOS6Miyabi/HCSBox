// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCredentialGuardNative.h"
#include "HcsContainerManagement.h"
#include "HcsHostedCcgSocket.h"
#include "HcsContainerCredentialResume.h"
#include <wincrypt.h>
#pragma comment(lib,"crypt32.lib")

namespace NanaBox::ContainerCCG
{
// All files share the existing HCS layers/container machine-wide lock, ACL and
// pinned-parent discipline. Secret files additionally use machine DPAPI.
class ServiceEffects final:public Effects
{
    HcsLayers::Store& Store;
    NativeApi Api;
    std::string Owner=HcsContainers::CallerSid(),Capture;
    std::optional<Secret> CaptureSpec;
    Json ReadFile(wchar_t const* name,Json fallback)
    {
        auto path=Store.RootPath()/name;
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
        {if(::GetLastError()==ERROR_FILE_NOT_FOUND)return fallback;winrt::throw_last_error();}
        Secret text(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        auto value=Json::parse(text.PrivateValue(),nullptr,false);
        if(value.is_discarded())throw std::runtime_error("Invalid protected CCG metadata");return value;
    }
    static Json Seal(Json const& state)
    {
        Secret text(state.dump());DATA_BLOB input{static_cast<DWORD>(text.PrivateValue().size()),reinterpret_cast<BYTE*>(const_cast<char*>(text.PrivateValue().data()))},output{};
        struct Free{DATA_BLOB& B;~Free(){if(B.pbData){::SecureZeroMemory(B.pbData,B.cbData);::LocalFree(B.pbData);}}} free{output};
        winrt::check_bool(::CryptProtectData(&input,L"NanaBox CCG",nullptr,nullptr,nullptr,CRYPTPROTECT_LOCAL_MACHINE|CRYPTPROTECT_UI_FORBIDDEN,&output));
        return std::vector<std::uint8_t>(output.pbData,output.pbData+output.cbData);
    }
    static PrivateJson Unseal(Json const& bytes)
    {
        auto binary=bytes.get<std::vector<std::uint8_t>>();
        DATA_BLOB input{static_cast<DWORD>(binary.size()),binary.data()},output{};
        struct Free{DATA_BLOB& B;~Free(){if(B.pbData){::SecureZeroMemory(B.pbData,B.cbData);::LocalFree(B.pbData);}}} free{output};
        winrt::check_bool(::CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output));
        PrivateJson value(Json::parse(output.pbData,output.pbData+output.cbData,nullptr,false));
        if(value.Value.is_discarded())throw std::runtime_error("Invalid protected CCG state");return value;
    }
    Json Secrets(){auto value=ReadFile(L"ccg-secrets.json",Json::object());if(!value.is_object()||value.size()>4096)throw std::runtime_error("Invalid protected CCG secrets");return value;}
    static PrivateJson State(Instance const& i)
    {
        PrivateJson result(Json::object());result.Value["Cookie"]=i.Cookie.PrivateValue();result.Value["CredentialSpec"]=i.CredentialSpec.PrivateValue();
        result.Value["RpcEndpoint"]=i.RpcEndpoint;result.Value["Transport"]=Wire(i.Link);return result;
    }
public:
    explicit ServiceEffects(HcsLayers::Store& store):Store(store){}
    Catalog ReadLocked()override
    {
        auto result=ParseCatalog(ReadFile(L"ccg-catalog.json",PublicCatalog(Catalog{})));
        for(auto const& row:result.Records)
        {
            PSID sid=nullptr;
            winrt::check_bool(::ConvertStringSidToSidW(winrt::to_hstring(row.OwnerSid).c_str(),&sid));::LocalFree(sid);
        }
        return result;
    }
    void SaveLocked(Catalog const& value)override
    {
        auto data=PublicCatalog(value);(void)ParseCatalog(data);Store.WriteMetadata(Store.RootPath()/L"ccg-catalog.json",data);
        if(PublicCatalog(ReadLocked())!=data)throw std::runtime_error("CCG durable catalog mismatch");
    }
    std::string AuthenticatedOwnerSid()override{return Owner;}
    std::string NewEpoch()override{return HcsNamespaceIdentity::NewKernelId();}
    Support Capability()const override{return Api.Capability();}
    std::vector<Instance> QueryPrivate()override
    {
        auto result=Api.QueryPrivate();
        if(!Capture.empty())
        {
            auto c=ReadLocked();auto r=std::find_if(c.Records.begin(),c.Records.end(),[&](auto const& x){return x.Id==Capture&&x.OwnerSid==Owner&&x.Pending==PendingAction::Add&&x.Evidence==Submission::ReturnedSuccess;});
            if(r==c.Records.end())throw std::runtime_error("CCG capture ownership mismatch");
            auto i=std::find_if(result.begin(),result.end(),[&](auto const& x){return CaptureSpec&&MatchesSubmittedAdd(x,Capture,r->Link,*CaptureSpec);});
            if(i==result.end())throw std::runtime_error("CCG exact Add readback unavailable");
            auto secrets=Secrets();
            PrivateJson envelope(Json::object());envelope.Value["Id"]=r->Id;envelope.Value["OwnerSid"]=Owner;envelope.Value["Epoch"]=r->Epoch;
            envelope.Value["State"]=State(*i).Release();
            envelope.Value["HvSocket"]=nullptr;
            if(i->HvSocketConfig)envelope.Value["HvSocket"]=HostedCcg::SocketDocument(*i->HvSocketConfig).Release();
            secrets[r->Epoch]={{"Id",r->Id},{"OwnerSid",Owner},{"Sealed",Seal(envelope.Value)}};
            Store.WriteMetadata(Store.RootPath()/L"ccg-secrets.json",secrets);
            if(Secrets()!=secrets)throw std::runtime_error("CCG protected secret publication mismatch");Capture.clear();CaptureSpec.reset();
        }
        return result;
    }
    std::uint32_t ModifyPrivate(Json const& document)override
    {
        std::string id;
        std::optional<Secret> submitted;
        auto const& settings=document.at("Settings");
        if(settings.at("Operation")=="AddInstance")
        {
            auto const& details=settings.at("OperationDetails");
            id=details.at("Id").get<std::string>();
            submitted.emplace(details.at("CredentialSpec").get<std::string>());
        }
        auto result=Api.ModifyPrivate(document);
        if(!(result&0x80000000u)&&submitted)
        {
            Capture=std::move(id);
            CaptureSpec=std::move(submitted);
        }
        return result;
    }
    Json Ledger()
    {
        auto ledger=ReadFile(L"ccg-consumers.json",Json::array());
        if(!ledger.is_array()||ledger.size()>4096)throw std::runtime_error("Invalid CCG consumer ledger");
        std::set<std::string> leases;
        for(auto const& row:ledger)
        {
            if(!row.is_object()||row.size()!=10||!leases.emplace(Identifier(row.at("Lease").get<std::string>())).second)throw std::runtime_error("Invalid CCG consumer ledger");
            for(auto key:{"CcgId","CcgEpoch","ContainerId","ContainerEpoch","KernelId","OwnerSid"})(void)Identifier(row.at(key).get<std::string>());
            for(auto key:{"Lease","CcgEpoch","ContainerId","ContainerEpoch","KernelId"})(void)HcsContainers::Id(row.at(key));
            auto phase=row.at("Phase").get<std::string>();if(phase!="Intent"&&phase!="Bound"&&phase!="Released")throw std::runtime_error("Invalid CCG consumer phase");
            if(!row.at("RuntimeId").is_string()||!row.at("NamespaceId").is_string())throw std::runtime_error("Invalid CCG consumer identity");
            if(row.at("RuntimeId")!="")(void)HcsContainers::Id(row.at("RuntimeId"));
            if(row.at("NamespaceId")!="")(void)HcsContainers::Id(row.at("NamespaceId"));
        }
        return ledger;
    }
    void SaveLedger(Json const& ledger){Store.WriteMetadata(Store.RootPath()/L"ccg-consumers.json",ledger);if(Ledger()!=ledger)throw std::runtime_error("CCG consumer durable mismatch");}
    PrivateJson ProtectedEnvelope(Record const& record)
    {
        if(record.OwnerSid!=Owner)throw std::runtime_error("CCG state not owned");
        auto secrets=Secrets();auto const& entry=secrets.at(record.Epoch);
        if(entry.at("Id")!=record.Id||entry.at("OwnerSid")!=Owner)throw std::runtime_error("CCG protected identity mismatch");
        auto envelope=Unseal(entry.at("Sealed"));
        if((envelope.Value.size()!=4&&envelope.Value.size()!=5)||envelope.Value.at("Id")!=record.Id||envelope.Value.at("OwnerSid")!=Owner||envelope.Value.at("Epoch")!=record.Epoch)
            throw std::runtime_error("CCG sealed identity mismatch");
        if(envelope.Value.size()==5&&!envelope.Value.contains("HvSocket"))throw std::runtime_error("Unknown sealed CCG field");
        return envelope;
    }
    PrivateJson ProtectedState(Record const& record)
    {auto envelope=ProtectedEnvelope(record);return PrivateJson(std::move(envelope.Value.at("State")));}
    HostedCcg::PrivateSocket PrivateSocket(Record const& record)
    {
        if(record.State!=Phase::Active||record.Link!=Transport::HvSocket)throw std::runtime_error("Select an active owned HvSocket credential");
        auto envelope=ProtectedEnvelope(record);
        if(!envelope.Value.contains("HvSocket")||envelope.Value.at("HvSocket").is_null())
            throw std::runtime_error("This credential lacks a sealed provider socket configuration; create a fresh owned credential");
        HostedCcg::PrivateSocket socket(ParseHvSocketService(envelope.Value.at("HvSocket")));HostedCcg::ValidateReturnedSocket(socket.Value);
        auto inventory=Api.QueryPrivate();HostedCcg::WipeInstanceSockets wipe{inventory};
        auto native=std::find_if(inventory.begin(),inventory.end(),[&](auto const& i){return i.Id==record.Id&&i.Link==Transport::HvSocket;});
        if(native==inventory.end()||!native->HvSocketConfig)throw std::runtime_error("The native CCG socket identity is unavailable");
        auto actualState=State(*native);auto actualSocket=HostedCcg::SocketDocument(*native->HvSocketConfig);
        if(actualState.Value!=envelope.Value.at("State")||actualSocket.Value!=envelope.Value.at("HvSocket"))
            throw std::runtime_error("Native CCG state or socket configuration changed");
        return socket;
    }
    bool HasProtectedIdentityLocked(Record const& record)override
    {
        try
        {
            auto state=ProtectedState(record);
            return state.Value.size()==4&&state.Value.at("Cookie").is_string()&&!state.Value.at("Cookie").get_ref<std::string const&>().empty()&&
                state.Value.at("CredentialSpec").is_string()&&state.Value.at("RpcEndpoint").is_string()&&state.Value.at("Transport")==Wire(record.Link);
        }
        catch(...){return false;}
    }
    bool ProtectedIdentityMatchesLocked(Record const& record,Instance const& instance)override
    {
        try{auto stored=ProtectedState(record);auto current=State(instance);return instance.Id==record.Id&&instance.Link==record.Link&&stored.Value==current.Value;}
        catch(...){return false;}
    }
    PrivateJson PrivateState(Record const& record)
    {
        if(record.State!=Phase::Active)throw std::runtime_error("CCG state is not active");
        auto state=ProtectedState(record);
        auto native=Api.QueryPrivate();auto i=std::find_if(native.begin(),native.end(),[&](auto const& x){return x.Id==record.Id;});
        // Matching names alone cannot identify a recreated or foreign instance.
        if(i==native.end()||i->Link!=record.Link)throw std::runtime_error("CCG native identity unknown or changed");
        auto current=State(*i);if(current.Value!=state.Value)throw std::runtime_error("CCG native identity unknown or changed");
        return state;
    }
    void FenceRemovalConsumersLocked(Record const& record)override
    {
        (void)PrivateState(record);
        RequireNoConsumersLocked(record);
    }
    void RequireNoConsumersLocked(Record const& record)override
    {
        ResumeStore(Store).RequireNoCredentialTransfer(record);
        for(auto const& lease:Ledger())if(lease.at("CcgId")==record.Id&&lease.at("Phase")!="Released")
            throw std::runtime_error("CCG has a retained container consumer");
    }
    bool RetireProtectedSecretLocked(Record const& record)override
    {
        if(record.OwnerSid!=Owner||record.State!=Phase::Removed||!record.SecretRetirementPending)throw std::runtime_error("CCG retirement ownership mismatch");
        auto secrets=Secrets();if(!secrets.contains(record.Epoch))return true;
        // Includes DPAPI-protected Id/OwnerSid/Epoch, not just outer metadata.
        (void)ProtectedState(record);secrets.erase(record.Epoch);
        Store.WriteMetadata(Store.RootPath()/L"ccg-secrets.json",secrets);
        if(Secrets()!=secrets)throw std::runtime_error("CCG secret retirement publication mismatch");return true;
    }
};

struct ContainerSelection
{
    std::string Id,Epoch;
    std::uint64_t Revision=0;
};
enum class OwnedContainerAction { Start, Stop, Terminate, Delete };
inline void ControlOwnedContainer(ContainerSelection const& selected,OwnedContainerAction action)
{
    char const* wire=nullptr;
    switch(action)
    {
        case OwnedContainerAction::Start:wire="HcsContainerStart";break;
        case OwnedContainerAction::Stop:wire="HcsContainerStop";break;
        case OwnedContainerAction::Terminate:wire="HcsContainerTerminate";break;
        case OwnedContainerAction::Delete:wire="HcsContainerDelete";break;
    }
    if(!wire)throw std::runtime_error("Invalid owned container action");
    // Reuse the real owner/runtime-fenced lifecycle without accepting arbitrary
    // management JSON or emitting its report to the credential dialog.
    auto result=HcsContainers::Execute({{"Version",1},{"Action",wire},{"Id",selected.Id},
        {"ExpectedEpoch",selected.Epoch},{"ExpectedRevision",selected.Revision},{"Confirmed",true}});
    if(!result.value("Success",false))throw std::runtime_error("Owned container control could not be verified");
}
// Explicit typed service entry. AddInput arrives in-process from the secure
// credential picker; no command-line or generic JSON request contains secrets.
inline Inventory ExecuteOwned(Request const& request,AddInput const* input=nullptr)
{
    HcsLayers::Store store;ServiceEffects effects(store);
    // Manager validates revision/owner/epoch before any native/private query.
    auto result=ExecuteWithEffects(effects,request,input);
    if(request.Operation==Action::Inspect||request.Operation==Action::Reconcile)
    {
        auto notice=HostedCcg::SocketStore(store).Diagnostic(request.Id,request.ExpectedEpoch,effects.AuthenticatedOwnerSid());
        if(!notice.empty()){if(!result.Notice.empty())result.Notice+='\n';result.Notice+=notice;}
        ResumeStore transfers(store);auto owner=effects.AuthenticatedOwnerSid();
        if(request.Operation==Action::Reconcile)
        {
            auto containers=HcsContainers::Catalog::Read(store);auto visible=containers.Visible(owner);auto consumers=effects.Ledger();
            for(auto const& item:visible.at("Containers"))
            {
                auto* pending=transfers.Pending(item.at("Id").get<std::string>(),owner);
                if(pending&&pending->at("CcgId")==request.Id&&pending->at("CcgEpoch")==request.ExpectedEpoch)transfers.RecoverForItem(item,consumers,owner);
            }
        }
        auto pending=transfers.Diagnostic(request.Id,request.ExpectedEpoch,owner);
        if(!pending.empty()){if(!result.Notice.empty())result.Notice+='\n';result.Notice+=pending;}
    }
    return result;
}

inline Json CreateOwnedContainerLocked(HcsLayers::Store& store,ServiceEffects& effects,ContainerSelection const& selected,std::uint64_t ccgRevision,
    std::string const& ccgId,std::string const& ccgEpoch)
{
    auto owner=effects.AuthenticatedOwnerSid();
    auto ccgs=effects.ReadLocked();if(ccgs.Revision!=ccgRevision)throw std::runtime_error("Stale CCG selection");
    auto c=std::find_if(ccgs.Records.begin(),ccgs.Records.end(),[&](auto const& r){return r.Id==ccgId&&r.Epoch==ccgEpoch&&r.OwnerSid==owner&&r.State==Phase::Active;});
    if(c==ccgs.Records.end())throw std::runtime_error("Select an active owned credential");
    auto containers=HcsContainers::Catalog::Read(store);containers.RequireRevision(selected.Revision);
    auto& item=containers.Find(selected.Id,owner,selected.Epoch);
    if(item.at("Phase")!="Registered"&&item.at("Phase")!="Stopped")throw std::runtime_error("Container is not ready for creation");
    auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    auto requiredTransport=config.IsHosted()?Transport::HvSocket:Transport::Lrpc;
    if(c->Link!=requiredTransport)throw std::runtime_error("Hosted containers require HvSocket; process-isolated containers require Local RPC");
    std::optional<HostedCcg::PrivateSocket> socket;
    if(config.IsHosted())socket.emplace(effects.PrivateSocket(*c));
    auto ledger=effects.Ledger();for(auto const& row:ledger)if(row.at("ContainerId")==selected.Id&&row.at("Phase")!="Released")throw std::runtime_error("Container already has a retained credential lease");
    HcsContainers::Native native;
    PrivateJson priorRuntime(native.Observe(item,item.at("RuntimeId")!=""));
    if(!priorRuntime.Value.is_null())throw std::runtime_error("Existing container runtime must exit first");
    HcsContainers::RequireNamespace(config.NamespaceId);
    if(config.IsHosted()&&item.at("Phase")=="Stopped")HostedSystems::DeleteNative(store,config,item,native);
    auto layers=store.Read();HcsContainers::Resources pins(store,layers,config,item,true,true,true);
    PrivateJson nativeDocument(std::move(pins.NativeDocument));
    auto state=effects.PrivateState(*c);
    ContainerOptions::ReleaseAbsentMappings(item);
    HcnNamespaceContainers::MembershipStore(store).RetireExited(item);
    item["KernelId"]=HcsNamespaceIdentity::NewKernelId();item["Epoch"]=HcsNamespaceIdentity::NewKernelId();item["RuntimeId"]="";
    nativeDocument.Value["Owner"]=HcsContainers::NativeOwner(item);
    nativeDocument.Value["Container"]["ContainerCredentialGuard"]=state.Release();
    // Parent socket ACLs remain sealed/private and never enter the child document.
    auto lease=HcsNamespaceIdentity::NewKernelId();
    ledger.push_back({{"Lease",lease},{"CcgId",c->Id},{"CcgEpoch",c->Epoch},{"ContainerId",selected.Id},
        {"ContainerEpoch",item.at("Epoch")},{"KernelId",item.at("KernelId")},{"RuntimeId",""},{"NamespaceId",config.NamespaceId},{"OwnerSid",owner},{"Phase","Intent"}});
    effects.SaveLedger(ledger); // consumer reservation precedes native submission
    auto nonce=containers.Begin(item,"Create");containers.Publish(store);
    HRESULT result=S_OK;
    try
    {
        if(config.Options.Network)HcnNamespaceContainers::MembershipStore(store).BeforeCreate(item,config.Options.Network->NamespaceId);
        HcnNamespaceContainers::MembershipStore(store).BeforeSubmit(item);
        pins.BeforeSubmit(store,config,item);
        pins.DeviceSelection.Verify(item.at("Id").get<std::string>(),owner,config.Describe(),config.Options.Extras);
        auto completed=[&](Json const& identity)
        {
            item["RuntimeId"]=HcsContainers::Id(identity.at("RuntimeId"));
            HcnNamespaceContainers::MembershipStore(store).CompleteCreation(item,identity);
        };
        std::function<void(HostedSystems::ParentLease&)> beforeCreate;
        if(config.IsHosted())beforeCreate=[&](HostedSystems::ParentLease& parent)
        {
            HostedCcg::SocketStore(store).Install(parent,item,*c,socket->Value,HostedSystems::ReadParentCreation(store,parent.Get()));
        };
        PrivateJson observed(config.IsHosted()?HostedSystems::CreateNative(store,config,item,nativeDocument.Value,native,true,std::move(beforeCreate),completed):native.CreateCredentialed(item,nativeDocument.Value,completed));
        item["RuntimeId"]=HcsContainers::Id(observed.Value.at("RuntimeId"));
        if(observed.Value.value("State",std::string())!="Created")throw std::runtime_error("Container creation outcome uncertain");
        ledger.back()["RuntimeId"]=item.at("RuntimeId");ledger.back()["Phase"]="Bound";effects.SaveLedger(ledger);
    }
    catch(...){result=E_FAIL;} // discard any native diagnostics containing secrets
    containers.Complete(item,nonce,result,"Created");containers.Publish(store);
    return {{"Success",SUCCEEDED(result)},{"HResult",static_cast<std::uint32_t>(result)},{"ContainerId",selected.Id},
        {"ContainerEpoch",item.at("Epoch")},{"ContainerRevision",containers.Revision()},{"Lease",lease}};
}

inline Json CreateOwnedContainer(ContainerSelection const& selected,std::uint64_t ccgRevision,
    std::string const& ccgId,std::string const& ccgEpoch)
{
    ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");HcsLayers::Store store;ServiceEffects effects(store);
    auto owner=effects.AuthenticatedOwnerSid();auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(selected.Revision);(void)catalog.Find(selected.Id,owner,selected.Epoch);
    ResumeStore(store).RequireNoPendingCreate(selected.Id,owner);
    return CreateOwnedContainerLocked(store,effects,selected,ccgRevision,ccgId,ccgEpoch);
}

// Explicit reconciliation releases only the selected lease after a successful
// scoped enumeration proves that its exact native kernel object is absent.
inline void ReleaseExitedConsumerLocked(HcsLayers::Store& store,ServiceEffects& effects,std::string const& leaseId,ContainerSelection const& selected)
{
    auto owner=effects.AuthenticatedOwnerSid();auto ledger=effects.Ledger();
    auto lease=std::find_if(ledger.begin(),ledger.end(),[&](auto const& r){return r.at("Lease")==leaseId&&r.at("OwnerSid")==owner;});
    if(lease==ledger.end()||lease->at("Phase")=="Released"||lease->at("ContainerId")!=selected.Id)throw std::runtime_error("Invalid retained CCG consumer selection");
    // An unresolved create may materialize after an apparently empty inventory.
    // Only a durably verified completed creation can use absence as exit proof.
    if(lease->at("Phase")!="Bound"||lease->at("RuntimeId")=="")throw std::runtime_error("Unknown native create outcome retains the CCG consumer");
    auto containers=HcsContainers::Catalog::Read(store);containers.RequireRevision(selected.Revision);
    auto& item=containers.Find(selected.Id,owner,selected.Epoch);
    // The durable intent may predate publication of the new container epoch.
    // Reconstruct only its owned witness, never use an arbitrary native name.
    auto witness=item;witness["Epoch"]=lease->at("ContainerEpoch");witness["KernelId"]=lease->at("KernelId");witness["RuntimeId"]=lease->at("RuntimeId");
    auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    if(config.NamespaceId!=lease->at("NamespaceId").get<std::string>())throw std::runtime_error("CCG consumer namespace changed");
    HcsContainers::Native native;PrivateJson observed(native.Observe(witness,witness.at("RuntimeId")!=""));
    if(!observed.Value.is_null())throw std::runtime_error("CCG consumer native object still exists");
    if(config.IsHosted())
    {
        HostedCcg::SocketStore sockets(store);
        if(!sockets.ReleasedForConsumer(*lease,item))
        {
            auto identity=HostedSystems::ResolveParent(config);
            HostedSystems::ParentLease parent(identity,[&](){return HostedSystems::ResolveParent(config);});
            sockets.ReleaseForChild(parent,item);
            if(!sockets.ReleasedForConsumer(*lease,item))throw std::runtime_error("Hosted CCG service cleanup remains unverified");
        }
    }
    // Successful absence is evidence even when create never returned RuntimeId.
    (*lease)["Phase"]="Released";effects.SaveLedger(ledger);
}
inline void ReleaseExitedConsumer(std::string const& leaseId,ContainerSelection const& selected)
{
    ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");HcsLayers::Store store;ServiceEffects effects(store);
    auto owner=effects.AuthenticatedOwnerSid();auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(selected.Revision);(void)catalog.Find(selected.Id,owner,selected.Epoch);
    ResumeStore transfers(store);transfers.RecoverForItem(catalog.Find(selected.Id,owner,selected.Epoch),effects.Ledger(),owner);transfers.RequireNoPendingCreate(selected.Id,owner);
    ReleaseExitedConsumerLocked(store,effects,leaseId,selected);
}

inline void ReconcileCredentialResumeForContainer(ContainerSelection const& selected)
{
    HcsLayers::Store store;auto owner=HcsContainers::CallerSid();auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(selected.Revision);
    auto& item=catalog.Find(selected.Id,owner,selected.Epoch);ResumeStore transfers(store);
    if(transfers.Pending(selected.Id,owner)){transfers.RecoverForItem(item,ResumeStore::Consumers(store),owner);transfers.GuardStart(item,owner);}
}

inline std::optional<Json> ResumeOwnedContainerCredential(ContainerSelection const& selected)
{
    ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");HcsLayers::Store store;ServiceEffects effects(store);auto owner=effects.AuthenticatedOwnerSid();
    auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(selected.Revision);auto& item=catalog.Find(selected.Id,owner,selected.Epoch);
    if(item.at("Phase")!="Stopped"&&item.at("Phase")!="Registered")throw std::runtime_error("Credential resume requires a settled inactive registration");
    ResumeStore transfers(store);auto consumers=effects.Ledger();transfers.RecoverForItem(item,consumers,owner);
    auto* transfer=transfers.Pending(selected.Id,owner);Json old=nullptr;
    if(transfer)
    {
        if(transfer->at("Stage")=="MayCreate")throw std::runtime_error("Credential resume create is unresolved; no plain fallback or native retry is allowed");
        if(transfer->at("OldEpoch")!=item.at("Epoch"))throw std::runtime_error("Credential resume incarnation changed");
        for(auto const& row:consumers)if(row.at("Lease")==transfer->at("OldLease"))old=row;
        if(old.is_null()||old.at("ContainerId")!=item.at("Id")||old.at("ContainerEpoch")!=item.at("Epoch")||old.at("CcgId")!=transfer->at("CcgId")||old.at("CcgEpoch")!=transfer->at("CcgEpoch"))throw std::runtime_error("Credential resume source lease changed");
    }
    else
    {
        for(auto const& row:consumers)if(row.at("ContainerId")==item.at("Id")&&row.at("Phase")!="Released")
        {
            if(!old.is_null()||row.at("ContainerEpoch")!=item.at("Epoch")||row.at("KernelId")!=item.at("KernelId")||row.at("OwnerSid")!=owner||row.at("Phase")!="Bound"||row.at("RuntimeId")=="")
                throw std::runtime_error("Unknown or foreign credential consumer blocks automatic resume");old=row;
        }
        if(old.is_null())return std::nullopt; // Explicitly detached/history-only is never revived.
    }
    if(old.at("OwnerSid")!=owner||old.at("KernelId")!=item.at("KernelId")||(old.at("Phase")!="Bound"&&old.at("Phase")!="Released"))throw std::runtime_error("Credential resume source is unverified");
    (void)HcsContainers::Id(old.at("RuntimeId"));
    if(item.at("RuntimeId")!=""&&item.at("RuntimeId")!=old.at("RuntimeId"))throw std::runtime_error("Credential resume runtime changed");
    auto ccgs=effects.ReadLocked();auto credential=std::find_if(ccgs.Records.begin(),ccgs.Records.end(),[&](auto const& row)
    {return row.Id==old.at("CcgId").get<std::string>()&&row.Epoch==old.at("CcgEpoch").get<std::string>()&&row.OwnerSid==owner&&row.State==Phase::Active;});
    if(credential==ccgs.Records.end())throw std::runtime_error("The desired owned credential is no longer active");
    {auto state=effects.PrivateState(*credential);if(credential->Link==Transport::HvSocket){auto socket=effects.PrivateSocket(*credential);}}
    if(!transfer)transfer=&transfers.Begin(item,old,owner);
    if(old.at("Phase")=="Bound")ReleaseExitedConsumerLocked(store,effects,old.at("Lease").get<std::string>(),selected);
    if(transfer->at("Stage")=="Prepared")transfers.Stage(*transfer,"OldReleased");
    std::set<std::string> before;for(auto const& row:effects.Ledger())before.emplace(row.at("Lease").get<std::string>());
    try{transfers.Stage(*transfer,"MayCreate");}
    catch(...){try{transfers.Stage(*transfer,"OldReleased");}catch(...){}throw;}
    Json result;
    try{result=CreateOwnedContainerLocked(store,effects,selected,ccgs.Revision,credential->Id,credential->Epoch);}
    catch(...)
    {
        // A child call requires a new durable CCG consumer first. While this
        // lock is still held, no newly allocated consumer proves no submission.
        try
        {
            bool allocated=false;for(auto const& row:effects.Ledger())if(row.at("ContainerId")==item.at("Id")&&!before.count(row.at("Lease").get<std::string>()))allocated=true;
            if(!allocated)transfers.Stage(*transfer,"OldReleased");
        }
        catch(...){}throw;
    }
    if(!result.value("Success",false))return result;
    auto current=HcsContainers::Catalog::Read(store);auto& created=current.Find(selected.Id,owner,result.at("ContainerEpoch").get<std::string>());
    if(!transfers.RecoverForItem(created,effects.Ledger(),owner))throw std::runtime_error("New credential resume lacks its bound consumer receipt");
    return result;
}

struct OwnedContainerRow {ContainerSelection Selection;std::string Phase;bool Hosted=false;};
inline void ReconcileObservedConsumer(std::string const& leaseId,ContainerSelection const& selected)
{
    HcsLayers::Store store;ServiceEffects effects(store);auto owner=effects.AuthenticatedOwnerSid();auto ledger=effects.Ledger();
    auto lease=std::find_if(ledger.begin(),ledger.end(),[&](auto const& r){return r.at("Lease")==leaseId&&r.at("OwnerSid")==owner;});
    if(lease==ledger.end()||lease->at("Phase")!="Intent"||lease->at("ContainerId")!=selected.Id)throw std::runtime_error("Select a retained unknown consumer");
    auto ccgs=effects.ReadLocked();auto credential=std::find_if(ccgs.Records.begin(),ccgs.Records.end(),[&](auto const& r){return r.Id==lease->at("CcgId").get<std::string>()&&r.Epoch==lease->at("CcgEpoch").get<std::string>()&&r.OwnerSid==owner;});
    if(credential==ccgs.Records.end())throw std::runtime_error("Credential ownership changed");(void)effects.PrivateState(*credential);
    auto containers=HcsContainers::Catalog::Read(store);containers.RequireRevision(selected.Revision);auto& item=containers.Find(selected.Id,owner,selected.Epoch);
    auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    if(config.NamespaceId!=lease->at("NamespaceId").get<std::string>())throw std::runtime_error("Consumer namespace changed");
    auto witness=item;witness["Epoch"]=lease->at("ContainerEpoch");witness["KernelId"]=lease->at("KernelId");witness["RuntimeId"]="";
    HcsContainers::Native api;PrivateJson observed(api.Observe(witness,false));
    if(observed.Value.is_null())throw std::runtime_error("An absent inventory cannot settle an unknown create");
    auto phase=observed.Value.value("State",std::string());if(phase!="Created"&&phase!="Running"&&phase!="Stopped")throw std::runtime_error("Consumer native state is unsettled");
    auto runtime=HcsContainers::Id(observed.Value.at("RuntimeId"));
    item["Epoch"]=witness.at("Epoch");item["KernelId"]=witness.at("KernelId");item["RuntimeId"]=runtime;
    auto nonce=containers.Begin(item,"Recover");containers.Publish(store);
    (*lease)["RuntimeId"]=runtime;(*lease)["Phase"]="Bound";effects.SaveLedger(ledger);
    containers.Complete(item,nonce,S_OK,phase);containers.Publish(store);
}
struct ConsumerRow {std::string Lease,ContainerId,CcgId,Phase;};
struct Snapshot {Inventory Credentials;std::vector<OwnedContainerRow> Containers;std::vector<ConsumerRow> Consumers;};
inline Snapshot ReadOwnedSnapshot()
{
    HcsLayers::Store store;ServiceEffects effects(store);auto owner=effects.AuthenticatedOwnerSid();
    Snapshot result;
    try{result.Credentials=Manager(effects).Execute(Request{});}
    catch(...){result.Credentials=List(effects.ReadLocked(),owner,effects.Capability(),{},false);}
    auto containers=HcsContainers::Catalog::Read(store);
    auto visible=containers.Visible(owner);
    for(auto const& item:visible.at("Containers"))
        result.Containers.push_back({{item.at("Id").get<std::string>(),item.at("Epoch").get<std::string>(),containers.Revision()},item.at("Phase").get<std::string>(),HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration")).IsHosted()});
    for(auto const& lease:effects.Ledger())if(lease.at("OwnerSid")==owner&&lease.at("Phase")!="Released")
        result.Consumers.push_back({lease.at("Lease").get<std::string>(),lease.at("ContainerId").get<std::string>(),lease.at("CcgId").get<std::string>(),lease.at("Phase").get<std::string>()});
    return result;
}
}
