// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostedDeviceForwardingNative.h"
#include "HcsHostedSystemDependencies.h"
namespace NanaBox::HostedDeviceForwarding
{
// Service-side host LocationPath resolution. No UI-controlled PnP/VF mapping.
inline std::string ResolveHostInstance(std::string const& location)
{
    Text(location,4096);ULONG length=0;DeviceLocation::Check(::CM_Get_Device_ID_List_SizeW(&length,nullptr,CM_GETIDLIST_FILTER_NONE));
    Require(length>1&&length<=1024*1024,"Host device inventory exceeds bound");std::vector<wchar_t> list(length);
    DeviceLocation::Check(::CM_Get_Device_ID_ListW(nullptr,list.data(),length,CM_GETIDLIST_FILTER_NONE));Require(list.back()==0,"Unterminated host device inventory");
    std::string found;
    for(size_t begin=0;begin+1<list.size()&&list[begin];)
    {
        size_t end=begin;while(end<list.size()&&list[end])++end;Require(end<list.size()&&end-begin<=4096,"Invalid host PnP instance ID");
        std::wstring instance(list.data()+begin,end-begin);begin=end+1;std::vector<std::wstring> paths;
        // Device classes without LocationPaths cannot match a PCI selector.
        try{paths=DeviceLocation::Paths(DeviceLocation::Locate(instance,true));}catch(std::runtime_error const&){continue;}
        for(auto const& path:paths)if(VirtualPciFold(winrt::to_string(path))==VirtualPciFold(location))
        {auto id=winrt::to_string(instance);Require(found.empty()||VirtualPciFold(found)==VirtualPciFold(id),"Host location resolves to multiple PnP instances");found=id;}
    }
    Require(!found.empty(),"Selected host location has no native PnP identity");return found;
}
class Provider
{
    HcsLayers::Store& Store;HostedSystems::ParentLease& Parent;
    Reservations Slots;NativeBackend Native;ProtectedJournal Journal;Executor Run;
    static std::string NewId(){GUID g{};winrt::check_hresult(::CoCreateGuid(&g));wchar_t t[40]{};::StringFromGUID2(g,t,40);return Guid(winrt::to_string(t));}
    void Dependency(Admission const& a)
    {
        Parent.Check();Require(Parent.Get().Describe()==a.Parent,"Exact parent changed");auto state=HostedSystems::Dependencies::Read(Store);auto const& child=state.Child(a.Child);
        Require(child.at("ChildEpoch")==a.Epoch&&child.at("Parent")==a.Parent&&child.at("MountReceiptId")==a.Receipt&&child.at("Phase")!="Released","Device forwarding has no exact retained child dependency");
    }
public:
    Provider(HcsLayers::Store& store,HostedSystems::ParentLease& parent,ToolReference& tool,std::function<Json()> creation)
        :Store(store),Parent(parent),Slots(store),Native(parent,Slots,tool,std::move(creation)),Journal(store),Run(Native,Journal){}
    Admission PrepareWithReceipt(Json const& selections,std::string const& child,std::string const& epoch,std::string const& receipt,
        std::string const& toolReceipt,std::string const& toolGuestPath,std::uint32_t negotiatedMinor)
    {
        Require(selections.is_array()&&!selections.empty()&&selections.size()<=32,"Expected explicit host devices");Admission a;a.Parent=Parent.Get().Describe();a.Child=child;a.Epoch=epoch;a.Receipt=receipt;a.ToolReceipt=toolReceipt;a.ToolGuestPath=toolGuestPath;a.SchemaMinor=negotiatedMinor;
        for(auto const& selection:selections)
        {
            Require(selection.is_object()&&selection.size()==2&&selection.at("Type")=="DeviceInstance","Unsupported: this provider forwards explicit VPCI instances; class sharing and GPU mirror need separate contracts");
            Device d;d.Selection=selection;d.HostInstance=ResolveHostInstance(selection.at("LocationPath"));d.Slot=NewId();d.Function=0;a.Devices.push_back(d);
        }
        (void)Identity(a);Dependency(a);return a;
    }
    bool HasReceipt(std::string const& id){return !Journal.Read(id).is_null();}
    Admission ReadAdmission(std::string const& id)
    {auto record=Journal.Read(id);auto a=ReadProtectedAdmission(record.at("Identity"));Require(a.Receipt==id,"Receipt mismatch");Dependency(a);return a;}
    Json Map(Admission const& a){Dependency(a);Run.Begin(a);return Run.Receipt(a);}
    Json ReadReceipt(Admission const& a){Dependency(a);return Run.Receipt(a);}
    void ResumeAcknowledged(Admission const& a){Dependency(a);Run.Resume(a);}
    void RecoverReadOnlyProbe(Admission const& a){Dependency(a);Run.RecoverProbe(a);}
    void Release(Admission const& a,std::function<void()> const& childAbsent)
    {Dependency(a);auto state=Journal.Read(a.Receipt);Require(state.at("Identity")==Identity(a),"Foreign forwarding receipt");if(state.at("Phase")=="Released"){Require(state.at("Pending").is_null()&&state.at("Applied")==0,"Invalid released forwarding state");return;}Run.Rollback(a,childAbsent);}
    Json Ledger(std::string const& id)
    {auto state=Journal.Read(id);Require(!state.is_null(),"Unknown forwarding receipt");return {{"Provider","WCOW.VPCI.DDA"},{"Receipt",id},{"Phase",state.at("Phase")},{"Pending",state.at("Pending")},{"Identity",state.at("Identity")},{"Applied",state.at("Applied")},{"GuestAssignments",state.at("Guest")},{"SharedGpu",false},{"AuthorNativeTested",false}};}
};
// Public diagnostic projection of protected journals. No guest/host operation
// runs while listing receipts, including uncertain and released old mappings.
inline Json ReadChildLedger(HcsLayers::Store& store,Json const& item)
{
    auto child=Guid(item.at("Id")),epoch=Guid(item.at("Epoch"));Json rows=Json::array();ProtectedJournal journal(store);
    constexpr wchar_t prefix[]=L"wcow-device.";constexpr wchar_t suffix[]=L".json";
    for(auto const& file:std::filesystem::directory_iterator(store.RootPath()))
    {
        auto name=file.path().filename().wstring();std::wstring head(prefix),tail(suffix);
        if(name.size()!=head.size()+36+tail.size()||name.rfind(head,0)!=0||name.compare(name.size()-tail.size(),tail.size(),tail)!=0)continue;
        auto receipt=winrt::to_string(name.substr(head.size(),36));Require(Guid(receipt)==receipt,"Invalid forwarding ledger filename");auto state=journal.Read(receipt);
        auto a=ReadProtectedAdmission(state.at("Identity"));if(a.Child!=child||a.Epoch!=epoch)continue;
        Require(a.Parent.at("OwnerSid")==item.at("OwnerSid"),"Forwarding ledger belongs to another owner");Require(rows.size()<64,"Too many retained forwarding receipts for this child epoch");
        rows.push_back({{"Provider","WCOW.VPCI.DDA"},{"Receipt",receipt},{"Phase",state.at("Phase")},{"Pending",state.at("Pending")},
            {"Identity",state.at("Identity")},{"Applied",state.at("Applied")},{"GuestAssignments",state.at("Guest")},{"SharedGpu",false}});
        Require(rows.dump().size()<=4*1024*1024,"Forwarding diagnostic response exceeds bound");
    }
    return rows;
}

}
