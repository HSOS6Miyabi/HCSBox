// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCredentialGuard.h"
#include "HcsHostedSystemParentLease.h"
#include "HcsLayerStore.h"
#include <sddl.h>
#include <optional>
#include <cctype>
#include <string_view>
#include <bcrypt.h>
#include <array>
#include "HcsHostedCcgSharing.h"

namespace NanaBox::HostedCcg
{
using Json=nlohmann::json;
using ContainerCCG::PrivateJson;
using HostedSystems::ParentLease;
inline void Require(bool condition,char const* message){if(!condition)throw std::runtime_error(message);}
inline std::string ServiceId(std::string id)
{
    (void)ContainerCCG::HvSocketServiceGuid(id);
    if(id.size()==38)id=id.substr(1,36);
    std::transform(id.begin(),id.end(),id.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    Require(id!="00000000-0000-0000-0000-000000000000","CCG cannot reserve the wildcard service GUID");return id;
}
inline void WipeSocket(ContainerCCG::HvSocketService& socket)noexcept
{
    if(socket.BindSecurityDescriptor)ContainerCCG::WipeString(*socket.BindSecurityDescriptor);
    if(socket.ConnectSecurityDescriptor)ContainerCCG::WipeString(*socket.ConnectSecurityDescriptor);
}
struct PrivateSocket
{
    ContainerCCG::HvSocketService Value;
    explicit PrivateSocket(ContainerCCG::HvSocketService value):Value(std::move(value)){}
    PrivateSocket(PrivateSocket const&)=delete;PrivateSocket& operator=(PrivateSocket const&)=delete;
    PrivateSocket(PrivateSocket&& other)noexcept:Value(std::move(other.Value)){WipeSocket(other.Value);}
    ~PrivateSocket(){WipeSocket(Value);}
};
struct WipeInstanceSockets
{
    std::vector<ContainerCCG::Instance>& Values;
    ~WipeInstanceSockets(){for(auto& value:Values)if(value.HvSocketConfig)WipeSocket(*value.HvSocketConfig);}
};
inline PrivateJson SocketDocument(ContainerCCG::HvSocketService const& socket)
{
    PrivateJson value(Json::object());value.Value["ServiceId"]=ServiceId(socket.ServiceId);auto& config=value.Value["ServiceConfig"];config=Json::object();
    if(socket.BindSecurityDescriptor)config["BindSecurityDescriptor"]=*socket.BindSecurityDescriptor;
    if(socket.ConnectSecurityDescriptor)config["ConnectSecurityDescriptor"]=*socket.ConnectSecurityDescriptor;
    if(socket.AllowWildcardBinds)config["AllowWildcardBinds"]=*socket.AllowWildcardBinds;
    return value;
}
inline void ValidateReturnedSocket(ContainerCCG::HvSocketService const& socket)
{
    // Preserve the trusted HCS-returned policy exactly, including its wildcard
    // flag. This route accepts no user ACL/policy and never changes the host's
    // global wildcard-descriptor registry. The owned parent scopes the entry.
    (void)ServiceId(socket.ServiceId);
    for(auto const* descriptor:{&socket.BindSecurityDescriptor,&socket.ConnectSecurityDescriptor})if(*descriptor&&!(*descriptor)->empty())
    {
        Require((*descriptor)->size()<=65536&&(*descriptor)->find('\0')==std::string::npos,"Invalid native CCG service descriptor");
        struct Free{PSECURITY_DESCRIPTOR Value=nullptr;~Free(){if(Value){::SecureZeroMemory(Value,::GetSecurityDescriptorLength(Value));::LocalFree(Value);}}} parsed;
        struct Wide{std::wstring Value;~Wide(){if(!Value.empty())::SecureZeroMemory(Value.data(),Value.size()*sizeof(wchar_t));}} wide;
        auto const& source=**descriptor;int count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),nullptr,0);
        winrt::check_bool(count>0);wide.Value.resize(count);
        winrt::check_bool(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),wide.Value.data(),count)==count);
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(wide.Value.c_str(),SDDL_REVISION_1,&parsed.Value,nullptr));
    }
}
inline PrivateJson ModifyDocument(std::string const& id,bool remove,ContainerCCG::HvSocketService const* socket=nullptr)
{
    PrivateJson result(Json::object());result.Value["RequestType"]=remove?"Remove":"Update";
    result.Value["ResourcePath"]="VirtualMachine/Devices/HvSocket/HvSocketConfig/ServiceTable/"+ServiceId(id);
    if(!remove){Require(socket!=nullptr,"Missing sealed CCG service configuration");ValidateReturnedSocket(*socket);auto value=SocketDocument(*socket);result.Value["Settings"]=std::move(value.Value.at("ServiceConfig"));}
    return result;
}
struct NativeResult {std::uint32_t HResult=0;bool Settled=false;};
inline NativeResult ModifyParent(ParentLease& parent,PrivateJson const& document)
{
    parent.Check();struct Module{HMODULE Value=nullptr;~Module(){if(Value)::FreeLibrary(Value);}} module{::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)};
    if(!module.Value)winrt::throw_last_error();
    auto modify=reinterpret_cast<decltype(&::HcsModifyComputeSystem)>(::GetProcAddress(module.Value,"HcsModifyComputeSystem"));
    if(!modify)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
    ContainerCCG::Secret utf8(document.Value.dump());
    struct Wide{std::wstring Value;~Wide(){if(!Value.empty())::SecureZeroMemory(Value.data(),Value.size()*sizeof(wchar_t));}} wide;
    auto const& source=utf8.PrivateValue();int count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),nullptr,0);
    winrt::check_bool(count>0);wide.Value.resize(count);
    winrt::check_bool(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),wide.Value.data(),count)==count);
    HcsWorkflows::Operation operation;HcsWorkflows::Document response;
    struct Wipe{HcsWorkflows::Document& Value;~Wipe(){if(Value.Value)::SecureZeroMemory(Value.Value,::wcslen(Value.Value)*sizeof(wchar_t));}} wipe{response};
    auto hr=modify(parent.Handle(),operation.get(),wide.Value.c_str(),nullptr);
    if(FAILED(hr))return {static_cast<std::uint32_t>(hr),false};
    operation.MarkSubmitted();hr=operation.Wait(10000,response);
    if(FAILED(hr))return {static_cast<std::uint32_t>(hr),false};
    parent.Check();return {static_cast<std::uint32_t>(hr),true};
}
inline std::string PolicyDigest(ContainerCCG::HvSocketService const& socket)
{
    auto document=SocketDocument(socket);ContainerCCG::Secret wire(document.Value.dump());
    auto const& bytes=wire.PrivateValue();Require(bytes.size()<=ULONG_MAX,"CCG socket policy is too large");
    std::array<unsigned char,32> digest{};
    winrt::check_hresult(HRESULT_FROM_NT(::BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),static_cast<ULONG>(bytes.size()),digest.data(),static_cast<ULONG>(digest.size()))));
    static constexpr char hex[]="0123456789abcdef";std::string result;result.reserve(64);
    for(auto value:digest){result+=hex[value>>4];result+=hex[value&15];}return result;
}
class SocketStore
{
    HcsLayers::Store& Store;Json Value;
    static Json Empty(){return {{"Version",2},{"Revision",0},{"Services",Json::array()}};}
    static void Validate(Json const& value)
    {
        Require(value.is_object()&&value.size()==3&&HcsLayers::Unsigned(value.at("Version"))==2&&value.at("Services").is_array()&&value.at("Services").size()<=4096,"Invalid protected CCG socket catalog");
        (void)HcsLayers::Unsigned(value.at("Revision"));std::set<std::string> epochs;
        for(auto const& row:value.at("Services"))
        {
            Require(row.is_object()&&row.size()==15&&row.at("ChildMayHaveSubmitted").is_boolean(),"Invalid protected CCG socket receipt");
            for(auto key:{"ChildId","ChildEpoch","CcgEpoch","ConsumerLease"})(void)HcsContainers::Id(row.at(key));
            Require(epochs.emplace(row.at("ChildEpoch").get<std::string>()).second,"Duplicate CCG socket child epoch");
            Require(row.at("CcgId").is_string()&&row.at("OwnerSid").is_string(),"Invalid CCG socket owner");
            auto parent=HostedSystems::ParentIdentity::ReadProtected(row.at("Parent"));Require(parent.OwnerSid==row.at("OwnerSid").get<std::string>(),"CCG socket parent owner mismatch");
            auto service=row.at("ServiceId").get<std::string>();Require(service==ServiceId(service),"Noncanonical CCG socket identity");
            auto phase=row.at("Phase").get<std::string>(),action=row.at("Action").get<std::string>();
            Require(action=="Install"||action=="Remove"||action=="Cancel"||action=="Share","Invalid CCG socket receipt action");
            Require(phase=="Prepared"||phase=="MayHaveSubmitted"||phase=="Applied"||phase=="Installed"||phase=="Released"||phase=="Uncertain","Invalid CCG socket receipt phase");
            if(!row.at("NativeHResult").is_null())Require(HcsLayers::Unsigned(row.at("NativeHResult"))<=UINT32_MAX,"Invalid CCG socket native receipt");
            if(action!="Share"&&(phase=="Applied"||phase=="Installed"||(phase=="Released"&&action!="Cancel")))Require(row.at("NativeHResult")==0u,"Missing successful CCG socket settlement receipt");
            if(phase=="Prepared"||phase=="MayHaveSubmitted")Require(row.at("NativeHResult").is_null(),"Unsubmitted CCG socket phase has no native receipt");
            if(phase=="Installed")Require(action=="Install"||action=="Share","Installed CCG socket has the wrong receipt action");
            if(action=="Install"&&phase!="Installed")Require(row.at("ChildMayHaveSubmitted")==false,"An unfinished socket install cannot have returned to the child API");
            if(phase=="Released")Require(action=="Remove"||action=="Cancel","Released CCG socket has the wrong receipt action");
            if(action=="Cancel")Require(phase=="Released"&&row.at("ChildMayHaveSubmitted")==false&&row.at("NativeHResult").is_null(),"Invalid unsubmitted CCG cancellation proof");
            if(phase=="Installed")Require(row.at("ChildMayHaveSubmitted")==true,"Installed service did not publish its child-submission fence");
        }
        Sharing::Validate(value.at("Services"));
    }
    Json Read()
    {
        auto path=Store.RootPath()/L"ccg-hosted-sockets.json";
        if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES){if(::GetLastError()==ERROR_FILE_NOT_FOUND)return Empty();winrt::throw_last_error();}
        auto value=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        if(value.at("Version")==1u)
        {
            // Legacy receipts have no sealed-policy digest, so they are never shareable.
            for(auto& row:value.at("Services")){row["AnchorEpoch"]=row.at("ChildEpoch");row["PolicyDigest"]="";row["BindingReleased"]=row.at("Phase")=="Released";}
            value["Version"]=2;
        }
        Validate(value);return value;
    }
    void Save()
    {
        auto revision=HcsLayers::Unsigned(Value.at("Revision"));Require(revision!=UINT64_MAX,"CCG socket revision exhausted");Value["Revision"]=revision+1;Validate(Value);
        Store.WriteMetadata(Store.RootPath()/L"ccg-hosted-sockets.json",Value);Require(Read()==Value,"CCG socket publication is unverified");
    }
    Json& Consumer(Json const& item,ContainerCCG::Record const* credential=nullptr)
    {
        auto path=Store.RootPath()/L"ccg-consumers.json";auto consumers=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        Require(consumers.is_array(),"CCG consumer ledger unavailable");
        auto configuration=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
        // Return a durable metadata copy in this object's scratch owner.
        ConsumerValue=nullptr;
        for(auto const& row:consumers)if(row.at("ContainerId")==item.at("Id")&&row.at("ContainerEpoch")==item.at("Epoch"))
        {
            Require(ConsumerValue.is_null()&&row.at("OwnerSid")==item.at("OwnerSid")&&row.at("KernelId")==item.at("KernelId")&&row.at("NamespaceId")==configuration.NamespaceId,"CCG consumer identity changed");
            if(credential)Require(row.at("CcgId")==credential->Id&&row.at("CcgEpoch")==credential->Epoch,"CCG credential epoch changed");ConsumerValue=row;
        }
        Require(!ConsumerValue.is_null(),"Missing durable CCG consumer lease");return ConsumerValue;
    }
    Json ConsumerValue;
    void RetireUnsubmittedConsumer(Json const& row,Json const& item)
    {
        auto path=Store.RootPath()/L"ccg-consumers.json";auto values=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));Require(values.is_array(),"Invalid CCG consumer ledger");
        bool found=false;for(auto& value:values)if(value.at("Lease")==row.at("ConsumerLease"))
        {
            Require(!found&&value.at("ContainerId")==item.at("Id")&&value.at("ContainerEpoch")==item.at("Epoch")&&value.at("KernelId")==item.at("KernelId")&&
                value.at("OwnerSid")==item.at("OwnerSid")&&value.at("CcgId")==row.at("CcgId")&&value.at("CcgEpoch")==row.at("CcgEpoch"),"Unsubmitted consumer identity changed");
            Require((value.at("Phase")=="Intent"||value.at("Phase")=="Released")&&value.at("RuntimeId")=="","Unsubmitted consumer has conflicting native evidence");value["Phase"]="Released";found=true;
        }
        Require(found,"Unsubmitted consumer lease is missing");Store.WriteMetadata(path,values);
        Require(Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024))==values,"Unsubmitted consumer retirement is unverified");
    }
    void Change(Json& row,char const* action,ParentLease& parent,ContainerCCG::HvSocketService const* socket)
    {
        row["Action"]=action;row["Phase"]="Prepared";row["NativeHResult"]=nullptr;Save();
        auto document=ModifyDocument(row.at("ServiceId").get<std::string>(),std::string_view(action)=="Remove",socket);
        row["Phase"]="MayHaveSubmitted";Save();
        try
        {
            auto result=ModifyParent(parent,document);row["NativeHResult"]=result.HResult;
            if(!result.Settled||(result.HResult&0x80000000u)){row["Phase"]="Uncertain";Save();throw std::runtime_error("CCG parent service native settlement is unknown");}
            row["Phase"]="Applied";Save();row["Phase"]=std::string_view(action)=="Install"?"Installed":"Released";
            if(std::string_view(action)=="Install")row["ChildMayHaveSubmitted"]=true;else row["BindingReleased"]=true;Save();
        }
        catch(...){throw std::runtime_error("CCG parent service receipt requires inspection; no native retry is allowed");}
    }
