// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerRegistryDevices.h"
#include "VirtualPciPreflight.h"
#include "HcsLayerStore.h"
#include <d3dkmthk.h>
#include <objbase.h>
#pragma comment(lib,"Ole32.lib")
#include <functional>
#include <map>

namespace NanaBox::ContainerDevices
{
using ContainerExtras::Json;
using ContainerExtras::Need;
inline char const* GpuClass(){return "5b45201d-f2f2-4f3b-85bb-30ff1f953599";}
inline std::vector<std::pair<std::string,std::string>> Classes()
{return ContainerExtras::OfficialDeviceClasses();}
inline void Cm(CONFIGRET status){if(status!=CR_SUCCESS)throw winrt::hresult_error(HRESULT_FROM_WIN32(::CM_MapCrToWin32Err(status,ERROR_GEN_FAILURE)));}
inline std::vector<std::wstring> Multi(std::vector<wchar_t> const& buffer)
{
    Need(buffer.size()>=2&&buffer.back()==0,"Malformed native string list");std::vector<std::wstring> out;std::size_t pos=0;
    while(pos<buffer.size()&&buffer[pos]){auto end=std::find(buffer.begin()+pos,buffer.end(),L'\0');Need(end!=buffer.end(),"Unterminated native string");out.emplace_back(buffer.data()+pos,static_cast<std::size_t>(end-(buffer.begin()+pos)));pos=static_cast<std::size_t>(end-buffer.begin())+1;}Need(pos<buffer.size(),"Missing native list terminator");return out;
}
inline std::vector<std::wstring> Interfaces(std::string const& classId)
{
    GUID id{};
    auto text=winrt::to_hstring("{"+ContainerExtras::DeviceClass(classId)+"}");
    winrt::check_hresult(::CLSIDFromString(text.c_str(),&id));
    for(unsigned attempt=0;attempt<3;++attempt){ULONG size=0;Cm(::CM_Get_Device_Interface_List_SizeW(&size,&id,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT));Need(size>=1&&size<=1048576,"Interface inventory exceeds its bound");std::vector<wchar_t> data((std::max)(size,2UL),0);auto status=::CM_Get_Device_Interface_ListW(&id,nullptr,data.data(),static_cast<ULONG>(data.size()),CM_GET_DEVICE_INTERFACE_LIST_PRESENT);if(status==CR_BUFFER_SMALL)continue;Cm(status);return Multi(data);}throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
}
inline std::vector<wchar_t> Property(DEVINST node,DEVPROPKEY const& key,DEVPROPTYPE expected,bool optional=false)
{
    DEVPROPTYPE type=0;ULONG bytes=0;auto status=::CM_Get_DevNode_PropertyW(node,&key,&type,nullptr,&bytes,0);
    if(optional&&(status==CR_NO_SUCH_VALUE||status==CR_NO_SUCH_DEVNODE))return {};
    Need(status==CR_BUFFER_SMALL&&type==expected&&bytes>=sizeof(wchar_t)&&bytes<=131072&&bytes%sizeof(wchar_t)==0,"Device property is unavailable or malformed");std::vector<wchar_t> data(bytes/sizeof(wchar_t),0);Cm(::CM_Get_DevNode_PropertyW(node,&key,&type,reinterpret_cast<PBYTE>(data.data()),&bytes,0));Need(type==expected&&bytes<=data.size()*sizeof(wchar_t)&&data.back()==0,"Device property changed while reading");return data;
}
inline std::uint32_t Wddm(std::wstring const& device)
{
    struct Module{HMODULE Value=nullptr;~Module(){if(Value)::FreeLibrary(Value);}} module{::LoadLibraryExW(L"gdi32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)};
    if(!module.Value)winrt::throw_last_error();auto open=reinterpret_cast<decltype(&::D3DKMTOpenAdapterFromDeviceName)>(::GetProcAddress(module.Value,"D3DKMTOpenAdapterFromDeviceName"));auto query=reinterpret_cast<decltype(&::D3DKMTQueryAdapterInfo)>(::GetProcAddress(module.Value,"D3DKMTQueryAdapterInfo"));auto close=reinterpret_cast<decltype(&::D3DKMTCloseAdapter)>(::GetProcAddress(module.Value,"D3DKMTCloseAdapter"));
    ContainerExtras::Supported(open&&query&&close,"Unsupported: the read-only WDDM query provider is unavailable");D3DKMT_OPENADAPTERFROMDEVICENAME request{};request.pDeviceName=device.c_str();ContainerExtras::Supported(open(&request)>=0,"Unsupported: GPU adapter identity cannot be queried");
    struct Adapter{D3DKMT_HANDLE Value;decltype(close) Close;~Adapter(){D3DKMT_CLOSEADAPTER request{};request.hAdapter=Value;(void)Close(&request);}} held{request.hAdapter,close};D3DKMT_DRIVERVERSION version{};D3DKMT_QUERYADAPTERINFO info{};info.hAdapter=request.hAdapter;info.Type=KMTQAITYPE_DRIVERVERSION;info.pPrivateDriverData=&version;info.PrivateDriverDataSize=sizeof(version);ContainerExtras::Supported(query(&info)>=0,"Unsupported: GPU WDDM version cannot be queried");return static_cast<std::uint32_t>(version);
}
inline Json CaptureClass(std::string const& requested)
{
    auto classId=ContainerExtras::DeviceClass(requested);Json rows=Json::array();
    for(auto const& path:Interfaces(classId))
    {
        auto identity=CaptureVirtualPciIdentity(winrt::to_string(path));ContainerExtras::Supported((identity.DevnodeStatus&DN_STARTED)!=0&&identity.ProblemCode==0,"Unsupported: a selected shared device is not started or has a problem");DEVINST node=0;auto wide=winrt::to_hstring(identity.PnpInstanceId);Cm(::CM_Locate_DevNodeW(&node,const_cast<PWSTR>(wide.c_str()),CM_LOCATE_DEVNODE_NORMAL));
        auto locations=Property(node,DEVPKEY_Device_LocationPaths,DEVPROP_TYPE_STRING_LIST,true);std::vector<std::string> paths;if(!locations.empty())for(auto const& item:Multi(locations))paths.push_back(winrt::to_string(item));
        auto driver=Property(node,DEVPKEY_Device_DriverVersion,DEVPROP_TYPE_STRING,true);auto service=Property(node,DEVPKEY_Device_Service,DEVPROP_TYPE_STRING,true);auto pdo=Property(node,DEVPKEY_Device_PDOName,DEVPROP_TYPE_STRING,true);auto name=Property(node,DEVPKEY_Device_FriendlyName,DEVPROP_TYPE_STRING,true);if(name.empty())name=Property(node,DEVPKEY_Device_DeviceDesc,DEVPROP_TYPE_STRING,true);
        Json row{{"ClassGuid",classId},{"InterfacePath",winrt::to_string(path)},{"PnpInstanceId",identity.PnpInstanceId},{"Status",identity.DevnodeStatus},{"Problem",identity.ProblemCode},{"LocationPaths",paths},{"DriverVersion",driver.empty()?std::string():winrt::to_string(driver.data())},{"Service",service.empty()?std::string():winrt::to_string(service.data())},{"PdoName",pdo.empty()?std::string():winrt::to_string(pdo.data())},{"Name",name.empty()?identity.PnpInstanceId:winrt::to_string(name.data())}};
        if(classId==GpuClass()){auto wddm=Wddm(path);ContainerExtras::Supported(wddm>=2500,"Unsupported: container GPU sharing requires WDDM 2.5 or later");row["WddmVersion"]=wddm;}rows.push_back(std::move(row));Need(rows.size()<=4096,"Device class exceeds its inventory bound");VerifyVirtualPciIdentity(identity);
    }
    std::sort(rows.begin(),rows.end(),[](auto const& a,auto const& b){return a.at("InterfacePath").template get<std::string>()<b.at("InterfacePath").template get<std::string>();});return rows;
}
struct Choice {ContainerExtras::Device Selection;std::string Label;Json Observation;};
inline void ValidateIdentity(Json const& row,std::optional<std::string> const& expectedClass={},std::optional<std::string> const& location={});
inline std::vector<Choice> ReadChoices()
{
    auto classes=Classes();
    std::vector<Choice> result;for(auto const& [id,label]:classes)
    {
        Json rows;try{rows=CaptureClass(id);}catch(...){continue;}if(rows.empty())continue;result.push_back({{ContainerExtras::DeviceKind::ClassGuid,id},label+" | all "+std::to_string(rows.size())+" present interfaces",rows});
        std::map<std::string,std::pair<std::string,Json>> locations;
        for(auto const& row:rows)for(auto const& path:row.at("LocationPaths")){auto location=path.get<std::string>();auto& entry=locations[ContainerExtras::Fold(location)];entry.first=location;if(entry.second.is_null())entry.second=Json::array();entry.second.push_back(row);}
        for(auto const& [key,entry]:locations){(void)key;try{std::set<std::pair<std::string,std::string>> identities;for(auto const& row:entry.second){ValidateIdentity(row,id,entry.first);identities.emplace(ContainerExtras::Fold(row.at("PnpInstanceId").get<std::string>()),ContainerExtras::Fold(row.at("PdoName").get<std::string>()));}Need(identities.size()==1,"Ambiguous device location");result.push_back({{ContainerExtras::DeviceKind::DeviceInstance,entry.first},label+" | "+entry.second.at(0).at("Name").get<std::string>()+" | "+entry.first,entry.second});}catch(...){/* Do not offer unbound or ambiguous instance selectors. */}}
        if(id==GpuClass())result.push_back({{ContainerExtras::DeviceKind::GpuMirror,{}},"Mirror all host GPUs | WDDM 2.5+ observed",rows});
    }Need(result.size()<=4096,"Too many device choices");return result;
}
struct Operations {std::function<Json(std::string const&)> QueryClass;std::function<std::vector<Choice>()> Choices;};
inline Operations NativeOperations(){return {CaptureClass,ReadChoices};}
inline Operations SnapshotOperations(std::vector<Choice> const& choices)
{return {[choices](std::string const& id){for(auto const& row:choices)if(row.Selection.Kind==ContainerExtras::DeviceKind::ClassGuid&&ContainerExtras::Guid(row.Selection.Identifier)==ContainerExtras::Guid(id))return row.Observation;throw std::invalid_argument("Refresh the selected device class inventory");},[choices](){return choices;}};}
// A device extension may expose only object targets proved to belong to the
// selected live devnodes. In particular it cannot become another route for
// forwarding arbitrary host named pipes, registry objects, or global IPC.
inline void CheckObjectSources(ContainerExtras::Settings const& settings,Json const& observation)
{
    std::set<std::string> deviceObjects;auto add=[&](Json const& row){auto path=ContainerExtras::Fold(row.value("PdoName",std::string()));if(!path.empty()&&path!="\\device\\namedpipe"&&path!="\\device\\afd"&&path!="\\device\\mup")deviceObjects.emplace(std::move(path));};
    for(auto const& group:observation.at("Classes"))for(auto const& row:group.at("Interfaces"))add(row);
    for(auto const& group:observation.at("Instances"))for(auto const& row:group.at("Interfaces"))add(row);
    auto source=[&](std::optional<std::string> const& path,bool local)
    {if(!path||path->empty())return;auto target=ContainerExtras::Fold(*path);if(local&&target.front()!='\\')return;for(auto const& selected:deviceObjects)if(target==selected||(target.size()>selected.size()&&target.compare(0,selected.size(),selected)==0&&target[selected.size()]=='\\'))return;throw winrt::hresult_access_denied(L"The object source is not a selected device PDO; arbitrary host IPC cannot be forwarded through a device extension.");};
    auto links=[&](std::optional<std::vector<ContainerNamespaces::ObjectSymlink>> const& list){if(!list)return;for(auto const& link:*list){bool local=link.scope&&*link.scope==ContainerNamespaces::ObjectSymlinkScope::Local;source(link.path,local);source(link.pathtoclone,false);}};
    std::function<void(ContainerNamespaces::ObjectDirectory const&)> directory;
    directory=[&](auto const& row){ContainerExtras::Supported(!row.shadow||*row.shadow==ContainerNamespaces::ObjectDirectoryShadow::False,"Unsupported: object-directory shadowing has no selected-device source binding");source(row.clonesd,false);links(row.symlink);if(row.objdir)for(auto const& child:*row.objdir)directory(child);};
    for(auto const& extension:settings.Extensions)if(extension.Components.ob){auto const& objects=*extension.Components.ob;ContainerExtras::Supported(!objects.shadow||*objects.shadow==ContainerNamespaces::ObjectDirectoryShadow::False,"Unsupported: whole object-namespace shadowing is not a selected-device grant");links(objects.symlink);if(objects.objdir)for(auto const& row:*objects.objdir)directory(row);}
}
inline void ValidateIdentity(Json const& row,std::optional<std::string> const& expectedClass,std::optional<std::string> const& location)
{
    Need(row.is_object(),"Invalid native device identity");auto id=ContainerExtras::DeviceClass(row.at("ClassGuid"));
    if(expectedClass)Need(id==ContainerExtras::DeviceClass(*expectedClass),"Native device observation belongs to a different interface class");
    (void)ContainerExtras::Text(row.at("InterfacePath"),32767);(void)ContainerExtras::Text(row.at("PnpInstanceId"),32767);
    auto status=ContainerExtras::Number(row.at("Status"),UINT32_MAX),problem=ContainerExtras::Number(row.at("Problem"),UINT32_MAX);
    ContainerExtras::Supported((status&DN_STARTED)!=0&&problem==0,"Unsupported: selected device identity is not started or has a problem");
    ContainerExtras::Array(row.at("LocationPaths"),128);
    if(location){bool found=false;for(auto const& path:row.at("LocationPaths"))found=found||ContainerExtras::Fold(ContainerExtras::Text(path,4096))==ContainerExtras::Fold(*location);Need(found,"Selected location does not belong to the observed devnode");auto pdo=ContainerExtras::Text(row.at("PdoName"),4096);Need(ContainerExtras::Fold(pdo).rfind("\\device\\",0)==0,"Selected location has no actual device PDO binding");}
    if(id==GpuClass())ContainerExtras::Supported(ContainerExtras::Number(row.at("WddmVersion"),UINT32_MAX)>=2500,"Unsupported: container GPU sharing requires WDDM 2.5 or later");
}
inline Json Capture(ContainerExtras::Settings const& settings,Operations const& ops=NativeOperations())
{
    Need(static_cast<bool>(ops.QueryClass)&&static_cast<bool>(ops.Choices),"Device inventory provider incomplete");(void)ContainerExtras::Describe(settings);ContainerExtras::RequireNativeNamespaceContract(settings);std::set<std::string> classes;Json instances=Json::array();std::optional<std::vector<Choice>> locationChoices;
    for(auto const& d:settings.Devices){if(d.Kind==ContainerExtras::DeviceKind::ClassGuid)classes.insert(ContainerExtras::DeviceClass(d.Identifier));else if(d.Kind==ContainerExtras::DeviceKind::GpuMirror)classes.insert(GpuClass());else{if(!locationChoices)locationChoices=ops.Choices();Json matches=Json::array();std::set<std::pair<std::string,std::string>> identities;for(auto const& choice:*locationChoices)if(choice.Selection.Kind==ContainerExtras::DeviceKind::DeviceInstance&&ContainerExtras::Fold(choice.Selection.Identifier)==ContainerExtras::Fold(d.Identifier)){ContainerExtras::Array(choice.Observation,4096);for(auto const& observation:choice.Observation){ValidateIdentity(observation,{},d.Identifier);identities.emplace(ContainerExtras::Fold(observation.at("PnpInstanceId").get<std::string>()),ContainerExtras::Fold(observation.at("PdoName").get<std::string>()));matches.push_back(observation);}}Need(!matches.empty()&&identities.size()==1,"Selected device location must resolve to one supported present PnP/PDO identity");instances.push_back({{"LocationPath",d.Identifier},{"Interfaces",matches}});}}
    auto add=[&](std::vector<ContainerExtras::Interface> const& rows){for(auto const& i:rows)classes.insert(ContainerExtras::DeviceClass(i.Id));};
    for(auto const& e:settings.Extensions){add(e.Trigger.Interfaces);for(auto const& c:e.Categories)add(c.Interfaces);for(auto const& i:e.Instances)add(i.Interfaces);}
    Json observations=Json::array();for(auto const& id:classes){auto rows=ops.QueryClass(id);Need(rows.is_array()&&!rows.empty(),"Selected device interface class has no present native interfaces");for(auto const& row:rows)ValidateIdentity(row,id);observations.push_back({{"ClassGuid",id},{"Interfaces",rows}});}Json result{{"Provider","CfgMgr32.ContainerSharedInterfaces"},{"Classes",observations},{"Instances",instances},{"HostDeviceMutated",false},{"NativeAcceptanceVerified",false}};Need(result.dump().size()<=2097152,"Device observation exceeds 2 MiB");CheckObjectSources(settings,result);return result;
}
struct Receipt
{
    std::string Consumer,Owner;Json Configuration,Observation;
    Json Describe()const{return {{"Version",1},{"Consumer",Consumer},{"Owner",Owner},{"Configuration",Configuration},{"Observation",Observation}};}
    static Receipt Parse(Json const& j){ContainerExtras::Fields(j,{"Version","Consumer","Owner","Configuration","Observation"});Need(ContainerExtras::Number(j.at("Version"),1)==1,"Invalid device receipt version");Receipt r{ContainerExtras::Guid(j.at("Consumer")),ContainerExtras::Text(j.at("Owner"),184),j.at("Configuration"),j.at("Observation")};Need(r.Configuration.is_object()&&r.Observation.is_object()&&r.Observation.at("Provider")=="CfgMgr32.ContainerSharedInterfaces","Invalid device receipt");return r;}
};
inline std::filesystem::path ReceiptPath(HcsLayers::Store const& store,std::string const& consumer)
{return store.RootPath()/(L"container-device-"+std::wstring(winrt::to_hstring(ContainerExtras::Guid(consumer)))+L".json");}
inline bool Requested(ContainerExtras::Settings const& s){return !s.Devices.empty()||!s.Extensions.empty();}
// One production body for protected persistence, identity capture and tests.
// Fake adapters may supply in-memory receipts and Capture(settings, fakeOps).
class Effects
{
public:
    virtual ~Effects()=default;
    virtual Json Read(std::string const& consumer)=0;
    virtual void Write(std::string const& consumer,Json const& receipt)=0;
    virtual Json Observe(ContainerExtras::Settings const& settings)=0;
};
class NativeEffects final:public Effects
{
    HcsLayers::Store& Store;
public:
    explicit NativeEffects(HcsLayers::Store& store):Store(store){}
    Json Read(std::string const& consumer)override
    {return Json::parse(RuntimeStorage::ReadProtectedText(ReceiptPath(Store,consumer),4*1024*1024));}
    void Write(std::string const& consumer,Json const& receipt)override
    {Store.WriteMetadata(ReceiptPath(Store,consumer),receipt);}
    Json Observe(ContainerExtras::Settings const& settings)override{return Capture(settings);}
};
inline void Authorize(Effects& effects,std::string const& consumer,std::string const& owner,Json const& configuration,ContainerExtras::Settings const& settings,std::optional<Json> const& expected={})
{
    if(!Requested(settings))return;
    Need(!owner.empty(),"Missing device authorization owner");
    Need(expected.has_value(),"Preview and explicitly select the current device inventory before applying it");
    auto observed=effects.Observe(settings);
    Need(*expected==observed,"The selected device inventory changed before authorization; refresh and select again");
    Receipt receipt{ContainerExtras::Guid(consumer),owner,configuration,std::move(observed)};
    (void)Receipt::Parse(receipt.Describe());
    effects.Write(receipt.Consumer,receipt.Describe());
    auto back=Receipt::Parse(effects.Read(receipt.Consumer));
    Need(back.Describe()==receipt.Describe(),"Device authorization receipt readback failed");
}
inline void Authorize(HcsLayers::Store& store,std::string const& consumer,std::string const& owner,Json const& configuration,ContainerExtras::Settings const& settings,std::optional<Json> const& expected={})
{NativeEffects effects(store);Authorize(effects,consumer,owner,configuration,settings,expected);}
class Prepared
{
    std::optional<Receipt> Bound;
    Json BoundSettings;
    void VerifyObservation(Json const& observation,std::string const& consumer,std::string const& owner,Json const& config,ContainerExtras::Settings const& settings)const
    {
        Need(Bound.has_value()&&Bound->Consumer==ContainerExtras::Guid(consumer)&&Bound->Owner==owner&&Bound->Configuration==config&&
            BoundSettings==ContainerExtras::Describe(settings)&&observation==Bound->Observation,
            "Device identity, authorization, configuration or driver changed before HCS submission");
    }
public:
    void Bind(Effects& effects,std::string const& consumer,std::string const& owner,Json const& config,ContainerExtras::Settings const& settings)
    {
        Bound.reset();BoundSettings=nullptr;
        if(!Requested(settings))return;
        auto receipt=Receipt::Parse(effects.Read(ContainerExtras::Guid(consumer)));
        Need(receipt.Consumer==ContainerExtras::Guid(consumer)&&receipt.Owner==owner&&receipt.Configuration==config,
            "Device authorization changed; explicitly apply the selected resources again");
        Need(effects.Observe(settings)==receipt.Observation,"Device inventory changed; explicitly select and apply resources again");
        BoundSettings=ContainerExtras::Describe(settings);Bound=std::move(receipt);
    }
    void Bind(HcsLayers::Store& store,std::string const& consumer,std::string const& owner,Json const& config,ContainerExtras::Settings const& settings)
    {NativeEffects effects(store);Bind(effects,consumer,owner,config,settings);}
    void Verify(Effects& effects,std::string const& consumer,std::string const& owner,Json const& config,ContainerExtras::Settings const& settings)const
    {
        if(!Requested(settings)){Need(!Bound.has_value(),"Device selection was removed after admission");return;}
        VerifyObservation(effects.Observe(settings),consumer,owner,config,settings);
    }
    void Verify(std::string const& consumer,std::string const& owner,Json const& config,ContainerExtras::Settings const& settings)const
    {
        if(!Requested(settings)){Need(!Bound.has_value(),"Device selection was removed after admission");return;}
        VerifyObservation(Capture(settings),consumer,owner,config,settings);
    }
};
}
