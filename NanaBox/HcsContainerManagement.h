// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCatalog.h"
#include "HcsNamespaceProfiles.h"
#include "HcsOwnedProcessManager.h"

namespace NanaBox::HcsContainers
{
inline std::string CallerSid()
{
    HostCpuGroups::RequireAdministrator();winrt::handle token;
    if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
    {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
    DWORD size=0;::GetTokenInformation(token.get(),TokenUser,nullptr,0,&size);
    if(!size||size>65536)throw winrt::hresult_access_denied();
    std::vector<BYTE> bytes(size);winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,bytes.data(),size,&size));
    PWSTR raw=nullptr;winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid,&raw));
    struct Free{PWSTR Value;~Free(){::LocalFree(Value);}} free{raw};return winrt::to_string(raw);
}
inline std::string NativeOwner(Json const& item)
{return "NanaBox.Container."+item.at("Id").get<std::string>()+"."+item.at("Epoch").get<std::string>();}

// Fixed system32 exports; scoped open/create never fall back to a global ID.
// Every existing-system operation verifies type + owner + runtime on the exact
// handle before use. A container registration can never select an owned VM.
class Native
{
    HMODULE Module=nullptr;
    decltype(&::HcsCloseComputeSystem) Close=nullptr;
    decltype(&::HcsGetComputeSystemProperties) Properties=nullptr;
    decltype(&::HcsStartComputeSystem) Start=nullptr;
    decltype(&::HcsShutDownComputeSystem) Stop=nullptr;
    decltype(&::HcsTerminateComputeSystem) Terminate=nullptr;
    template<class T>T Import(char const* name)
    {auto raw=::GetProcAddress(Module,name);if(!raw)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));return reinterpret_cast<T>(raw);}
    Json Query(HCS_SYSTEM handle)
    {
        HcsWorkflows::Operation operation;winrt::check_hresult(Properties(handle,operation.get(),L"{}"));operation.MarkSubmitted();
        HcsWorkflows::Document document;winrt::check_hresult(operation.Wait(10000,document));return document.Parse();
    }
    static void Verify(Json const& item,Json const& properties,bool requireEpoch)
    {
        if(!properties.is_object()||properties.value("SystemType",std::string())!="Container"||
            properties.value("Owner",std::string())!=NativeOwner(item))throw winrt::hresult_access_denied(L"The HCS object is not this owned container.");
        if(properties.contains("Id")&&properties.at("Id")!=item.at("KernelId"))throw winrt::hresult_access_denied();
        auto runtime=Id(properties.at("RuntimeId"));
        if(requireEpoch&&(item.at("RuntimeId")==""||item.at("RuntimeId")!=runtime))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The container runtime epoch has changed.");
    }
