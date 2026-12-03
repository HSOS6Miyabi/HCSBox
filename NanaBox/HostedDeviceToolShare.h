// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostedDeviceToolPackage.h"
#include "HostedDeviceForwardingNative.h"
#include "HcsHostedSystemDependencies.h"

namespace NanaBox::HostedDeviceToolShare
{
struct PreparedTool{std::string Receipt,GuestPath;};
class Provider final:public HostedDeviceForwarding::ToolReference
{
    HcsLayers::Store& Store;HostedSystems::ParentLease& Parent;InstalledPackage Package;
    WcowGcsCapability::NativeEffects Gcs;
    std::filesystem::path Path(std::string const& receipt)const
    {(void)HcsContainers::Id(receipt);return Store.RootPath()/(L"wcow-tool."+std::wstring(winrt::to_hstring(receipt))+L".json");}
    Json Read(std::string const& receipt)const
    {
        auto p=Path(receipt);if(::GetFileAttributesW(p.c_str())==INVALID_FILE_ATTRIBUTES)
        {auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return nullptr;winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
        auto state=Json::parse(RuntimeStorage::ReadProtectedText(p,1024*1024));
        Require(state.is_object()&&state.size()==6&&state.at("Version")==1&&state.at("Identity").at("MountReceipt")==receipt&&
            state.at("Identity").at("Parent")==Parent.Get().Describe()&&state.at("Mapped").is_boolean());
        auto phase=state.at("Phase").get<std::string>(),consumer=state.at("Consumer").get<std::string>();
        bool mapped=state.at("Mapped").get<bool>(),idle=state.at("Pending").is_null();
        if(phase=="Reserving")Require(!mapped&&idle&&consumer=="Prepared");
        else if(phase=="Mapping")Require(!mapped&&(idle||state.at("Pending")=="VSMBAdd")&&consumer=="Prepared");
        else if(phase=="Ready")Require(mapped&&idle&&(consumer=="Prepared"||consumer=="Acquired"));
        else if(phase=="Removing")Require(mapped&&state.at("Pending")=="VSMBRemove"&&(consumer=="Prepared"||consumer=="Acquired"));
        else if(phase=="Dereferencing")Require(!mapped&&idle&&(consumer=="Prepared"||consumer=="Acquired"||consumer=="Releasing"));
        else Require(phase=="Released"&&!mapped&&idle&&consumer=="Released");
        return state;
    }
    void Save(std::string const& receipt,Json& before,Json next)
    {
        Require(Read(receipt)==before);Store.WriteMetadata(Path(receipt),next);Require(Read(receipt)==next);before=std::move(next);
    }
    void Validate(Json const& state)
    {
        Parent.Check();Package.Check();auto const& id=state.at("Identity");
        Require(id.at("Parent")==Parent.Get().Describe()&&id.at("Package")==Package.Proof());
        auto tool=HcsContainers::Id(id.at("ToolReceipt"));Require(id.at("ShareName")=="nbtool-"+tool);
        Require(id.at("GuestPath")=="\\\\?\\VMSMB\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\nbtool-"+tool+"\\"+Executable);
        if(state.at("Phase")=="Ready"||state.at("Phase")=="Mapping"||state.at("Phase")=="Removing")
        {
            auto refs=Json::parse(RuntimeStorage::ReadProtectedText(Store.RootPath()/L"wcow-tool-packages.json",4*1024*1024));
            Require(refs.at("Version")==1&&refs.at("Rows").is_array()&&refs.at("Rows").size()<=4096);unsigned count=0;
            for(auto const& row:refs.at("Rows"))if(row.at("ToolReceipt")==tool){Require(row.at("Identity")==id);++count;}
            Require(count==1);
        }
    }
    void Match(Json const& state,HostedDeviceForwarding::Admission const& a)
    {
        auto const& id=state.at("Identity");Require(id.at("Parent")==a.Parent&&id.at("Child")==a.Child&&id.at("Epoch")==a.Epoch&&
            id.at("MountReceipt")==a.Receipt&&id.at("ToolReceipt")==a.ToolReceipt&&id.at("GuestPath")==a.ToolGuestPath);
    }
    void PackageReference(Json const& identity,bool acquire)
    {
        auto path=Store.RootPath()/L"wcow-tool-packages.json";Json before={{"Version",1},{"Rows",Json::array()}};
        if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)before=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
        else{auto e=::GetLastError();if(e!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
        Require(before.is_object()&&before.size()==2&&before.at("Version")==1&&before.at("Rows").is_array()&&before.at("Rows").size()<=4096);
        auto next=before;auto& rows=next["Rows"];bool found=false;
        for(auto it=rows.begin();it!=rows.end();++it)if(it->at("ToolReceipt")==identity.at("ToolReceipt"))
        {Require(it->at("Identity")==identity);found=true;if(!acquire)rows.erase(it);break;}
        if(acquire&&!found){Require(rows.size()<4096);rows.push_back({{"ToolReceipt",identity.at("ToolReceipt")},{"Identity",identity}});}
        if(next!=before){Require(next.dump().size()<=4*1024*1024);Store.WriteMetadata(path,next);Require(Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024))==next);}
    }
    Json Request(Json const& identity,bool add)
    {
        Json settings={{"Name",identity.at("ShareName")}};
        if(add)
        {
            settings["Path"]=Package.HostDirectory();settings["AllowedFiles"]=Json::array({Package.HostExecutable()});
            settings["Options"]={{"ReadOnly",true},{"ShareRead",true},{"CacheIo",true},{"PseudoOplocks",true},
                {"NoDirectmap",true},{"TakeBackupPrivilege",true},{"RestrictFileAccess",true},{"SingleFileMapping",true}};
        }
        return {{"ResourcePath","VirtualMachine/Devices/VirtualSmb/Shares"},{"RequestType",add?"Add":"Remove"},{"Settings",settings}};
    }
    void Modify(Json const& request)
    {
        Parent.Check();(void)WcowGcsCapability::Admit(Gcs);Package.Check();
        WcowParentPublication::NativeMutationGate gate(Parent.Get().Instance.at("RuntimeId"));
        auto text=winrt::to_hstring(request.dump());HcsWorkflows::Operation operation;
        winrt::check_hresult(::HcsModifyComputeSystem(Parent.Handle(),operation.get(),text.c_str(),nullptr));operation.MarkSubmitted();
        HcsWorkflows::Document result;winrt::check_hresult(operation.Wait(30000,result));Parent.Check();Package.Check();
    }
    void Drop(std::string const& receipt,Json state)
    {
        Validate(state);Require(state.at("Pending").is_null());auto phase=state.at("Phase").get<std::string>();
        Require(phase=="Ready"||phase=="Reserving"||phase=="Mapping"||phase=="Dereferencing"||phase=="Released");
        if(phase=="Released")return;
        if(phase=="Ready")
        {
            Require(state.at("Mapped")==true);auto next=state;next["Phase"]="Removing";next["Pending"]="VSMBRemove";
            Save(receipt,state,next);Modify(Request(state.at("Identity"),false));
            next=state;next["Mapped"]=false;next["Pending"]=nullptr;next["Phase"]="Dereferencing";Save(receipt,state,next);
        }
        else Require(state.at("Mapped")==false);
        auto next=state;next["Phase"]="Dereferencing";next["Consumer"]="Releasing";Save(receipt,state,next);
        PackageReference(state.at("Identity"),false);next=state;next["Consumer"]="Released";next["Phase"]="Released";Save(receipt,state,next);
    }
public:
    Provider(HcsLayers::Store& store,HostedSystems::ParentLease& parent,std::function<Json()> creationReader)
        :Store(store),Parent(parent),Gcs(parent,std::move(creationReader)){}
    bool HasReceipt(std::string const& mountReceipt){return !Read(mountReceipt).is_null();}
    PreparedTool Prepare(std::string const& child,std::string const& epoch,std::string const& mountReceipt)
    {
        Parent.Check();(void)HcsContainers::Id(child);(void)HcsContainers::Id(epoch);(void)HcsContainers::Id(mountReceipt);
        auto dependencies=HostedSystems::Dependencies::Read(Store);auto const& dep=dependencies.Child(child);
        Require(dep.at("Parent")==Parent.Get().Describe()&&dep.at("ChildEpoch")==epoch&&dep.at("MountReceiptId")==mountReceipt&&dep.at("Phase")!="Released");
        Package.Check();(void)WcowGcsCapability::Admit(Gcs);auto state=Read(mountReceipt);
        if(state.is_null())
        {
            auto tool=HcsNamespaceIdentity::NewKernelId();Json identity={{"Parent",Parent.Get().Describe()},{"Child",child},{"Epoch",epoch},
                {"MountReceipt",mountReceipt},{"ToolReceipt",tool},{"Package",Package.Proof()},{"ShareName","nbtool-"+tool},
                {"GuestPath","\\\\?\\VMSMB\\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\\nbtool-"+tool+"\\"+Executable}};
            Save(mountReceipt,state,{{"Version",1},{"Identity",identity},{"Phase","Reserving"},{"Pending",nullptr},{"Mapped",false},{"Consumer","Prepared"}});
        }
        Validate(state);Require(state.at("Identity").at("Child")==child&&state.at("Identity").at("Epoch")==epoch&&state.at("Pending").is_null());
        if(state.at("Phase")=="Reserving")
        {PackageReference(state.at("Identity"),true);auto next=state;next["Phase"]="Mapping";Save(mountReceipt,state,next);}
        if(state.at("Phase")=="Mapping")
        {
            auto next=state;next["Pending"]="VSMBAdd";Save(mountReceipt,state,next);Modify(Request(state.at("Identity"),true));
            next=state;next["Pending"]=nullptr;next["Mapped"]=true;next["Phase"]="Ready";Save(mountReceipt,state,next);
        }
        Require(state.at("Phase")=="Ready"&&state.at("Mapped")==true);
        return {state.at("Identity").at("ToolReceipt"),state.at("Identity").at("GuestPath")};
    }
    void Check(HostedDeviceForwarding::Admission const& a)override
    {
        auto state=Read(a.Receipt);Validate(state);Match(state,a);
        Require(state.at("Phase")=="Ready"&&state.at("Mapped")==true&&state.at("Pending").is_null()&&
            (state.at("Consumer")=="Prepared"||state.at("Consumer")=="Acquired"));
    }
    void Acquire(HostedDeviceForwarding::Admission const& a)override
    {Check(a);auto state=Read(a.Receipt);if(state.at("Consumer")=="Acquired")return;auto next=state;next["Consumer"]="Acquired";Save(a.Receipt,state,next);}
    void Release(HostedDeviceForwarding::Admission const& a)override
    {
        auto state=Read(a.Receipt);Validate(state);Match(state,a);
        HostedDeviceForwarding::ProtectedJournal forwarding(Store);auto proof=forwarding.Read(a.Receipt);
        Require(proof.at("Identity")==HostedDeviceForwarding::Identity(a)&&proof.at("Applied")==0&&proof.at("Pending").is_null()&&
            (proof.at("Phase")=="Releasing"||proof.at("Phase")=="Released"));Drop(a.Receipt,state);
    }
    void CancelUnsubmitted(std::string const& child,std::string const& epoch,std::string const& mountReceipt,std::function<void()> requireChildAbsent)
    {
        Require(static_cast<bool>(requireChildAbsent));Parent.Check();requireChildAbsent();
        HostedDeviceForwarding::ProtectedJournal forwarding(Store);Require(forwarding.Read(mountReceipt).is_null());
        auto state=Read(mountReceipt);if(state.is_null())return;Validate(state);
        Require(state.at("Identity").at("Child")==child&&state.at("Identity").at("Epoch")==epoch);requireChildAbsent();Drop(mountReceipt,state);
    }
};
}
