// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Mile.Json.h>
#include "HcsHostedContainerWorkflow.h"
#include <algorithm>
#include <functional>
#include <iostream>
#include <vector>
#include <string>

using namespace NanaBox::HostedSystems;
using Json = nlohmann::json;
namespace {
unsigned Checks=0, Failures=0;
void Check(bool ok,char const* name){++Checks;if(!ok){++Failures;std::cerr<<"FAIL: "<<name<<"\n";}}
template<class F> bool Throws(F&& f){try{f();return false;}catch(...){return true;}}
constexpr char const* ParentId="0a020000-0000-0000-0000-000000000001";
constexpr char const* NamespaceId="0a020000-0000-0000-0000-000000000002";
constexpr char const* KernelId="0a020000-0000-0000-0000-000000000003";
constexpr char const* ChildId="0a020000-0000-0000-0000-000000000004";
constexpr char const* ChildEpoch="0a020000-0000-0000-0000-000000000005";
constexpr char const* SandboxId="0a020000-0000-0000-0000-000000000006";
constexpr char const* LayerId="0a020000-0000-0000-0000-000000000007";
constexpr char const* ReceiptId="0a020000-0000-0000-0000-000000000008";
constexpr char const* RuntimeId="0a020000-0000-0000-0000-000000000009";
constexpr char const* NativeLayer="0a020000-0000-0000-0000-000000000010";
Json Instance(){return {{"RuntimeId",RuntimeId},{"ProcessId",1234},{"ProcessCreationTime",5678ull},{"Generation",9ull}};}
ParentIdentity Parent(std::string const& ns=NamespaceId){return {ParentId,"S-1-5-21-1001",ns,KernelId,"NanaBox-Test-VM",Instance()};}
Json Options(){return NanaBox::ContainerOptions::Describe(NanaBox::ContainerOptions::Options{});}
Json HostedConfiguration(){return {{"Version",2},{"Scope",{{"Kind","Scoped"},{"NamespaceId",NamespaceId}}},{"Execution","Hosted"},
    {"Storage",{{"Kind","WcowSandbox"},{"LayerIds",Json::array({LayerId})},{"SandboxId",SandboxId},
      {"Parent",{{"ManagedId",ParentId},{"ExpectedInstance",Instance()}}}}},
    {"MemoryMB",256},{"Options",Options()}};}
void ParentIdentityChecks(){
    auto p=Parent();auto same=p;same.Validate();Check(p.Same(same),"exact parent identity accepted");
    auto changed=same;changed.ManagedId="0a020000-0000-0000-0000-000000000011";Check(!p.Same(changed),"managed ID mismatch refused");
    changed=same;changed.OwnerSid="S-1-5-21-1002";Check(!p.Same(changed),"owner SID mismatch refused");
    changed=same;changed.NamespaceId="0a020000-0000-0000-0000-000000000012";Check(!p.Same(changed),"namespace mismatch refused");
    changed=same;changed.KernelId="0a020000-0000-0000-0000-000000000013";Check(!p.Same(changed),"kernel ID mismatch refused");
    changed=same;changed.NativeOwner="other-owner";Check(!p.Same(changed),"native owner mismatch refused");
    changed=same;changed.Instance["ProcessId"]=1235;Check(!p.Same(changed),"worker PID mismatch refused");
    changed=same;changed.Instance["ProcessCreationTime"]=5679ull;Check(!p.Same(changed),"worker creation time mismatch refused");
    changed=same;changed.Instance["Generation"]=10ull;Check(!p.Same(changed),"runtime generation mismatch refused");
    auto described=p.Describe();Check(ParentIdentity::ReadProtected(described).Same(p),"protected parent round trip");
    described["UiOwner"]="forged";Check(Throws([&]{(void)ParentIdentity::ReadProtected(described);}),"protected parent rejects extra UI fields");
}
void ParentPropertiesChecks(){
    auto p=Parent();Json ok={{"SystemType","VirtualMachine"},{"Owner",p.NativeOwner},{"State","Running"},
        {"RuntimeId",RuntimeId},{"Id",KernelId}};
    VerifyParentProperties(p,ok);Check(true,"exact live VM properties accepted");
    for(auto const& change:std::vector<std::pair<std::string,Json>>{
        {"SystemType","Container"},{"Owner","foreign-owner"},{"State","Stopped"},
        {"RuntimeId","0a020000-0000-0000-0000-000000000014"},{"Id","0a020000-0000-0000-0000-000000000015"}}){
        auto value=ok;value[change.first]=change.second;Check(Throws([&]{VerifyParentProperties(p,value);}),"parent property mismatch refused");
    }
}
void ConfigurationAndDocumentChecks(){
    auto p=Parent();auto parsed=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(HostedConfiguration());
    Check(parsed.IsHosted()&&parsed.Hosting.has_value()&&parsed.SandboxId==SandboxId,"typed Hosted storage union parsed");
    auto roundTrip=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(parsed.Describe());
    Check(roundTrip.IsHosted()&&roundTrip.Hosting->Instance==Instance(),"typed Hosted storage round trip preserves expected instance");
    auto mixed=HostedConfiguration();mixed["WritableLayerId"]=LayerId;
    Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(mixed);}),"Hosted config rejects mixed legacy fields");
    auto legacy=Json{{"NamespaceId",NamespaceId},{"LayerIds",Json::array({LayerId})},{"WritableLayerId",SandboxId},{"MemoryMB",256}};
    auto legacyParsed=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(legacy);
    Check(!legacyParsed.IsHosted()&&legacyParsed.NamespaceId==NamespaceId,"legacy config remains process isolated and scoped");
    auto legacyMissing=legacy;legacyMissing.erase("NamespaceId");Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(legacyMissing);}),"legacy config without namespace has no implicit global fallback");
    MountedStorage mounted{p,ChildId,ChildEpoch,SandboxId,"",ReceiptId,{{LayerId,NativeLayer,"C:\\mount\\layer"}}};
    mounted.GuestRoot="C:\\mount\\root";
    Json prepared={{"Container",{{"Processor",{{"Count",2}}},{"Storage",{{"Old","discard"}}},
        {"GuestConnection",{{"HvSocket",true}}},{"CredentialSpec",{{"Path","protected-ccg"}}}}}};
    auto document=Document(prepared,parsed,p,mounted,ChildId,ChildEpoch);
    Check(document.contains("HostingSystemId")&&document.at("HostingSystemId")==KernelId,"HCS top-level parent kernel ID is exact");
    Check(document.contains("HostedSystem")&&!document.contains("Container"),"document selects HostedSystem top-level union");
    auto const& child=document.at("HostedSystem").at("Container");
    Check(child.at("Storage").at("Path")=="C:\\mount\\root","guest root comes from mount receipt");
    Check(child.at("Storage").at("Layers").at(0).at("Id")==NativeLayer,"native layer ID is mapped independently");
    Check(child.at("GuestConnection").at("HvSocket")==true&&child.at("CredentialSpec").at("Path")=="protected-ccg","existing typed options and CCG survive wrapping");
    auto stale=mounted;stale.ContainerEpoch="0a020000-0000-0000-0000-000000000016";
    Check(Throws([&]{(void)Document(prepared,parsed,p,stale,ChildId,ChildEpoch);}),"stale child epoch rejected before document creation");
    stale=mounted;stale.Parent.KernelId="0a020000-0000-0000-0000-000000000017";
    Check(Throws([&]{(void)Document(prepared,parsed,p,stale,ChildId,ChildEpoch);}),"stale parent identity rejected before document creation");
}
void ScopeChecks(){
    auto globalValue=HostedConfiguration();globalValue["Scope"]={{"Kind","Global"}};
    auto global=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(globalValue);
    Check(global.NamespaceId.empty(),"explicit Global scope maps to empty internal namespace");
    auto roundTrip=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(global.Describe());
    Check(roundTrip.NamespaceId.empty()&&roundTrip.Describe().at("Scope")==Json{{"Kind","Global"}},"global scope round trip remains explicit and exact");
    auto parent=Parent("");parent.Validate();Check(ParentIdentity::ReadProtected(parent.Describe()).Same(parent),"protected ParentIdentity accepts explicit global namespace");
    Check(!parent.Same(Parent()),"global parent identity never aliases scoped parent");
    MountedStorage mounted{parent,ChildId,ChildEpoch,SandboxId,"",ReceiptId,{{LayerId,NativeLayer,"C:\\mount\\layer"}}};mounted.GuestRoot="C:\\mount\\root";
    Json prepared={{"Container",{{"Storage",nullptr}}}};
    auto doc=Document(prepared,global,parent,mounted,ChildId,ChildEpoch);
    Check(doc.at("HostingSystemId")==KernelId&&doc.at("HostedSystem").at("Container").at("Storage").at("Path")=="C:\\mount\\root","explicit global parent can build HostedSystem document");
    auto extra=globalValue;extra["Scope"]["NamespaceId"]=NamespaceId;
    Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(extra);}),"Global scope rejects an extra namespace field");
    auto missing=globalValue;missing["Scope"]={{"Kind","Scoped"}};
    Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(missing);}),"Scoped scope requires an explicit namespace");
    auto mixed=HostedConfiguration();mixed["NamespaceId"]=NamespaceId;
    Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(mixed);}),"V2 rejects legacy top-level namespace field");
    auto unsupported=globalValue;unsupported["Scope"]["Kind"]="Automatic";
    Check(Throws([&]{(void)NanaBox::HcsContainers::HcsContainerConfiguration::Parse(unsupported);}),"unknown scope kind has no fallback");
}
Json MappingProof(ParentIdentity const& parent,std::string const& child,std::string const& epoch,
    std::string const& receipt,std::string const& guestNs,std::uint64_t steps=4){
    return {{"Kind","InboxGcsNetworkNamespaceAddAcknowledged"},{"GuestNamespaceId",guestNs},
        {"Identity",{{"Parent",parent.Describe()},{"Child",child},{"Epoch",epoch},{"Receipt",receipt},
            {"GuestNamespaceId",guestNs},{"Nics",Json::array({Json{{"NicId","nic-1"}}})}}},
        {"AcknowledgedSteps",steps}};
}
void GuestNetworkChecks(){
    auto p=Parent();auto value=HostedConfiguration();
    constexpr char const* GuestNs="0a020000-0000-0000-0000-000000000021";
    constexpr char const* Endpoint="0a020000-0000-0000-0000-000000000022";
    value["Options"]["Networking"]={{"NamespaceId",NamespaceId},{"EndpointIds",Json::array({Endpoint})},
        {"DnsSearchList",Json::array()},{"AllowUnqualifiedDnsQuery",false}};
    auto config=NanaBox::HcsContainers::HcsContainerConfiguration::Parse(value);
    MountedStorage mounted{p,ChildId,ChildEpoch,SandboxId,"",ReceiptId,{{LayerId,NativeLayer,"C:\\mount\\layer"}}};
    mounted.GuestRoot="C:\\mount\\root";
    Json prepared={{"Container",{{"Networking",{{"Namespace",NamespaceId},{"NetworkAdapters",Json::array({{{"EndpointId",Endpoint}}})}}}}}};
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch);}),"configured host endpoint is not forwarded without guest mapping proof");
    GuestNetworkMapping mapping{p,ChildId,ChildEpoch,ReceiptId,GuestNs,MappingProof(p,ChildId,ChildEpoch,ReceiptId,GuestNs)};
    auto output=Document(prepared,config,p,mounted,ChildId,ChildEpoch,mapping);
    auto const& network=output.at("HostedSystem").at("Container").at("Networking");
    Check(network.at("Namespace")==GuestNs&&!network.contains("NetworkAdapters"),"guest mapping replaces host HCN identity and adapters");
    auto wrong=mapping;wrong.Epoch="0a020000-0000-0000-0000-000000000023";
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"guest mapping stale epoch refused");
    wrong=mapping;wrong.Receipt="0a020000-0000-0000-0000-000000000024";
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"guest mapping from another mount receipt refused");
    wrong=mapping;wrong.MappingProof["Identity"]["Parent"]=Parent("0a020000-0000-0000-0000-000000000026").Describe();
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"proof bound to another parent namespace refused");
    wrong=mapping;wrong.MappingProof["AcknowledgedSteps"]=3;
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"incomplete guest network acknowledgment refused");
    wrong=mapping;wrong.MappingProof["Identity"]["Nics"]=Json::array();
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"proof without acknowledged NICs refused");
    wrong=mapping;wrong.MappingProof=nullptr;
    Check(Throws([&]{(void)Document(prepared,config,p,mounted,ChildId,ChildEpoch,wrong);}),"empty mapping proof refused");
    Check(Throws([&]{(void)Document(prepared,NanaBox::HcsContainers::HcsContainerConfiguration::Parse(HostedConfiguration()),p,mounted,ChildId,ChildEpoch,mapping);}),"guest mapping without requested networking refused");
}
void DependencyJournalChecks(){
    auto p=Parent();Dependencies journal;auto attach=journal.Attach(p,ChildId,ChildEpoch,{LayerId});
    Check(attach.size()==36&&journal.Child(ChildId).at("Phase")=="Pending","Attach durably models pending child intent");
    Check(Throws([&]{journal.Begin("0a020000-0000-0000-0000-000000000018",ChildEpoch,p,"Create");}),"unknown child create cannot be replayed from journal");
    Check(Throws([&]{journal.RecoverObserved("0a020000-0000-0000-0000-000000000018",attach,true);}),"unknown child recovery cannot mutate journal");
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"pending dependency blocks parent stop and unregister");
    Check(Throws([&]{(void)journal.Begin(ChildId,"0a020000-0000-0000-0000-000000000019",p,"Create");}),"stale child epoch rejected");
    journal.BindMountReceipt(ChildId,attach,ReceiptId);
    auto attached=journal.Child(ChildId);Check(attached.at("MountReceiptId")==ReceiptId,"mount receipt bound only to pending intent");
    Check(Throws([&]{journal.BindMountReceipt(ChildId,attach,ReceiptId);}),"duplicate mount receipt bind refused");
    journal.Complete(ChildId,attach,false,false,ReceiptId);
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"live dependency blocks parent stop and unregister");
    auto stop=journal.Begin(ChildId,ChildEpoch,p,"Stop");journal.Complete(ChildId,stop,true,false,ReceiptId);
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"absent child remains dependency until guest mount release");
    auto del=journal.Begin(ChildId,ChildEpoch,p,"Delete");
    Check(Throws([&]{journal.Complete(ChildId,del,false,true,ReceiptId);}),"mount release requires exact child absence");
    journal.Complete(ChildId,del,true,true,"");
    journal.RequireParentQuiescent(ParentId);Check(journal.Child(ChildId).at("Phase")=="Released","parent becomes quiescent only after exact child and mount release");
    Check(Throws([&]{(void)journal.Attach(p,ChildId,ChildEpoch,{LayerId});}),"released child cannot reattach under a stale epoch");
    auto replacementEpoch=std::string("0a020000-0000-0000-0000-000000000020");
    auto replacement=journal.Attach(p,ChildId,replacementEpoch,{LayerId});
    Check(replacement.size()==36&&journal.Child(ChildId).at("ChildEpoch")==replacementEpoch&&journal.Child(ChildId).at("Phase")=="Pending","released child permits only a fresh-epoch replacement");
    journal=Dependencies();auto n=journal.Attach(p,ChildId,ChildEpoch,{LayerId});journal.MarkUncertain(ChildId,n);
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"uncertain dependency blocks parent mutation");
    auto before=journal.Snapshot();journal.RecoverObserved(ChildId,n,true);auto after=journal.Snapshot();
    Check(after.at("Children").at(0).at("IntentId")==before.at("Children").at(0).at("IntentId"),"observation recovery preserves intent nonce");
    Check(after.at("Children").at(0).at("Phase")=="Absent"&&after.at("Children").at(0).at("Resources")==before.at("Children").at(0).at("Resources"),"observation recovery preserves resource references and never releases");
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"observed absence still blocks parent mutation without mount release proof");    journal=Dependencies();auto a2=journal.Attach(p,ChildId,ChildEpoch,{LayerId});journal.BindMountReceipt(ChildId,a2,ReceiptId);
    journal.Complete(ChildId,a2,false,false,ReceiptId);auto create=journal.Begin(ChildId,ChildEpoch,p,"Create");journal.MarkUncertain(ChildId,create);
    journal.RecoverObserved(ChildId,create,true);
    Check(journal.Child(ChildId).at("Phase")=="Uncertain","one absence observation after uncertain Create never claims absence");
    Check(Throws([&]{(void)journal.Begin(ChildId,ChildEpoch,p,"Delete");}),"uncertain Create cannot advance to Delete after one absence");
    Check(Throws([&]{journal.RequireParentQuiescent(ParentId);}),"uncertain Create absence cannot release parent dependency");
}
struct FakePersistence final:DependencyPersistence {
    bool LockHeld=false,FailReleaseWrite=false,FailAfterReleaseWrite=false,FailCreateIntent=false;
    unsigned Saves=0;std::vector<std::string> Events;Dependencies Saved;
    void Save(Dependencies const& state)override
    {
        LockHeld=true;Events.push_back("Save");++Saves;
        auto released=!state.Snapshot().at("Children").empty()&&state.Child(ChildId).at("Phase")=="Released";
        if(FailCreateIntent&&!state.Snapshot().at("Children").empty()&&state.Child(ChildId).at("Action")=="Create")
        {LockHeld=false;throw std::runtime_error("injected missing Create intent publication");}
        if(released&&FailReleaseWrite){LockHeld=false;throw std::runtime_error("injected release publication failure");}
        Saved=state;LockHeld=false;
        if(released&&FailAfterReleaseWrite)throw std::runtime_error("injected lost release publication reply");
    }
};
struct FakeEffects final:ChildEffects {
    std::function<void()> BeforeRelease,AfterRelease;
    FakePersistence& Disk;ParentIdentity P;bool Exists=false,FailCreate=false,MountedReceipt=false,StagedUnmapped=false;
    unsigned LockViolations=0,Creates=0,Controls=0,Mounts=0,Releases=0,StagedRemovals=0;
    explicit FakeEffects(FakePersistence& disk,ParentIdentity parent=Parent()):Disk(disk),P(std::move(parent)){}
    void Event(std::string const& name){if(Disk.LockHeld)++LockViolations;Disk.Events.push_back(name);}
    void CheckParent()override{Event("CheckParent");}
    MountedStorage Mount(std::string const& receipt)override{Event("Mount");++Mounts;MountedReceipt=true;Check(receipt==ReceiptId,"workflow passes persisted mount receipt to mapper");return {P,ChildId,ChildEpoch,SandboxId,"",receipt,{{LayerId,NativeLayer,"C:\\mount\\layer"}}};}
    Json Create(MountedStorage const& mounted)override{Event("Create");++Creates;Exists=true;Check(mounted.MountReceiptId==ReceiptId,"create receives mounted storage receipt");if(FailCreate)throw std::runtime_error("injected ambiguous create");return {{"Created",true}};}
    Json Observe()override{Event("Observe");return Exists?Json{{"ChildId",ChildId}}:Json(nullptr);}
    Json Control(std::string const& action)override{Event("Control:"+action);++Controls;if(action=="Start")Exists=true;else Exists=false;return {{"Action",action}};}
    void Release(std::string const& receipt)override{if(BeforeRelease)BeforeRelease();Event("Release");++Releases;Check(receipt==ReceiptId&&!Exists,"release follows exact child absence and uses saved receipt");if(AfterRelease)AfterRelease();}
    void RequireStagedMount(std::string const& receipt)override
    {
        Event("VerifyStagedMount");if(receipt!=ReceiptId||!MountedReceipt)throw std::runtime_error("unacknowledged mount");
    }
    void ReleaseStagedMount(std::string const& receipt)override
    {
        Event("ReleaseStagedMount");
        Check(receipt==ReceiptId&&!Exists&&Disk.Saved.Child(ChildId).at("Phase")=="Cleaning",
            "exact staged release waits for durable cleanup intent and child absence");
        if(!StagedUnmapped){++StagedRemovals;StagedUnmapped=true;}
    }
};
std::size_t IndexOf(std::vector<std::string> const& values,std::string const& item){auto it=std::find(values.begin(),values.end(),item);return it==values.end()?values.size():static_cast<std::size_t>(it-values.begin());}
std::size_t LastIndexOf(std::vector<std::string> const& values,std::string const& item){auto it=std::find(values.rbegin(),values.rend(),item);return it==values.rend()?values.size():values.size()-1-static_cast<std::size_t>(it-values.rbegin());}
void LifecycleChecks(){
    auto p=Parent();Dependencies state;FakePersistence disk;FakeEffects effects(disk,p);ChildLifecycle lifecycle(state,disk,effects);
    auto result=lifecycle.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);
    Check(result.at("Created")==true&&effects.Exists,"workflow creates one child through effect seam");
    Check(IndexOf(disk.Events,"Save")<IndexOf(disk.Events,"Mount")&&IndexOf(disk.Events,"Mount")<IndexOf(disk.Events,"Create"),"journal and mount receipt publish before mount and child creation");
    Check(effects.Creates==1&&effects.Mounts==1&&effects.LockViolations==0,"worker/provider effects never run while mock store lock is held");
    Check(Throws([&]{state.RequireParentQuiescent(ParentId);}),"created child blocks parent stop and unregister");
    effects.BeforeRelease=[&](){Check(Throws([&]{state.RequireParentQuiescent(ParentId);}),"stopped child blocks parent while guest release is still in progress");};
    disk.Events.clear();lifecycle.Control(p,ChildId,ChildEpoch,"Stop");
    Check(IndexOf(disk.Events,"Control:Stop")<IndexOf(disk.Events,"Observe")&&IndexOf(disk.Events,"Observe")<LastIndexOf(disk.Events,"Save"),"stop is followed by exact child observation before journal completion");
    state.RequireParentQuiescent(ParentId);
    Check(state.Child(ChildId).at("Phase")=="Released"&&effects.Releases==1,"successful Stop permits parent mutation only after its guest release returned");
    Check(effects.LockViolations==0,"no worker IPC or mapper effect crosses the simulated store lock");
    Dependencies deleting;FakePersistence deleteDisk;FakeEffects deleteEffects(deleteDisk,p);ChildLifecycle deleteLifecycle(deleting,deleteDisk,deleteEffects);
    deleteLifecycle.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);deleteEffects.Exists=false;
    deleteEffects.BeforeRelease=[&](){Check(Throws([&]{deleting.RequireParentQuiescent(ParentId);}),"delete keeps parent fenced while cleanup is in progress");};
    deleteDisk.Events.clear();deleteLifecycle.Delete(p,ChildId,ChildEpoch);
    Check(IndexOf(deleteDisk.Events,"Observe")<IndexOf(deleteDisk.Events,"Release")&&IndexOf(deleteDisk.Events,"Release")<LastIndexOf(deleteDisk.Events,"Save"),"delete resources release only after exact child absence");
    deleting.RequireParentQuiescent(ParentId);

    Dependencies unknown;FakePersistence unknownDisk;FakeEffects unknownEffects(unknownDisk,p);ChildLifecycle unknownLifecycle(unknown,unknownDisk,unknownEffects);
    Check(Throws([&]{(void)unknownLifecycle.Recover(ChildId,"0a020000-0000-0000-0000-000000000025");}),"unknown child recovery fails closed");
    Check(unknownEffects.Creates==0&&unknownEffects.Controls==0&&unknownEffects.Mounts==0&&unknownEffects.Releases==0,"unknown child recovery observes but never replays create or mutation");

    Dependencies interrupted;FakePersistence interruptedDisk;FakeEffects interruptedEffects(interruptedDisk,p);interruptedEffects.FailCreate=true;
    ChildLifecycle interruptedLifecycle(interrupted,interruptedDisk,interruptedEffects);
    Check(Throws([&]{(void)interruptedLifecycle.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);}),"ambiguous create failure is surfaced");
    auto uncertain=interrupted.Child(ChildId);auto intent=uncertain.at("IntentId").get<std::string>();
    Check(uncertain.at("Phase")=="Uncertain"&&uncertain.at("MountReceiptId")==ReceiptId,"ambiguous create retains uncertain journal and resource receipt");
    auto createCount=interruptedEffects.Creates;auto controlCount=interruptedEffects.Controls;
    (void)interruptedLifecycle.Recover(ChildId,intent);
    Check(interruptedEffects.Creates==createCount&&interruptedEffects.Controls==controlCount,"recovery is observation only and never resubmits child create");
    Check(interrupted.Child(ChildId).at("Phase")=="Live"&&interrupted.Child(ChildId).at("MountReceiptId")==ReceiptId,"observed child keeps receipt and becomes live without replay");
    Check(interruptedEffects.LockViolations==0,"recovery observation also occurs outside the simulated store lock");

    // Outer process failure after provider cleanup and before dependency
    // publication must not erase the receipt or repeat native Stop/Create.
    Dependencies prior;FakePersistence priorDisk;FakeEffects priorEffects(priorDisk,p);
    ChildLifecycle priorLife(prior,priorDisk,priorEffects);
    priorLife.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);
    priorDisk.FailReleaseWrite=true;
    Check(Throws([&]{priorLife.Control(p,ChildId,ChildEpoch,"Stop");}),"injected dependency publication failure surfaces");
    auto pending=priorDisk.Saved.Child(ChildId);auto pendingNonce=pending.at("IntentId").get<std::string>();
    Check(pending.at("Phase")=="Cleaning"&&pending.at("Action")=="Stop"&&pending.at("MountReceiptId")==ReceiptId,
        "failed release publication retains exact nonce and original mount receipt");
    auto restarted=priorDisk.Saved;priorDisk.FailReleaseWrite=false;
    ChildLifecycle resume(restarted,priorDisk,priorEffects);
    Check(Throws([&]{resume.RecoverRelease(p,ChildId,ChildEpoch,"0a020000-0000-0000-0000-000000000098");}),
        "cleanup resume rejects stale nonce");
    auto wrong=p;wrong.OwnerSid="S-1-5-21-1-2-3-4";
    Check(Throws([&]{resume.RecoverRelease(wrong,ChildId,ChildEpoch,pendingNonce);}),"cleanup resume rejects different parent owner");
    auto changed=p;changed.Instance["Generation"]=99;
    Check(Throws([&]{resume.RecoverRelease(changed,ChildId,ChildEpoch,pendingNonce);}),"cleanup resume rejects replacement parent");
    resume.RecoverRelease(p,ChildId,ChildEpoch,pendingNonce);
    Check(priorEffects.Controls==1&&priorEffects.Creates==1&&priorEffects.Releases==2&&
        restarted.Child(ChildId).at("IntentId")==pendingNonce&&restarted.Child(ChildId).at("Phase")=="Released",
        "exact cleanup retry does not repeat native stop or generate a fresh nonce");
    auto revision=restarted.Snapshot().at("Revision");
    (void)resume.Recover(ChildId,pendingNonce);
    Check(restarted.Snapshot().at("Revision")==revision&&priorEffects.Releases==2,
        "durable release readback is idempotent");
    priorEffects.Exists=true;
    Check(Throws([&]{(void)resume.Recover(ChildId,pendingNonce);}),"exact live observation contradicts released receipt");

    Dependencies ack;FakePersistence ackDisk;FakeEffects ackEffects(ackDisk,p);
    ChildLifecycle ackLife(ack,ackDisk,ackEffects);
    ackLife.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);
    ackEffects.Exists=false;ackDisk.FailAfterReleaseWrite=true;
    Check(Throws([&]{ackLife.Delete(p,ChildId,ChildEpoch);}),"lost commit acknowledgement is reported");
    Check(ackDisk.Saved.Child(ChildId).at("Phase")=="Released"&&
        ackDisk.Saved.Child(ChildId).at("MountReceiptId")==""&&ackEffects.Releases==1,
        "a possibly committed release is never overwritten by uncertainty");
    auto acknowledged=ackDisk.Saved;
    ChildLifecycle ackRetry(acknowledged,ackDisk,ackEffects);
    (void)ackRetry.Recover(ChildId,acknowledged.Child(ChildId).at("IntentId"));
    Check(ackEffects.Releases==1&&ackEffects.Controls==0,"lost acknowledgement only reads back already released child");

    Dependencies conflict;FakePersistence conflictDisk;FakeEffects conflictEffects(conflictDisk,p);
    ChildLifecycle conflictLife(conflict,conflictDisk,conflictEffects);
    conflictLife.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);conflictEffects.Exists=false;
    conflictEffects.AfterRelease=[&](){conflictEffects.Exists=true;};
    Check(Throws([&]{conflictLife.Delete(p,ChildId,ChildEpoch);}),"new live child after cleanup fails readback");
    Check(conflict.Child(ChildId).at("Phase")=="Cleaning"&&
        conflict.Child(ChildId).at("MountReceiptId")==ReceiptId,"contradictory absence keeps dependency fenced");
    Check(Throws([&]{(void)conflictLife.Recover(ChildId,conflict.Child(ChildId).at("IntentId"));}),
        "later live readback cannot downgrade a partially cleaned child to Live");
}
void StagedMountRecoveryChecks(){
    using Mode = StagedMountRecovery;
    auto p=Parent();Dependencies transient;FakePersistence disk;FakeEffects effects(disk,p);
    ChildLifecycle create(transient,disk,effects);
    disk.FailCreateIntent=true;
    Check(Throws([&]{(void)create.Create(p,ChildId,ChildEpoch,{LayerId},ReceiptId);}),
        "interrupt between committed mount and native Create intent");
    auto state=disk.Saved;auto mounted=state.Child(ChildId);
    auto attach=mounted.at("IntentId").get<std::string>();
    Check(mounted.at("Phase")=="Absent"&&mounted.at("Action")=="Attach"&&effects.Mounts==1&&effects.Creates==0,
        "interruption leaves a discoverable mount with no native child submission");
    disk.FailCreateIntent=false;ChildLifecycle recovery(state,disk,effects);
    auto attempt=[&]{recovery.RecoverStagedMount(p,ChildId,ChildEpoch,attach,Mode::VerifyAndRelease);};
    auto before=state.Snapshot();
    effects.MountedReceipt=false;
    Check(Throws(attempt)&&state.Snapshot()==before&&effects.StagedRemovals==0,
        "missing or uncertain storage evidence leaves the staged mount fenced");
    effects.MountedReceipt=true;effects.Exists=true;
    Check(Throws(attempt)&&state.Snapshot()==before&&effects.StagedRemovals==0,
        "present child prevents staged cleanup");
    effects.Exists=false;disk.FailReleaseWrite=true;
    Check(Throws(attempt),"interrupted cleanup publication returns failure");
    auto retained=disk.Saved.Child(ChildId);auto intent=retained.at("IntentId").get<std::string>();
    Check(retained.at("Action")=="CancelAttach"&&retained.at("Phase")=="Cleaning"&&retained.at("MountReceiptId")==ReceiptId,
        "unexpected publication failure retains the exact staged receipt");
    state=disk.Saved;disk.FailReleaseWrite=false;
    Check(Throws([&]{recovery.RecoverStagedMount(p,ChildId,ChildEpoch,attach,Mode::ResumeRelease);}),
        "original attach nonce cannot resume cleanup");
    recovery.RecoverStagedMount(p,ChildId,ChildEpoch,intent,Mode::ResumeRelease);
    Check(state.Child(ChildId).at("Phase")=="Released"&&state.Child(ChildId).at("MountReceiptId")==""&&
        effects.StagedRemovals==1&&effects.Creates==0&&effects.Controls==0&&effects.Releases==0&&effects.Mounts==1,
        "cleaning resumes without repeating acknowledged detach or touching the child or other providers");
    state.RequireParentQuiescent(ParentId);
    auto settled=state.Snapshot();
    (void)recovery.Recover(ChildId,intent);
    Check(state.Snapshot()==settled&&effects.StagedRemovals==1,"durable staged release is read back only");

    Dependencies unknown;FakePersistence unknownDisk;FakeEffects unknownEffects(unknownDisk,p);
    auto a=unknown.Attach(p,ChildId,ChildEpoch,{LayerId});unknown.BindMountReceipt(ChildId,a,ReceiptId);
    unknown.Complete(ChildId,a,true,false,ReceiptId);auto c=unknown.Begin(ChildId,ChildEpoch,p,"Create");
    unknown.MarkUncertain(ChildId,c);ChildLifecycle unknownRecovery(unknown,unknownDisk,unknownEffects);
    Check(Throws([&]{unknownRecovery.RecoverStagedMount(p,ChildId,ChildEpoch,c,Mode::VerifyAndRelease);})&&unknownEffects.StagedRemovals==0,
        "an unacknowledged native Create is never treated as staged mount cleanup");
}
}
int main(){ConfigurationAndDocumentChecks();ScopeChecks();DependencyJournalChecks();LifecycleChecks();StagedMountRecoveryChecks();
    std::cout<<Checks<<" checks, "<<Failures<<" failures\n";return Failures?1:0;}