public:
    class System
    {
        Native* Api=nullptr;
    public:
        HCS_SYSTEM Handle=nullptr;
        explicit System(Native& api):Api(&api){}
        ~System(){if(Handle)Api->Close(Handle);}
        System(System const&)=delete;System& operator=(System const&)=delete;
    };
    Native()
    {
        HcsNamespaceApi::Instance().RequireScopedSupport();
        Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
        try
        {
            Close=Import<decltype(Close)>("HcsCloseComputeSystem");Properties=Import<decltype(Properties)>("HcsGetComputeSystemProperties");
            Start=Import<decltype(Start)>("HcsStartComputeSystem");Stop=Import<decltype(Stop)>("HcsShutDownComputeSystem");
            Terminate=Import<decltype(Terminate)>("HcsTerminateComputeSystem");
        }
        catch(...){::FreeLibrary(Module);Module=nullptr;throw;}
    }
    ~Native(){if(Module)::FreeLibrary(Module);}
    Native(Native const&)=delete;Native& operator=(Native const&)=delete;
    Json Open(Json const& item,System& system,bool requireEpoch=true)
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
        winrt::check_hresult(HcsNamespaceApi::Instance().Open(configuration.NamespaceId,item.at("KernelId").get<std::string>(),&system.Handle));
        auto properties=Query(system.Handle);Verify(item,properties,requireEpoch);return properties;
    }
    // Only a successful scoped enumeration proves absence. Errors, unsupported
    // exports and inaccessible objects are never translated into "stopped".
    Json Observe(Json const& item,bool requireEpoch=true)
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
        bool found=false;
        for(auto const& entry:HcsNamespaceApi::Instance().ReadInventory(configuration.NamespaceId))
        {
            if(!entry.is_object()||!entry.contains("Id"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            if(entry.at("Id")==item.at("KernelId")){if(found)throw winrt::hresult_access_denied();found=true;Verify(item,entry,requireEpoch);}
        }
        if(!found)return nullptr;
        System system(*this);return Open(item,system,requireEpoch);
    }
    Json Create(Json const& item,Json const& document)
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));System system(*this);HcsWorkflows::Operation operation;
        winrt::check_hresult(HcsNamespaceApi::Instance().Create(configuration.NamespaceId,item.at("KernelId").get<std::string>(),
            winrt::to_hstring(document.dump()).c_str(),operation.get(),&system.Handle));operation.MarkSubmitted();
        HcsWorkflows::Document result;winrt::check_hresult(operation.Wait(10000,result));
        auto properties=Query(system.Handle);Verify(item,properties,false);return properties;
    }
    Json Control(Json const& item,std::string const& action)
    {
        System system(*this);auto before=Open(item,system);auto state=before.value("State",std::string());
        if((action=="Start"&&state!="Created")||(action=="Stop"&&state!="Running")||
            (action=="Terminate"&&state!="Running"&&state!="Created"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        HcsWorkflows::Operation operation;
        auto status=action=="Start"?Start(system.Handle,operation.get(),nullptr):
            action=="Stop"?Stop(system.Handle,operation.get(),nullptr):Terminate(system.Handle,operation.get(),nullptr);
        winrt::check_hresult(status);operation.MarkSubmitted();HcsWorkflows::Document result;
        winrt::check_hresult(operation.Wait(10000,result));
        if(action=="Start")
        {
            auto after=Query(system.Handle);Verify(item,after,true);
            if(after.value("State",std::string())!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING));return after;
        }
        // HCS instances are ephemeral after shutdown. Do not open by a display
        // name or create a replacement when the old handle becomes closed.
        auto after=Observe(item);
        if(!after.is_null()&&after.value("State",std::string())!="Stopped")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING));return after;
    }
};