public:
    explicit SocketStore(HcsLayers::Store& store):Store(store),Value(Read()){}
    std::string Diagnostic(std::string const& credential,std::string const& epoch,std::string const& owner)const
    {
        std::string result;
        for(auto const& row:Value.at("Services"))if(row.at("CcgId")==credential&&row.at("CcgEpoch")==epoch&&row.at("OwnerSid")==owner)
        {
            if(!result.empty())result+='\n';
            result+="Hosted parent service for child "+row.at("ChildId").get<std::string>()+": "+row.at("Action").get<std::string>()+" / "+row.at("Phase").get<std::string>()+"; native receipt: ";
            result+=row.at("Action")=="Share"?"shared acknowledged anchor (no native call)":row.at("NativeHResult").is_null()?"not returned":std::to_string(HcsLayers::Unsigned(row.at("NativeHResult")));
            if(row.at("Phase")!="Released")result+=". Recover or delete the exact owned child; unknown parent mutations are retained and never replayed on absence.";
        }
        return result;
    }
    bool ReleasedForConsumer(Json const& consumer,Json const& item)const
    {
        auto row=std::find_if(Value.at("Services").begin(),Value.at("Services").end(),[&](auto const& value){return value.at("ChildId")==item.at("Id")&&value.at("ChildEpoch")==item.at("Epoch");});
        Require(row!=Value.at("Services").end(),"Hosted CCG has no durable parent socket receipt");
        Require(row->at("OwnerSid")==item.at("OwnerSid")&&row->at("ConsumerLease")==consumer.at("Lease")&&
            row->at("CcgId")==consumer.at("CcgId")&&row->at("CcgEpoch")==consumer.at("CcgEpoch")&&consumer.at("OwnerSid")==item.at("OwnerSid")&&
            consumer.at("ContainerId")==item.at("Id")&&consumer.at("ContainerEpoch")==item.at("Epoch"),"Hosted CCG cleanup belongs to another consumer");
        return row->at("BindingReleased").get<bool>();
    }
    void Install(ParentLease& parent,Json const& item,ContainerCCG::Record const& credential,ContainerCCG::HvSocketService const& socket,Json const& parentCreation)
    {
        parent.Check();Require(credential.Link==ContainerCCG::Transport::HvSocket&&credential.OwnerSid==parent.Get().OwnerSid&&item.at("OwnerSid")==credential.OwnerSid,"Hosted CCG requires the owned HvSocket credential");
        ValidateReturnedSocket(socket);auto id=ServiceId(socket.ServiceId);auto digest=PolicyDigest(socket);auto consumer=Consumer(item,&credential);Require(consumer.at("Phase")=="Intent","CCG create consumer must be durably reserved first");
        Require(parentCreation.at("Parent")==parent.Get().Describe(),"Parent creation epoch changed");
        auto const& vm=parentCreation.at("CreationDocument").at("VirtualMachine");
        if(vm.contains("Devices")&&vm.at("Devices").contains("HvSocket"))
        {
            auto const& hv=vm.at("Devices").at("HvSocket");
            if(hv.contains("HvSocketConfig")&&hv.at("HvSocketConfig").contains("ServiceTable"))
                for(auto const& entry:hv.at("HvSocketConfig").at("ServiceTable").items())Require(ServiceId(entry.key())!=id,"CCG service collides with a parent creation service");
        }
        auto anchor=Sharing::FindInstalledAnchor(Value.at("Services"),parent.Get().Describe(),id,credential.Id,credential.Epoch,credential.OwnerSid,digest,item.at("Epoch").get<std::string>());
        if(anchor)
        {
            Value["Services"].push_back({{"ChildId",item.at("Id")},{"ChildEpoch",item.at("Epoch")},{"CcgId",credential.Id},{"CcgEpoch",credential.Epoch},
                {"ConsumerLease",consumer.at("Lease")},{"OwnerSid",credential.OwnerSid},{"Parent",parent.Get().Describe()},{"ServiceId",id},{"Action","Share"},{"Phase","Installed"},
                {"NativeHResult",nullptr},{"ChildMayHaveSubmitted",true},{"AnchorEpoch",*anchor},{"PolicyDigest",digest},{"BindingReleased",false}});
            // This is a durable reference to an ACKed anchor, never a synthetic native receipt.
            Save();parent.Check();return;
        }
        Value["Services"].push_back({{"ChildId",item.at("Id")},{"ChildEpoch",item.at("Epoch")},{"CcgId",credential.Id},{"CcgEpoch",credential.Epoch},
            {"ConsumerLease",consumer.at("Lease")},{"OwnerSid",credential.OwnerSid},{"Parent",parent.Get().Describe()},{"ServiceId",id},{"Action","Install"},{"Phase","Prepared"},{"NativeHResult",nullptr},{"ChildMayHaveSubmitted",false},{"AnchorEpoch",item.at("Epoch")},{"PolicyDigest",digest},{"BindingReleased",false}});
        auto& row=Value["Services"].back();Change(row,"Install",parent,&socket);
    }
    void ReleaseForChild(ParentLease& parent,Json const& item)
    {
        auto row=std::find_if(Value["Services"].begin(),Value["Services"].end(),[&](auto const& value){return value.at("ChildId")==item.at("Id")&&value.at("ChildEpoch")==item.at("Epoch");});
        if(row==Value["Services"].end())return;
        Require(row->at("OwnerSid")==item.at("OwnerSid")&&row->at("Parent")==parent.Get().Describe(),"CCG parent socket incarnation changed");
        if(row->at("BindingReleased")==true)
        {if(row->at("ChildMayHaveSubmitted")==false)RetireUnsubmittedConsumer(*row,item);return;}
        parent.Check();
        auto consumer=Consumer(item);Require(consumer.at("Lease")==row->at("ConsumerLease")&&consumer.at("CcgId")==row->at("CcgId")&&consumer.at("CcgEpoch")==row->at("CcgEpoch"),"CCG consumer receipt changed");
        bool noChildSubmission=row->at("ChildMayHaveSubmitted")==false;
        Require(noChildSubmission?(consumer.at("Phase")=="Intent"&&consumer.at("RuntimeId")==""):(consumer.at("Phase")=="Bound"&&consumer.at("RuntimeId")!=""),"Unknown child create outcome retains its CCG service");
        if(!noChildSubmission)(void)HcsContainers::Id(consumer.at("RuntimeId"));
        auto anchorEpoch=row->at("AnchorEpoch").get<std::string>();
        auto& services=Value["Services"];
        auto anchor=std::find_if(services.begin(),services.end(),[&](auto const& entry){return entry.at("ChildEpoch").template get<std::string>()==anchorEpoch;});
        Require(anchor!=services.end(),"CCG shared service anchor is missing");
        if(Sharing::OtherLiveReferences(services,*row))
        {
            Require(anchor->at("Phase")=="Installed"&&anchor->at("Action")=="Install"&&anchor->at("NativeHResult")==0u,"Unknown anchor cannot release a shared reference");
            (*row)["BindingReleased"]=true;Save();return;
        }
        if(row!=anchor)
        {
            Require(anchor->at("BindingReleased")==true,"CCG native anchor still has a live binding");
            // Last alias owns no native receipt. The original anchor is the sole mutation journal.
            if(anchor->at("Action")=="Remove"&&anchor->at("Phase")=="Applied")
            {(*anchor)["Phase"]="Released";(*anchor)["BindingReleased"]=true;Save();}
            else if(anchor->at("Phase")!="Released")
            {
                Require((anchor->at("Action")=="Install"&&anchor->at("Phase")=="Installed")||
                    (anchor->at("Action")=="Remove"&&anchor->at("Phase")=="Prepared"),"Unknown shared service removal cannot be replayed");
                Change(*anchor,"Remove",parent,nullptr);
            }
            (*row)["BindingReleased"]=true;Save();return;
        }

        if(row->at("Phase")=="Prepared"&&row->at("Action")=="Install")
        {
            Require(noChildSubmission,"Prepared service has conflicting child evidence");(*row)["Action"]="Cancel";(*row)["Phase"]="Released";(*row)["NativeHResult"]=nullptr;(*row)["BindingReleased"]=true;Save();RetireUnsubmittedConsumer(*row,item);return;
        }
        if(row->at("Phase")=="Applied")
        {
            if(row->at("Action")=="Remove"){(*row)["Phase"]="Released";(*row)["BindingReleased"]=true;Save();if(noChildSubmission)RetireUnsubmittedConsumer(*row,item);return;}
            // Applied/Install with the child fence still false proves that the
            // callback never returned and the child API was never submitted.
            if(noChildSubmission){Change(*row,"Remove",parent,nullptr);RetireUnsubmittedConsumer(*row,item);return;}
            (*row)["Phase"]="Installed";Save();
        }
        Require(row->at("Phase")=="Installed"||(row->at("Phase")=="Prepared"&&row->at("Action")=="Remove"),"Unknown parent service mutation cannot be retried on absence");
        Change(*row,"Remove",parent,nullptr);
        if(noChildSubmission)RetireUnsubmittedConsumer(*row,item);
    }
};
// Caller holds the exact ParentLease, store lock and freshly proven child
// absence. This hook is mandatory in normal Hosted Delete as well as CCG UI.
inline void ReleaseForChild(HcsLayers::Store& store,ParentLease& parent,Json const& item)
{SocketStore(store).ReleaseForChild(parent,item);}
}
