// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <iterator>
#include <set>

namespace NanaBox::ContainerCCG
{
using Json=nlohmann::json;
inline void WipeBytes(void* pointer,std::size_t size)noexcept
{auto bytes=static_cast<volatile unsigned char*>(pointer);for(std::size_t i=0;i<size;++i)bytes[i]=0;}
inline void WipeString(std::string& value)noexcept
{if(!value.empty())WipeBytes(&value[0],value.size());value.clear();}
inline void WipePrivateJson(Json& value)noexcept
{
    if(value.is_object())
    {
        // Extract map nodes so even private JSON object keys can be overwritten
        // legally; map keys are otherwise const and must not be const_cast.
        auto& object=value.get_ref<Json::object_t&>();
        while(!object.empty())
        {auto node=object.extract(object.begin());WipePrivateJson(node.mapped());WipeString(node.key());}
    }
    else if(value.is_array())for(auto& item:value)WipePrivateJson(item);
    else if(value.is_string())WipeString(value.get_ref<Json::string_t&>());
    else if(value.is_binary())
    {auto& binary=value.get_binary();if(!binary.empty())WipeBytes(binary.data(),binary.size());binary.clear();}
    value.clear();
}
// Every production tree that can contain credential values owns this guard.
// Release transfers ownership by move; the destination must also be guarded.
class PrivateJson
{
public:
    Json Value;
    explicit PrivateJson(Json value=nullptr):Value(std::move(value)){}
    PrivateJson(PrivateJson const&)=delete;PrivateJson& operator=(PrivateJson const&)=delete;
    PrivateJson(PrivateJson&& other)noexcept:Value(std::move(other.Value)){}
    PrivateJson& operator=(PrivateJson&& other)noexcept
    {if(this!=&other){WipePrivateJson(Value);Value=std::move(other.Value);}return *this;}
    ~PrivateJson(){WipePrivateJson(Value);}
    Json Release()noexcept{return std::move(Value);}
};
// Deliberately no free-form action, native settings, public secret serialization,
// or automatic conversion to a loggable string.
enum class Action { Inventory, Add, Remove, Inspect, Reconcile };
enum class Transport { Lrpc, HvSocket };
enum class Phase { Intent, Active, Removing, Uncertain, Removed };
enum class Support { Unknown, MissingApi, UnsupportedProperty, AccessDenied, Available };
enum class PendingAction { None, Add, Remove };
enum class Submission { Prepared, MayHaveSubmitted, ReturnedSuccess, ReturnedFailure };
inline bool HasNativeReceipt(Submission value)noexcept
{return value==Submission::ReturnedSuccess||value==Submission::ReturnedFailure;}
inline char const* Wire(Transport t)
{ switch(t){case Transport::Lrpc:return "LRPC";case Transport::HvSocket:return "HvSocket";}throw std::invalid_argument("Invalid CCG transport"); }
inline Transport ParseTransport(Json const& v)
{if(v=="LRPC")return Transport::Lrpc;if(v=="HvSocket")return Transport::HvSocket;throw std::invalid_argument("Invalid CCG transport");}
inline std::string Identifier(std::string s)
{
    // Microsoft schema says string, not Guid. Bound the application identifier.
    if(s.empty()||s.size()>1024||std::any_of(s.begin(),s.end(),[](unsigned char c){return c<32||c==127;}))
        throw std::invalid_argument("Invalid CCG identifier");
    return s;
}
class Secret
{
    std::string Value;
    void Clear() noexcept {volatile char* p=Value.empty()?nullptr:&Value[0];for(std::size_t i=0;i<Value.size();++i)p[i]=0;Value.clear();}
public:
    explicit Secret(std::string s):Value(std::move(s)){}
    Secret(Secret const&)=delete;Secret& operator=(Secret const&)=delete;
    Secret(Secret&& s) noexcept:Value(std::move(s.Value)){s.Clear();}
    Secret& operator=(Secret&& s) noexcept {if(this!=&s){Clear();Value=std::move(s.Value);s.Clear();}return *this;}
    ~Secret(){Clear();}
    // Only private HCS wire adapters and authenticated launch binders may read.
    std::string const& PrivateValue() const noexcept{return Value;}
};
struct AddInput {std::string Id;Transport Link=Transport::Lrpc;Secret CredentialSpec;};
struct Request
{
    Action Operation=Action::Inventory;
    std::uint64_t ExpectedRevision=0;
    std::string Id,ExpectedEpoch;
};
struct Record
{
    std::string Id,OwnerSid,Epoch;
    Transport Link=Transport::Lrpc;
    Phase State=Phase::Intent;
    std::uint32_t LastHResult=0;
    PendingAction Pending=PendingAction::None;
    Submission Evidence=Submission::Prepared;
    bool SecretRetirementPending=false;
};
struct Catalog {std::uint64_t Revision=0;std::vector<Record> Records;};
inline Json PublicCatalog(Catalog const& c)
{
    Json records=Json::array();
    for(auto const& r:c.Records)records.push_back({{"Id",r.Id},{"OwnerSid",r.OwnerSid},{"Epoch",r.Epoch},
        {"Transport",Wire(r.Link)},{"Phase",static_cast<unsigned>(r.State)},{"LastHResult",r.LastHResult},
        {"PendingAction",static_cast<unsigned>(r.Pending)},{"Submission",static_cast<unsigned>(r.Evidence)},{"SecretRetirementPending",r.SecretRetirementPending}});
    return {{"Version",1},{"Revision",c.Revision},{"Records",std::move(records)}};
}
inline Catalog ParseCatalog(Json const& value)
{
    try
    {
        if(!value.is_object()||value.size()!=3||value.at("Version")!=1||!value.at("Revision").is_number_unsigned())throw std::runtime_error("");
        auto const& entries=value.at("Records");if(!entries.is_array()||entries.size()>4096)throw std::runtime_error("");
        Catalog result{value.at("Revision").get<std::uint64_t>(),{}};std::set<std::string> ids,epochs;
        for(auto const& entry:entries)
        {
            if(!entry.is_object()||entry.size()!=9||!entry.at("Phase").is_number_unsigned()||!entry.at("LastHResult").is_number_unsigned()||
                !entry.at("PendingAction").is_number_unsigned()||!entry.at("Submission").is_number_unsigned()||!entry.at("SecretRetirementPending").is_boolean())throw std::runtime_error("");
            auto phase=entry.at("Phase").get<std::uint64_t>(),hr=entry.at("LastHResult").get<std::uint64_t>();
            auto pending=entry.at("PendingAction").get<std::uint64_t>(),evidence=entry.at("Submission").get<std::uint64_t>();
            if(phase>static_cast<unsigned>(Phase::Removed)||hr>UINT32_MAX||pending>2||evidence>3)throw std::runtime_error("");
            if((evidence==2&&(hr&0x80000000u))||(evidence==3&&!(hr&0x80000000u)))throw std::runtime_error("");
            if(evidence<2&&hr!=0)throw std::runtime_error(""); // no native receipt exists
            bool valid=false;
            switch(static_cast<Phase>(phase))
            {
                case Phase::Intent:valid=pending==1&&evidence<2;break;
                case Phase::Removing:valid=pending==2&&evidence<2;break;
                case Phase::Uncertain:valid=pending!=0&&evidence!=0;break;
                case Phase::Active:case Phase::Removed:valid=pending==0&&(evidence==0||evidence==2);break;
            }
            if(!valid)throw std::runtime_error("");
            bool retirement=entry.at("SecretRetirementPending").get<bool>();
            if(retirement&&phase!=static_cast<unsigned>(Phase::Removed))throw std::runtime_error("");
            auto id=Identifier(entry.at("Id").get<std::string>());if(!ids.emplace(id).second)throw std::runtime_error("");
            auto epoch=Identifier(entry.at("Epoch").get<std::string>());if(!epochs.emplace(epoch).second)throw std::runtime_error("");
            result.Records.push_back({std::move(id),Identifier(entry.at("OwnerSid").get<std::string>()),std::move(epoch),
                ParseTransport(entry.at("Transport")),static_cast<Phase>(phase),static_cast<std::uint32_t>(hr),static_cast<PendingAction>(pending),static_cast<Submission>(evidence),retirement});
        }
        return result;
    }
    catch(...){throw std::runtime_error("Invalid CCG owner catalog");}
}
struct HvSocketService
{
    std::string ServiceId;
    std::optional<std::string> BindSecurityDescriptor,ConnectSecurityDescriptor;
    std::optional<bool> AllowWildcardBinds;
};
inline std::string HvSocketServiceGuid(std::string value)
{
    auto text=value;
    if(text.size()==38&&text.front()=='{'&&text.back()=='}')text=text.substr(1,36);
    if(text.size()!=36)throw std::invalid_argument("Invalid HvSocket service GUID");
    for(std::size_t i=0;i<text.size();++i)
    {
        auto c=text[i];bool dash=i==8||i==13||i==18||i==23;
        if(dash?c!='-':!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))
            throw std::invalid_argument("Invalid HvSocket service GUID");
    }
    return value;
}
inline HvSocketService ParseHvSocketService(Json const& value)
{
    if(!value.is_object()||value.size()!=2)throw std::invalid_argument("Invalid HvSocket service");
    HvSocketService result;result.ServiceId=HvSocketServiceGuid(value.at("ServiceId").get<std::string>());
    auto const& config=value.at("ServiceConfig");if(!config.is_object())throw std::invalid_argument("Invalid HvSocket service");
    for(auto i=config.begin();i!=config.end();++i)
    {
        auto const& key=i.key();
        if(key=="BindSecurityDescriptor"||key=="ConnectSecurityDescriptor")
        {
            auto text=i.value().get<std::string>();
            if(text.size()>65536||text.find('\0')!=text.npos)throw std::invalid_argument("Invalid HvSocket service");
            if(key=="BindSecurityDescriptor")result.BindSecurityDescriptor=std::move(text);else result.ConnectSecurityDescriptor=std::move(text);
        }
        else if(key=="AllowWildcardBinds")
        {
            if(!i.value().is_boolean())throw std::invalid_argument("Invalid HvSocket service");
            result.AllowWildcardBinds=i.value().get<bool>();
        }
        else throw std::invalid_argument("Invalid HvSocket service field");
    }
    return result;
}
struct Instance
{
    std::string Id,RpcEndpoint;
    Transport Link;
    Secret Cookie,CredentialSpec;
    // Native-only HvSocket service data; never public catalog/configuration.
    std::optional<HvSocketService> HvSocketConfig;
};
// HCS echoes a JSON document carried as a string. Do not seal or activate
// an instance unless this is exactly the Add document we just submitted.
inline bool MatchesSubmittedAdd(Instance const& observed, std::string const& id,
    Transport link, Secret const& expected) noexcept
{
    return observed.Id == id && observed.Link == link &&
        observed.CredentialSpec.PrivateValue() == expected.PrivateValue();
}
struct PublicRow {std::string Id,Epoch;Transport Link;Phase State;bool NativePresent=false;PendingAction Pending=PendingAction::None;Submission Evidence=Submission::Prepared;std::optional<std::uint32_t> NativeHResult={};bool SecretRetirementPending=false;};
struct Inventory {std::uint64_t Revision=0;Support Capability=Support::Unknown;std::vector<PublicRow> Rows;bool NativeInventoryVerified=false;std::string Notice={};};
inline Json Query(){return {{"PropertyTypes",Json::array({"ContainerCredentialGuard"})}};}
inline Json PrivateAddDocument(AddInput const& input)
{
    Identifier(input.Id);(void)Wire(input.Link);
    auto const& spec=input.CredentialSpec.PrivateValue();
    // Disable JSON parser diagnostics: credential text must not enter exceptions.
    if(spec.empty()||spec.size()>1024*1024)throw std::invalid_argument("Invalid CCG credential specification");
    PrivateJson parsed(Json::parse(spec,nullptr,false));
    if(parsed.Value.is_discarded()||!parsed.Value.is_object())throw std::invalid_argument("Invalid CCG credential specification");
    PrivateJson result(Json::object());result.Value["PropertyType"]="ContainerCredentialGuard";
    auto& settings=result.Value["Settings"];settings["Operation"]="AddInstance";
    auto& details=settings["OperationDetails"];details["Id"]=input.Id;details["CredentialSpec"]=spec;details["Transport"]=Wire(input.Link);
    return result.Release();
}
inline Json RemoveDocument(std::string const& id)
{return {{"PropertyType","ContainerCredentialGuard"},{"Settings",{{"Operation","RemoveInstance"},{"OperationDetails",{{"Id",Identifier(id)}}}}}};}
inline std::vector<Instance> ParsePrivateInventory(Json const& value)
{
    // Any failure at this boundary must be reported as a static message.
    try
    {
        auto const& props=value.at("Properties");
        if(!props.is_array()||props.size()!=1)throw std::runtime_error("");
        auto const& entries=props.at(0).at("Instances");
        if(!entries.is_array()||entries.size()>4096)throw std::runtime_error("");
        std::vector<Instance> result;
        for(auto const& e:entries)
        {
            auto id=Identifier(e.at("Id").get<std::string>());
            if(std::any_of(result.begin(),result.end(),[&](auto const& x){return x.Id==id;}))throw std::runtime_error("");
            auto const& state=e.at("CredentialGuard");auto link=ParseTransport(state.at("Transport"));
            Secret cookie(state.at("Cookie").get<std::string>());
            if(cookie.PrivateValue().empty()||cookie.PrivateValue().size()>1024*1024)throw std::runtime_error("");
            std::optional<HvSocketService> socket;
            if(link==Transport::HvSocket)
            {
                socket=ParseHvSocketService(e.at("HvSocketConfig"));
            }
            else if(e.contains("HvSocketConfig"))throw std::runtime_error("");
            result.push_back({std::move(id),state.at("RpcEndpoint").get<std::string>(),link,
                std::move(cookie),Secret(state.at("CredentialSpec").get<std::string>()),std::move(socket)});
        }
        return result;
    }
    catch(...){throw std::runtime_error("Invalid private CCG inventory");}
}
// Production implementation must hold one machine-wide protected catalog lock
// for the entire Manager call (including HCS + durable writes). Owner identity
// comes from the authenticated service token, never from management JSON.
class Effects
{
public:
    virtual ~Effects()=default;
    virtual Catalog ReadLocked()=0;
    virtual void SaveLocked(Catalog const&)=0; // atomic durable replace, fail closed
    virtual std::string AuthenticatedOwnerSid()=0;
    virtual std::string NewEpoch()=0;
    // Must hold a consumer/runtime lease until Execute returns. Prove that the
    // authenticated owner still owns this epoch and no container uses it.
    virtual void FenceRemovalConsumersLocked(Record const&)=0;
    virtual bool ProtectedIdentityMatchesLocked(Record const&,Instance const&){return false;}
    virtual bool HasProtectedIdentityLocked(Record const&){return false;}
    virtual void RequireNoConsumersLocked(Record const&){throw std::runtime_error("CCG consumer evidence unavailable");}
    virtual bool RetireProtectedSecretLocked(Record const& r){return !HasProtectedIdentityLocked(r);}
    virtual Support Capability() const=0;
    virtual std::vector<Instance> QueryPrivate()=0;
    // Returns HRESULT only; implementations discard and wipe native error JSON.
    virtual std::uint32_t ModifyPrivate(Json const&)=0;
};
inline void Advance(Catalog& c)
{if(c.Revision==(std::numeric_limits<std::uint64_t>::max)())throw std::runtime_error("CCG revision exhausted");++c.Revision;}
inline Inventory List(Catalog const& c,std::string const& owner,Support support,std::vector<Instance> const& native,bool verified=true)
{
    Inventory result{c.Revision,support,{},verified,{}};
    for(auto const& r:c.Records)if(r.OwnerSid==owner&&(r.State!=Phase::Removed||r.SecretRetirementPending))
        result.Rows.push_back({r.Id,r.Epoch,r.Link,r.State,std::any_of(native.begin(),native.end(),[&](auto const& i){return i.Id==r.Id;}),r.Pending,r.Evidence,
            HasNativeReceipt(r.Evidence)?std::optional<std::uint32_t>(r.LastHResult):std::nullopt,r.SecretRetirementPending});
    return result; // foreign native instances and all secret data are excluded
}
class Manager
{
    Effects& E;
    bool Retire(Catalog& catalog,Record& record)
    {
        auto id=record.Id,epoch=record.Epoch,owner=record.OwnerSid;bool cleanupComplete=false;
        try
        {
            if(!E.RetireProtectedSecretLocked(record))return false;
            cleanupComplete=true;
            record.SecretRetirementPending=false;Advance(catalog);E.SaveLocked(catalog);return true;
        }
        catch(...)
        {
            // A failed atomic commit may have persisted either revision. Read
            // the authoritative catalog; never publish the unsaved N+1 view.
            try
            {
                auto durable=E.ReadLocked();(void)ParseCatalog(PublicCatalog(durable));
                auto row=std::find_if(durable.Records.begin(),durable.Records.end(),[&](auto const& r){return r.Id==id&&r.Epoch==epoch&&r.OwnerSid==owner;});
                if(row==durable.Records.end()||row->State!=Phase::Removed)throw std::runtime_error("CCG retirement identity changed");
                bool complete=cleanupComplete&&!row->SecretRetirementPending;
                catalog=std::move(durable);return complete; // invalidates record; do not access it again
            }
            catch(...){throw std::runtime_error("CCG retirement catalog is unverified; refresh before retrying cleanup");}
        }
    }
    static void Expected(Catalog const& c,Request const& r)
    {if(c.Revision!=r.ExpectedRevision)throw std::runtime_error("Stale CCG catalog revision");}
public:
    explicit Manager(Effects& effects):E(effects){}
    Inventory Execute(Request const& request,AddInput const* add=nullptr)
    {
        auto catalog=E.ReadLocked();(void)ParseCatalog(PublicCatalog(catalog));auto owner=E.AuthenticatedOwnerSid();
        if(owner.empty())throw std::runtime_error("CCG owner unavailable");
        if(request.Operation==Action::Inventory)
        {
            auto native=E.QueryPrivate();return List(catalog,owner,E.Capability(),native);
        }
        Expected(catalog,request);
        Identifier(request.Id);
        auto found=std::find_if(catalog.Records.begin(),catalog.Records.end(),[&](auto const& r){return r.Id==request.Id;});
        if(request.Operation==Action::Inspect||request.Operation==Action::Reconcile)
        {
            if(add||found==catalog.Records.end()||found->OwnerSid!=owner||found->Epoch!=request.ExpectedEpoch)throw std::runtime_error("CCG ownership or epoch mismatch");
            if(found->State==Phase::Removed&&found->SecretRetirementPending)
            {
                bool complete=request.Operation==Action::Reconcile&&Retire(catalog,*found);
                auto result=List(catalog,owner,E.Capability(),{},false);
                result.Notice=complete?"Native removal and protected secret retirement are complete.":"Native operation is settled; protected secret retirement is pending. Reconcile retries only exact owned secret cleanup.";
                return result;
            }
            std::vector<Instance> native;bool verified=false;
            try{native=E.QueryPrivate();verified=true;}catch(...){}
            auto present=std::find_if(native.begin(),native.end(),[&](auto const& i){return i.Id==request.Id;});
            bool matches=false;
            if(verified&&present!=native.end())try{matches=E.ProtectedIdentityMatchesLocked(*found,*present);}catch(...){}
            std::string notice="Native request settlement or protected cookie identity is unknown; retained without mutation.";
            if(request.Operation==Action::Inspect)
            {
                auto operation=found->Pending==PendingAction::Add?"Add":found->Pending==PendingAction::Remove?"Remove":"None";
                auto evidence=found->Evidence==Submission::Prepared?"Prepared (not submitted)":found->Evidence==Submission::MayHaveSubmitted?"May have submitted":
                    found->Evidence==Submission::ReturnedSuccess?"Synchronous success returned":"Failure returned; settlement unproven";
                auto receipt=HasNativeReceipt(found->Evidence)?std::to_string(found->LastHResult):std::string("not returned (no native receipt)");
                notice=std::string("Operation: ")+operation+"; evidence: "+evidence+"; HRESULT: "+receipt+". "+
                    (matches?"Exact protected native identity verified.":"Protected native identity is unverified or absent.");
            }
            else if(found->Pending!=PendingAction::None)
            {
                auto next=found->State;bool settle=false;
                if(found->Evidence==Submission::Prepared&&found->Pending==PendingAction::Add)
                {next=Phase::Removed;settle=true;notice="Unsubmitted add rolled back. No native resource was modified.";}
                else if(found->Evidence==Submission::Prepared&&found->Pending==PendingAction::Remove&&matches)
                {
                    try{E.RequireNoConsumersLocked(*found);next=Phase::Active;settle=true;notice="Unsubmitted removal rolled back against the exact protected native identity.";}
                    catch(...){notice="Retained or unverified consumers block reconciliation; ownership is preserved.";}
                }
                else if(found->Evidence==Submission::ReturnedSuccess&&verified)
                {
                    if(found->Pending==PendingAction::Add&&matches)
                    {next=Phase::Active;settle=true;notice="Successful add completed against the exact protected native identity.";}
                    else if(found->Pending==PendingAction::Remove&&present==native.end()&&E.HasProtectedIdentityLocked(*found))
                    {
                        try{E.RequireNoConsumersLocked(*found);next=Phase::Removed;settle=true;notice="Successful synchronous removal and native absence verified; removal completed.";}
                        catch(...){notice="Retained or unverified consumers block reconciliation; ownership is preserved.";}
                    }
                }
                if(settle)
                {
                    found->State=next;found->Pending=PendingAction::None;found->SecretRetirementPending=next==Phase::Removed;
                    Advance(catalog);E.SaveLocked(catalog);
                    if(found->SecretRetirementPending&&!Retire(catalog,*found))notice="Native operation is settled; protected secret retirement is pending. Reconcile retries owned cleanup.";
                }
            }
            else notice="No pending credential operation requires reconciliation.";
            auto result=List(catalog,owner,E.Capability(),native,verified);result.Notice=std::move(notice);return result;
        }
        if(catalog.Revision>(std::numeric_limits<std::uint64_t>::max)()-5)throw std::runtime_error("CCG revision exhausted");
        PrivateJson document;
        if(request.Operation==Action::Add)
        {
            if(!add||add->Id!=request.Id||found!=catalog.Records.end())throw std::runtime_error("CCG identity already reserved or invalid");
            document.Value=PrivateAddDocument(*add);
            auto native=E.QueryPrivate();
            if(E.Capability()!=Support::Available)throw std::runtime_error("CCG service support unverified or unavailable");
            if(std::any_of(native.begin(),native.end(),[&](auto const& i){return i.Id==request.Id;}))throw std::runtime_error("CCG native identity already present");
            if(catalog.Records.size()>=4096)throw std::runtime_error("CCG catalog capacity reached");
            auto epoch=Identifier(E.NewEpoch());
            catalog.Records.push_back({request.Id,owner,std::move(epoch),add->Link,Phase::Intent,0,PendingAction::Add,Submission::Prepared});found=std::prev(catalog.Records.end());
        }
        else if(request.Operation==Action::Remove)
        {
            if(add||found==catalog.Records.end()||found->OwnerSid!=owner||found->Epoch!=request.ExpectedEpoch||found->State!=Phase::Active)
                throw std::runtime_error("CCG ownership, epoch or state mismatch");
            E.FenceRemovalConsumersLocked(*found);
            if(E.Capability()!=Support::Available)throw std::runtime_error("CCG service support unverified or unavailable");
            document.Value=RemoveDocument(request.Id);found->State=Phase::Removing;found->Pending=PendingAction::Remove;found->Evidence=Submission::Prepared;found->LastHResult=0;
        }
        else throw std::runtime_error("Invalid CCG action");
        Advance(catalog);E.SaveLocked(catalog); // intent persists before native call
        // Persist this fence before crossing the native boundary. A crash while
        // Prepared therefore proves that this request was never submitted.
        found->Evidence=Submission::MayHaveSubmitted;Advance(catalog);E.SaveLocked(catalog);
        std::uint32_t hr=0;
        try {hr=E.ModifyPrivate(document.Value);}catch(...){found->State=Phase::Uncertain;found->LastHResult=0;Advance(catalog);E.SaveLocked(catalog);throw std::runtime_error("CCG native outcome uncertain; no native HRESULT returned");}
        // No retry/rollback: a failed synchronous API may have ambiguous effects.
        found->LastHResult=hr;found->State=Phase::Uncertain;
        found->Evidence=(hr&0x80000000u)?Submission::ReturnedFailure:Submission::ReturnedSuccess;
        Advance(catalog);E.SaveLocked(catalog); // synchronous settlement witness
        std::vector<Instance> native;bool verified=false;
        if((hr&0x80000000u)==0)
        {
            try
            {
                native=E.QueryPrivate();verified=true;auto present=std::find_if(native.begin(),native.end(),[&](auto const& i){return i.Id==request.Id;});
                if(request.Operation==Action::Add&&present!=native.end()&&MatchesSubmittedAdd(*present,found->Id,found->Link,add->CredentialSpec))found->State=Phase::Active;
                if(request.Operation==Action::Remove&&present==native.end())found->State=Phase::Removed;
            }
            catch(...){ /* persist uncertain without leaking private parse errors */ }
        }
        if(found->State==Phase::Active||found->State==Phase::Removed)found->Pending=PendingAction::None;
        if(found->State==Phase::Removed)found->SecretRetirementPending=true;
        Advance(catalog);E.SaveLocked(catalog);
        bool pendingCleanup=found->SecretRetirementPending&&!Retire(catalog,*found);
        auto result=List(catalog,owner,E.Capability(),native,verified);
        if(request.Operation==Action::Add&&found->State==Phase::Uncertain&&HasNativeReceipt(found->Evidence)&&
            found->Evidence==Submission::ReturnedSuccess)
            result.Notice="Native add returned success, but exact credential readback was not verified. The request remains uncertain.";
        if(pendingCleanup)result.Notice="Native removal succeeded; protected secret retirement remains pending. Use Reconcile to retry cleanup.";
        return result;
    }
};
// Typed UI selection carries the revision and epoch shown to the user. It never
// accepts credential text, HCS JSON or a native cookie as a display value.
inline Request RemoveSelection(Inventory const& view,PublicRow const& row)
{
    auto match=std::find_if(view.Rows.begin(),view.Rows.end(),[&](auto const& x){return x.Id==row.Id&&x.Epoch==row.Epoch;});
    if(match==view.Rows.end()||match->State!=Phase::Active)throw std::runtime_error("Refresh the CCG selection");
    return {Action::Remove,view.Revision,row.Id,row.Epoch};
}
// Shared by the real Windows wrapper and pure fixtures. No support/native/secret
// query may precede Manager's revision and selected-owner/record preflight.
inline Inventory ExecuteWithEffects(Effects& effects,Request const& request,AddInput const* input=nullptr)
{return Manager(effects).Execute(request,input);}
}