struct Resources
{
    std::vector<winrt::handle> Pins;
    Json NativeDocument;
    Resources(HcsLayers::Store& store,HcsLayers::Catalog const& layers,HcsContainerConfiguration const& configuration,
              Json const& item,bool requireLease)
    {
        auto nativeLayers=Json::array();auto resources=configuration.Resources();
        for(auto const& id:resources)
        {
            Json selected=nullptr;
            for(auto const& layer:layers.Snapshot().at("Layers"))if(layer.at("Id")==id)selected=layer;
            bool writable=id==configuration.WritableLayerId;
            if(selected.is_null()||selected.at("Phase")!="Ready"||selected.at("Kind")!=(writable?"Writable":"ReadOnly")||
                (writable&&(selected.at("Parents")!=Json(configuration.LayerIds)||
                    (selected.at("Operation")!="InitializeWritable"&&
                        (selected.at("Operation")!="DetachStorageFilter"||
                            FAILED(static_cast<HRESULT>(HcsLayers::Unsigned(selected.at("LastHResult")))))))))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Select ready immutable layers and their initialized writable container layer. A formatted scratch VHD is not a container layer.");
            bool own=false;
            for(auto const& reference:selected.at("References"))
            {
                own=own||reference==item.at("Id");
                if(writable&&reference!=item.at("Id"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The writable layer belongs to another consumer.");
            }
            if(requireLease&&!own)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Container resource ownership needs explicit recovery.");
            Pins.push_back(store.PinOwnedDirectory(store.ReadWitness(id)));
            if(!writable)nativeLayers.push_back({{"Id",id},{"Path",winrt::to_string(store.LayerPath(id).wstring())},{"PathType","AbsolutePath"}});
        }
        Json storage{{"Layers",nativeLayers},{"Path",winrt::to_string(store.LayerPath(configuration.WritableLayerId).wstring())}};
        Json container{{"Storage",storage},{"Memory",{{"SizeInMB",configuration.MemoryMB}}}};
        NativeDocument={{"SchemaVersion",{{"Major",2},{"Minor",1}}},{"Owner",NativeOwner(item)},
            {"ShouldTerminateOnLastHandleClosed",false},{"Container",container}};
    }
};
inline void References(HcsLayers::Store& store,HcsLayers::Catalog& layers,HcsContainerConfiguration const& configuration,
                       std::string const& consumer,bool acquire)
{
    for(auto const& id:configuration.Resources())
    {
        // An interrupted Delete can have durably released its leases already.
        // Never touch another consumer or require a now-unreferenced layer to
        // remain alive merely to complete the registration's tombstone.
        bool owned=false;
        for(auto const& layer:layers.Snapshot().at("Layers"))
            if(layer.at("Id")==id)for(auto const& reference:layer.at("References"))owned=owned||reference==consumer;
        if(acquire||owned)layers.Reference(id,consumer,acquire,HcsLayers::Unsigned(layers.Snapshot().at("Revision")));
    }
    store.Publish(layers);
}
inline void RequireNamespace(std::string const& id)
{
    HcsNamespaceProfiles profiles;auto state=profiles.Execute({{"Action","HcsNamespaceProfiles"}});bool found=false;
    for(auto const& profile:state.at("Profiles"))found=found||profile.at("Id")==id;
    if(!found)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"Select a registered HCS namespace profile.");
}
inline bool Confirmed(Json const& input)
{return input.contains("Confirmed")&&input.at("Confirmed").is_boolean()&&input.at("Confirmed").get<bool>();}
inline std::string LastIntent(Json const& item)
{
    auto const& journal=item.at("Journal");
    for(auto entry=journal.rbegin();entry!=journal.rend();++entry)
        if(entry->at("Action")!="Recover")return entry->at("Action").get<std::string>();
    return {};
}

// Stream handles belong to the management process, as in OwnedProcessManager.
// Bind returns an additional control-session epoch; commands from a closed or
// restarted controller cannot accidentally act on a newly opened session.
struct ProcessController
{
    std::string Epoch,ControlId;
    std::unique_ptr<HcsWorkflows::OwnedProcessManager> Manager;
};
inline std::map<std::string,ProcessController>& Controllers()
{static auto value=new std::map<std::string,ProcessController>;return *value;}
inline Json Process(Json const& input,Json const& item,Native& api,bool bind)
{
    if(item.at("Phase")!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    auto observed=api.Observe(item);
    if(observed.is_null()||observed.value("State",std::string())!="Running")
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    auto id=item.at("Id").get<std::string>();auto epoch=item.at("Epoch").get<std::string>();auto& controllers=Controllers();
    auto found=controllers.find(id);
    if(bind)
    {
        if(found!=controllers.end()&&found->second.Epoch!=epoch){controllers.erase(found);found=controllers.end();}
        if(found==controllers.end())
        {
            if(controllers.size()>=64)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_SESS));
            auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
            ProcessController controller;controller.Epoch=epoch;controller.ControlId=HcsNamespaceIdentity::NewKernelId();
            controller.Manager=std::make_unique<HcsWorkflows::OwnedProcessManager>(item.at("KernelId").get<std::string>(),
                item.at("RuntimeId").get<std::string>(),configuration.NamespaceId);
            found=controllers.emplace(id,std::move(controller)).first;
        }
        return {{"Version",1},{"Success",true},{"ControlSessionId",found->second.ControlId},{"RuntimeId",item.at("RuntimeId")},{"Epoch",epoch}};
    }
    if(found==controllers.end()||found->second.Epoch!=epoch||found->second.ControlId!=Id(input.at("ExpectedControlSession")))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The process controller closed or changed. Bind this container again.");
    auto request=HcsWorkflows::ParseProcessRequest(input.at("Request"));
    if(request.RuntimeId!=item.at("RuntimeId").get<std::string>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    return found->second.Manager->Execute(request);
}

// Same typed administrative entry point for resource-manager dispatch and
// native CLI callers. No arbitrary HCS IDs, host paths, owner strings, epochs,
// security descriptors, tokens or Additional JSON are accepted as authority.
inline Json Execute(Json const& input)
{
    if(!input.is_object()||input.dump().size()>65536||HcsLayers::Unsigned(input.at("Version"))!=1)throw winrt::hresult_invalid_argument();
    auto action=input.at("Action").get<std::string>();auto owner=CallerSid();
    if(action=="HcsContainerCapabilities")
    {
        Fields(input,{"Version","Action"});
        return {{"Version",1},{"Success",true},{"ProcessIsolatedWindows",true},{"RequiresPreparedManagedLayers",true},
            {"HostOperationVerified",false},{"ScopedHcs",HcsNamespaceApi::Instance().Capabilities()},{"ProcessControllerLifetime","ManagementProcess"},
            {"ArbitraryHostPaths",false},{"HostProcess",false},{"VirtualMachine",false}};
    }
    bool list=action=="HcsContainerList",registering=action=="HcsContainerRegister",status=action=="HcsContainerStatus";
    bool bind=action=="HcsContainerProcessBind",process=action=="HcsContainerProcess";
    bool create=action=="HcsContainerCreate",start=action=="HcsContainerStart",stop=action=="HcsContainerStop",
        terminate=action=="HcsContainerTerminate",remove=action=="HcsContainerDelete",recover=action=="HcsContainerRecover";
    if(list)Fields(input,{"Version","Action"});
    else if(registering)Fields(input,{"Version","Action","ExpectedRevision","Configuration","Confirmed"});
    else if(status||bind)Fields(input,{"Version","Action","Id","ExpectedEpoch"});
    else if(process)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","ExpectedControlSession","Request"});
    else if(recover)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","ExpectedOperationId","Confirmed"});
    else if(create||start||stop||terminate||remove)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","Confirmed"});
    else throw winrt::hresult_invalid_argument();
    HcsLayers::Store store;auto catalog=Catalog::Read(store);
    if(list)return {{"Version",1},{"Success",true},{"Catalog",catalog.Visible(owner)}};
    if(!status&&!bind&&!process)
    {
        catalog.RequireRevision(HcsLayers::Unsigned(input.at("ExpectedRevision")));
        if(!Confirmed(input))throw winrt::hresult_invalid_argument(L"Explicitly confirm the selected container operation and prepared host resources.");
    }
    if(registering)
    {
        auto configuration=HcsContainerConfiguration::Parse(input.at("Configuration"));RequireNamespace(configuration.NamespaceId);
        HcsNamespaceApi::Instance().RequireScopedSupport();auto layers=store.Read();auto& item=catalog.Register(configuration,owner);
        Resources pins(store,layers,configuration,item,false);auto nonce=catalog.Begin(item,"Register");catalog.Publish(store);
        HRESULT result=S_OK;
        try{References(store,layers,configuration,item.at("Id").get<std::string>(),true);}
        catch(...){result=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,result,"Registered");catalog.Publish(store);
        return {{"Version",1},{"Success",SUCCEEDED(result)},{"HResult",static_cast<std::uint32_t>(result)},{"Container",item},{"Revision",catalog.Revision()}};
    }
    auto& item=catalog.Find(Id(input.at("Id")),owner,Id(input.at("ExpectedEpoch")));
    if(item.at("Phase")=="Deleted")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    Native api;
    if(bind)
    {auto result=Process(input,item,api,true);result["Revision"]=catalog.Revision();return result;}
    if(process)
    {
        catalog.RequireRevision(HcsLayers::Unsigned(input.at("ExpectedRevision")));
        auto request=HcsWorkflows::ParseProcessRequest(input.at("Request"));
        auto found=Controllers().find(item.at("Id").get<std::string>());
        if(found==Controllers().end()||found->second.Epoch!=item.at("Epoch").get<std::string>()||
            found->second.ControlId!=Id(input.at("ExpectedControlSession"))||request.RuntimeId!=item.at("RuntimeId").get<std::string>())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(request.Action==HcsWorkflows::ProcessAction::List||request.Action==HcsWorkflows::ProcessAction::Read||request.Action==HcsWorkflows::ProcessAction::InspectExisting)
        {auto result=Process(input,item,api,false);result["Revision"]=catalog.Revision();return result;}
        // Preserve the submitted process operation before mutation. Recovery
        // observes the container; it never retries a process launch or input.
        if(item.at("Phase")!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        auto selected=item;auto nonce=catalog.Begin(item,"Process");catalog.Publish(store);HRESULT code=S_OK;Json result;
        try{result=Process(input,selected,api,false);}catch(...){code=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,code,"Running");catalog.Publish(store);
        if(FAILED(code))result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(code)}};
        result["Container"]=item;result["Revision"]=catalog.Revision();return result;
    }
    if(status)
    {
        auto observed=api.Observe(item,item.at("RuntimeId")!="");
        return {{"Version",1},{"Success",true},{"Container",item},{"Observation",observed},{"Revision",catalog.Revision()},
            {"RecoveryRequired",item.at("Phase")=="Pending"||item.at("Phase")=="Uncertain"||
                (observed.is_null()&&(item.at("Phase")=="Running"||item.at("Phase")=="Created"))}};
    }
    auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));RequireNamespace(configuration.NamespaceId);
    auto phase=item.at("Phase").get<std::string>();
    if(recover)
    {
        if((phase!="Pending"&&phase!="Uncertain"&&phase!="Running"&&phase!="Created"&&phase!="Stopped")||item.at("Journal").empty()||
            item.at("Journal").back().at("OperationId")!=Id(input.at("ExpectedOperationId")))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    else if(phase=="Pending"||phase=="Uncertain")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Inspect and explicitly recover the retained container operation first.");
    if((create&&phase!="Registered"&&phase!="Stopped")||(start&&phase!="Created")||
        (stop&&phase!="Running")||(terminate&&phase!="Running"&&phase!="Created")||(remove&&phase!="Registered"&&phase!="Stopped"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    auto layers=store.Read();
    // Finishing an explicitly selected interrupted Delete only releases this
    // registration's surviving references. Storage may have been reused or
    // removed after a prior successful release; it must not be reacquired.
    if(recover&&LastIntent(item)=="Delete")
    {
        auto nonce=catalog.Begin(item,"Recover");catalog.Publish(store);HRESULT code=S_OK;
        try
        {
            if(!api.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            References(store,layers,configuration,item.at("Id").get<std::string>(),false);
            Controllers().erase(item.at("Id").get<std::string>());
        }
        catch(...){code=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,code,"Deleted");catalog.Publish(store);
        return {{"Version",1},{"Success",SUCCEEDED(code)},{"HResult",static_cast<std::uint32_t>(code)},{"Container",item},{"Revision",catalog.Revision()}};
    }
    Resources pins(store,layers,configuration,item,!recover);
    std::string operation=recover?"Recover":create?"Create":start?"Start":stop?"Stop":terminate?"Terminate":"Delete";
    // Re-creation gets a new unguessable kernel name and epoch. The old scoped
    // object must be absent before publishing or submitting its replacement.
    if(create)
    {
        if(!api.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        item["KernelId"]=HcsNamespaceIdentity::NewKernelId();item["Epoch"]=HcsNamespaceIdentity::NewKernelId();item["RuntimeId"]="";
        // NativeOwner includes the newly published epoch.
        pins.NativeDocument["Owner"]=NativeOwner(item);
    }
    auto previousOperation=LastIntent(item);
    auto nonce=catalog.Begin(item,operation);catalog.Publish(store);HRESULT result=S_OK;std::string finalPhase;
    try
    {
        if(create)
        {
            auto observed=api.Create(item,pins.NativeDocument);item["RuntimeId"]=Id(observed.at("RuntimeId"));
            if(observed.value("State",std::string())!="Created")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));finalPhase="Created";
        }
        else if(start||stop||terminate)
        {
            (void)api.Control(item,operation);finalPhase=start?"Running":"Stopped";
            if(!start)Controllers().erase(item.at("Id").get<std::string>());
        }
        else if(remove)
        {
            if(!api.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A container must disappear from its scoped HCS inventory before deletion.");
            References(store,layers,configuration,item.at("Id").get<std::string>(),false);finalPhase="Deleted";
            Controllers().erase(item.at("Id").get<std::string>());
        }
        else
        {
            auto observed=api.Observe(item,item.at("RuntimeId")!="");
            // Repair only this consumer's durable references; never replay an
            // interrupted native create/start/stop/delete operation.
            References(store,layers,configuration,item.at("Id").get<std::string>(),true);
            if(observed.is_null())finalPhase=previousOperation=="Register"?"Registered":"Stopped";
            else
            {
                item["RuntimeId"]=Id(observed.at("RuntimeId"));auto state=observed.value("State",std::string());
                if(state!="Created"&&state!="Running"&&state!="Stopped")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));finalPhase=state;
            }
        }
    }
    catch(...){result=Mile::WinRT::ToHResultError().code();}
    catalog.Complete(item,nonce,result,finalPhase);catalog.Publish(store);
    return {{"Version",1},{"Success",SUCCEEDED(result)},{"HResult",static_cast<std::uint32_t>(result)},{"Container",item},{"Revision",catalog.Revision()}};
}
}
