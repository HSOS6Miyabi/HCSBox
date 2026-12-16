// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedContainerNative.h"
#include "HcsContainerCredentialResume.h"
#include "HcsLayerBaseOSGuard.h"
#include "HcsContainerCatalog.h"
#include "HcsContainerRecoveryEvidence.h"
#include "HcsContainerOptionsNative.h"
#include "HcsContainerMappedResourcesNative.h"
#include "HcsContainerDeviceSelection.h"
#include "HostedDeviceForwardingProvider.h"
#include "HcnContainerMembershipStore.h"
#include "HcsContainerCredentialGuard.h"
#include "HcsNamespaceProfiles.h"
#include "HcsOwnedProcessManager.h"
#include <functional>

namespace NanaBox::HcsContainers
{
inline std::string CallerSid()
{
    ContainerOptions::EnsureNativeMappingPathComparer();HostCpuGroups::RequireAdministrator();winrt::handle token;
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

// Hosted selections use the distinct VPCI/guest-location provider. They must
// not pass through process-sharing present-interface/WDDM admission: a correctly
// prepared DDA function can be detached or disabled on the host.
inline void RequireHostedDeviceProvider(HcsContainerConfiguration const& configuration)
{
    if(!configuration.IsHosted())return;
    ContainerExtras::Supported(configuration.Options.Extras.Extensions.empty(),"Unsupported: hosted device namespace extensions need a verified guest namespace provider");
    for(auto const& device:configuration.Options.Extras.Devices)
        ContainerExtras::Supported(device.Kind==ContainerExtras::DeviceKind::DeviceInstance,
            "Unsupported: this hosted provider forwards explicit externally prepared PCI instances; class sharing and GPU mirror need separate guest providers");
}
inline Json WithForwardingLedger(Json result,HcsLayers::Store& store,Json const& item)
{
    auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
    result["HostedDeviceForwarding"]=configuration.IsHosted()?HostedDeviceForwarding::ReadChildLedger(store,item):Json::array();
    return result;
}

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
    static ContainerCCG::PrivateJson WaitPrivate(HcsWorkflows::Operation& operation)
    {
        HcsWorkflows::Document raw;
        struct Wipe
        {
            HcsWorkflows::Document& D;
            ~Wipe(){if(D.Value)::SecureZeroMemory(D.Value,::wcslen(D.Value)*sizeof(wchar_t));}
        } wipe{raw};
        winrt::check_hresult(operation.Wait(10000,raw));
        if(!raw.Value)throw winrt::hresult_error(E_FAIL,L"The private HCS response was empty.");
        auto length=::wcsnlen_s(raw.Value,8*1024*1024+1);
        if(length>8*1024*1024)throw winrt::hresult_error(E_FAIL,L"The private HCS response exceeded its bound.");
        ContainerCCG::Secret utf8(winrt::to_string(std::wstring_view(raw.Value,length)));
        ContainerCCG::PrivateJson value(Json::parse(utf8.PrivateValue(),nullptr,false));
        if(value.Value.is_discarded())throw winrt::hresult_error(E_FAIL,L"The private HCS response was invalid.");
        return value;
    }
    static Json PublicIdentity(Json const& value)
    {
        // Schema whitelist only. Reflected CCG state, diagnostics and every
        // unrecognized HCS property remain in the wiping private owner.
        if(value.value("SystemType",std::string())!="Container")throw winrt::hresult_access_denied();
        auto const& owner=value.at("Owner").get_ref<std::string const&>();std::string const prefix="NanaBox.Container.";
        if(owner.rfind(prefix,0)!=0)throw winrt::hresult_access_denied();
        auto split=owner.find('.',prefix.size());if(split==owner.npos)throw winrt::hresult_access_denied();
        (void)Id(owner.substr(prefix.size(),split-prefix.size()));(void)Id(owner.substr(split+1));
        auto runtime=Id(value.at("RuntimeId"));auto state=value.at("State").get<std::string>();
        if(state!="Created"&&state!="Running"&&state!="Stopped")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        Json result{{"SystemType","Container"},{"Owner",owner},{"RuntimeId",runtime},{"State",state}};
        if(value.contains("Id"))result["Id"]=Id(value.at("Id"));
        return result;
    }
    Json Query(HCS_SYSTEM handle)
    {
        HcsWorkflows::Operation operation;winrt::check_hresult(Properties(handle,operation.get(),L"{}"));operation.MarkSubmitted();
        auto privateResponse=WaitPrivate(operation);return PublicIdentity(privateResponse.Value);
    }
    ContainerCCG::PrivateJson PrivateInventory(std::string const& namespaceId)
    {
        HcsWorkflows::Operation operation;winrt::check_hresult(HcsNamespaceApi::Instance().Enumerate(namespaceId,L"{}",operation.get()));operation.MarkSubmitted();
        auto inventory=WaitPrivate(operation);
        if(!inventory.Value.is_array()||inventory.Value.size()>4096)throw winrt::hresult_error(E_FAIL,L"The private HCS inventory was invalid.");
        return inventory;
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
        auto properties=Query(system.Handle);Verify(item,properties,requireEpoch);
        properties["ObservedHcsNamespaceId"]=configuration.NamespaceId;return properties;
    }
    // Only a successful scoped enumeration proves absence. Errors, unsupported
    // exports and inaccessible objects are never translated into "stopped".
    Json Observe(Json const& item,bool requireEpoch=true)
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
        bool found=false;
        auto inventory=PrivateInventory(configuration.NamespaceId);
        auto const& expected=item.at("KernelId").get_ref<std::string const&>();
        for(auto const& entry:inventory.Value)
        {
            if(!entry.is_object()||!entry.contains("Id")||!entry.at("Id").is_string())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            auto match=RecoveryEvidence::CompareId(expected,entry.at("Id").get_ref<std::string const&>());
            if(match==RecoveryEvidence::InventoryId::Invalid)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
            if(match==RecoveryEvidence::InventoryId::Ambiguous)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if(match==RecoveryEvidence::InventoryId::Exact)
            {if(found)throw winrt::hresult_access_denied();found=true;Verify(item,entry,requireEpoch);}
        }
        if(!found)return nullptr;
        System system(*this);return Open(item,system,requireEpoch);
    }
    Json Create(Json const& item,Json const& document,std::function<void(Json const&)> const& verifyMapping={})
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));System system(*this);HcsWorkflows::Operation operation;
        if(configuration.IsHosted()!=document.contains("HostedSystem"))throw winrt::hresult_invalid_argument();
        winrt::check_hresult(HcsNamespaceApi::Instance().Create(configuration.NamespaceId,item.at("KernelId").get<std::string>(),
            winrt::to_hstring(document.dump()).c_str(),operation.get(),&system.Handle));operation.MarkSubmitted();
        HcsWorkflows::Document result;winrt::check_hresult(operation.Wait(10000,result));
        auto properties=Query(system.Handle);Verify(item,properties,false);properties["ObservedHcsNamespaceId"]=configuration.NamespaceId;
        if(verifyMapping)verifyMapping(properties); // exact native handle stays pinned through HCN readback
        return properties;
    }
    // Private credentialed creation boundary. Native error documents are never
    // parsed, exposed or logged, and all wire/result buffers are wiped.
    Json CreateCredentialed(Json const& item,Json const& document,std::function<void(Json const&)> const& verifyMapping={})
    {
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));System system(*this);HcsWorkflows::Operation operation;
        if(configuration.IsHosted()!=document.contains("HostedSystem"))throw winrt::hresult_invalid_argument();
        struct Wire
        {
            std::string Utf8;std::wstring Utf16;
            ~Wire(){if(!Utf8.empty())::SecureZeroMemory(&Utf8[0],Utf8.size());if(!Utf16.empty())::SecureZeroMemory(&Utf16[0],Utf16.size()*sizeof(wchar_t));}
        } wire;
        wire.Utf8=document.dump();
        int count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,wire.Utf8.data(),static_cast<int>(wire.Utf8.size()),nullptr,0);
        winrt::check_bool(count>0);wire.Utf16.resize(count);
        winrt::check_bool(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,wire.Utf8.data(),static_cast<int>(wire.Utf8.size()),wire.Utf16.data(),count)==count);
        HcsWorkflows::Document result;
        struct Wipe
        {
            HcsWorkflows::Document& D;
            ~Wipe(){if(D.Value)::SecureZeroMemory(D.Value,::wcslen(D.Value)*sizeof(wchar_t));}
        } wipe{result};
        try
        {
            winrt::check_hresult(HcsNamespaceApi::Instance().Create(configuration.NamespaceId,item.at("KernelId").get<std::string>(),
                wire.Utf16.c_str(),operation.get(),&system.Handle));operation.MarkSubmitted();
            winrt::check_hresult(operation.Wait(10000,result));
            ContainerCCG::PrivateJson properties(Query(system.Handle));Verify(item,properties.Value,false);
            properties.Value["ObservedHcsNamespaceId"]=configuration.NamespaceId;
            if(verifyMapping)verifyMapping(properties.Value); // private owner + exact handle remain alive
            return PublicIdentity(properties.Value);
        }
        catch(...){throw winrt::hresult_error(E_FAIL,L"Credentialed container creation could not be verified.");}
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

inline std::vector<std::string> ContainerNativeIds(HcsLayers::Store& store,Json const& item)
{return ::NanaBox::HcnNamespaceContainers::MembershipStore(store).ProviderContainerIds(item);}
struct Resources
{
    std::vector<winrt::handle> Pins;
    std::unique_ptr<WcowSandbox::Pins> SandboxPins;
    Json NativeDocument;
    std::shared_ptr<ContainerOptions::AdmittedMappings> MappingPins;
    void BeforeSubmit(HcsLayers::Store& store,HcsContainerConfiguration const& configuration,Json const& item)
    {
        // Re-probe public providers immediately before submission. Never retain
        // an identity-probe pipe connection as a false lifetime pin.
        ContainerOptions::NativeMappingAuthority authority(store,item.at("OwnerSid").get<std::string>());
        auto fresh=std::make_shared<ContainerOptions::AdmittedMappings>(configuration.Options.Mappings,authority);
        ContainerOptions::RetainMappings(item,fresh);MappingPins=std::move(fresh);
    }
    ContainerDevices::Prepared DeviceSelection;
    Resources(HcsLayers::Store& store,HcsLayers::Catalog const& layers,HcsContainerConfiguration const& configuration,
              Json const& item,bool requireLease,bool admitMappings=true,bool creating=false)
    {
        RequireHostedDeviceProvider(configuration);
        if(creating&&configuration.IsHosted()&&item.at("Phase")=="Registered")
            HostedSystems::RequireNoUnreleasedDependency(store,item);
        if(creating&&!configuration.IsHosted())DeviceSelection.Bind(store,item.at("Id").get<std::string>(),item.at("OwnerSid").get<std::string>(),configuration.Describe(),configuration.Options.Extras);
        ContainerOptions::ValidateNetworkingResources(store,configuration.Options,item.at("Id").get<std::string>(),item.at("OwnerSid").get<std::string>(),requireLease,ContainerNativeIds(store,item));
        ContainerOptions::NativeMappingAuthority mappingAuthority(store,item.at("OwnerSid").get<std::string>());
        MappingPins=std::make_shared<ContainerOptions::AdmittedMappings>(admitMappings?configuration.Options.Mappings:ContainerOptions::MappedResources{},mappingAuthority);
        auto nativeLayers=Json::array();auto resources=configuration.Resources();
        for(auto const& id:resources)
        {
            Json selected=nullptr;
            for(auto const& layer:layers.Snapshot().at("Layers"))if(layer.at("Id")==id)selected=layer;
            bool writable=id==configuration.WritableLayerId;
            if(writable)HcsLayers::RequireBaseOSUnreferenced(store,id,false);
            else HcsLayers::RequireBaseOSLayerReadable(store,id);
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
        Json container{{"Memory",{{"SizeInMB",configuration.MemoryMB}}}};
        if(configuration.IsHosted())
        {
            auto proof=WcowSandbox::ReadProof(store,configuration.SandboxId);
            if(proof.Parents!=configuration.LayerIds)throw winrt::hresult_access_denied();
            SandboxPins=std::make_unique<WcowSandbox::Pins>(store,proof);
        }
        else container["Storage"]={{"Layers",nativeLayers},{"Path",winrt::to_string(store.LayerPath(configuration.WritableLayerId).wstring())}};
        auto options=ContainerOptions::Native(configuration.Options);
        for(auto const& [key,value]:options.items())container[key]=value;
        for(auto const& [key,value]:MappingPins->Native.items())container[key]=value;
        NativeDocument={{"SchemaVersion",{{"Major",2},{"Minor",ContainerExtras::SchemaMinor(configuration.Options.Extras)}}},{"Owner",NativeOwner(item)},
            {"ShouldTerminateOnLastHandleClosed",false},{"Container",container}};
    }
};
inline void References(HcsLayers::Store& store,HcsContainerConfiguration const& configuration,
                       std::string const& consumer,bool acquire,std::string const& owner,std::vector<std::string> const& allowedContainers)
{
    // Read under the existing exclusive store lock, after any hosted provider
    // publishes its cleanup. Resources' earlier admission snapshot may still
    // contain mount receipts that were durably removed.
    auto layers=store.Read();
    auto const revision=HcsLayers::Unsigned(layers.Snapshot().at("Revision"));
    for(auto const& id:configuration.Resources())
    {
        // An interrupted Delete can have durably released its leases already.
        // Never touch another consumer or require a now-unreferenced layer to
        // remain alive merely to complete the registration's tombstone.
        bool owned=false;
        for(auto const& layer:layers.Snapshot().at("Layers"))
            if(layer.at("Id")==id)for(auto const& reference:layer.at("References"))
            {
                owned=owned||reference==consumer;
                if(acquire&&id==configuration.WritableLayerId&&reference!=consumer)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The writable layer belongs to another consumer.");
            }
        if(acquire||owned)layers.Reference(id,consumer,acquire,HcsLayers::Unsigned(layers.Snapshot().at("Revision")));
    }
    if(HcsLayers::Unsigned(layers.Snapshot().at("Revision"))!=revision)store.Publish(layers);
    if(configuration.IsHosted())
    {
        auto record=WcowSandbox::Read(store,configuration.SandboxId);
        bool own=!record.is_null()&&!record.at("References").empty()&&
            Id(record.at("References").at(0))==consumer;
        // Delete has already established exact child absence and settled its
        // providers. A later sandbox owner or deletion must not prevent the
        // old registration from recording its tombstone. Open/pin only when
        // this call would acquire or release an actual reference.
        if(acquire||own)
        {
            auto proof=WcowSandbox::ReadProof(store,configuration.SandboxId);
            bool mappedOwn=false;
            if(acquire&&!record.at("References").empty()&&!own)
            {
                auto dependencies=HostedSystems::Dependencies::Read(store);
                for(auto const& child:dependencies.Snapshot().at("Children"))
                    mappedOwn=mappedOwn||(child.at("ChildId")==consumer&&child.at("Phase")!="Released"&&
                        child.at("MountReceiptId")==record.at("References").at(0));
            }
            if(!mappedOwn)WcowSandbox::Reference(store,proof,consumer,acquire);
        }
    }
    ContainerOptions::UpdateNetworkingLease(store,configuration.Options,consumer,owner,acquire,allowedContainers);
}
inline void RequireNamespace(std::string const& id)
{
    if(id.empty())return; // canonical Scope.Global; never an error fallback
    HcsNamespaceProfiles profiles;auto state=profiles.Execute({{"Action","HcsNamespaceProfiles"}});bool found=false;
    for(auto const& profile:state.at("Profiles"))found=found||profile.at("Id")==id;
    if(!found)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"Select a registered HCS namespace profile.");
}
inline bool Confirmed(Json const& input)
{return input.contains("Confirmed")&&input.at("Confirmed").is_boolean()&&input.at("Confirmed").get<bool>();}
inline Json const* LastOriginalIntent(Json const& item)
{
    auto const& journal=item.at("Journal");
    for(auto entry=journal.rbegin();entry!=journal.rend();++entry)
        if(entry->at("Action")!="Recover")return &*entry;
    return nullptr;
}
inline std::string LastIntent(Json const& item)
{
    auto original=LastOriginalIntent(item);
    return original?original->at("Action").get<std::string>():std::string();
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
    if(!input.is_object()||input.dump().size()>4*1024*1024||HcsLayers::Unsigned(input.at("Version"))!=1)throw winrt::hresult_invalid_argument();
    auto action=input.at("Action").get<std::string>();auto owner=CallerSid();
    if(action=="HcsContainerDevicePreview")
    {
        Fields(input,{"Version","Action","Settings"});auto settings=ContainerExtras::Parse(input.at("Settings"));
        return {{"Version",1},{"Success",true},{"OwnerSid",owner},{"Inventory",ContainerDevices::Capture(settings)},{"NativeAcceptanceVerified",false}};
    }
    if(action=="HcsContainerCapabilities")
    {
        Fields(input,{"Version","Action"});
        return {{"Version",1},{"Success",true},{"ProcessIsolatedWindows",true},{"TypedHostedWindowsWorkflow",true},
            {"ExplicitHcsScopes",Json::array({"Global","Scoped"})},{"RequiresOwnedWcowParent",true},{"RequiresPreparedManagedLayers",true},
            {"HostedDeviceForwardingAdmission",{{"Provider","WCOW.VPCI.DDA"},{"Selection","ExplicitExternallyPreparedDeviceInstance"},{"Admission","ProtectedProviderAndRuntimeRecheck"},{"SharedClass",false},{"GpuMirror",false},{"NamespaceExtensions",false},{"NativeAcceptanceVerified",false}}},
            {"HostOperationVerified",false},{"ScopedHcs",HcsNamespaceApi::Instance().Capabilities()},{"ProcessControllerLifetime","ManagementProcess"},
            {"ArbitraryHostPaths",false},{"HostProcess",false},{"VirtualMachine",false}};
    }
    bool list=action=="HcsContainerList",registering=action=="HcsContainerRegister",status=action=="HcsContainerStatus";
    bool bind=action=="HcsContainerProcessBind",process=action=="HcsContainerProcess";
    bool rebind=action=="HcsContainerRebindParent";
    bool create=action=="HcsContainerCreate",start=action=="HcsContainerStart",stop=action=="HcsContainerStop",
        terminate=action=="HcsContainerTerminate",remove=action=="HcsContainerDelete",recover=action=="HcsContainerRecover";
    if(list)Fields(input,{"Version","Action"});
    else if(registering){if(input.contains("DeviceInventory"))Fields(input,{"Version","Action","ExpectedRevision","Configuration","Confirmed","DeviceInventory"});else Fields(input,{"Version","Action","ExpectedRevision","Configuration","Confirmed"});}
    else if(status||bind)Fields(input,{"Version","Action","Id","ExpectedEpoch"});
    else if(process)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","ExpectedControlSession","Request"});
    else if(rebind)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","Parent","Confirmed"});
    else if(recover)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","ExpectedOperationId","Confirmed"});
    else if(create||start||stop||terminate||remove)Fields(input,{"Version","Action","Id","ExpectedEpoch","ExpectedRevision","Confirmed"});
    else throw winrt::hresult_invalid_argument();
    ProtectedMachineMutex networkLock(L"Global\\NanaBox.HostNetwork.Mutation.v1");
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
        if(!configuration.NamespaceId.empty())HcsNamespaceApi::Instance().RequireScopedSupport();
        auto layers=store.Read();auto& item=catalog.Register(configuration,owner);
        Resources pins(store,layers,configuration,item,false);
        // The hosted lifecycle owns protected PnP/function/parent/guest receipts.
        // A sharing inventory is not proof that an externally prepared PCI
        // function is eligible for VPCI assignment.
        if(!configuration.IsHosted())ContainerDevices::Authorize(store,item.at("Id").get<std::string>(),owner,configuration.Describe(),configuration.Options.Extras,input.contains("DeviceInventory")?std::optional<Json>(input.at("DeviceInventory")):std::nullopt);
        auto nonce=catalog.Begin(item,"Register");catalog.Publish(store);
        HRESULT result=S_OK;
        try{References(store,configuration,item.at("Id").get<std::string>(),true,item.at("OwnerSid").get<std::string>(),ContainerNativeIds(store,item));}
        catch(...){result=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,result,"Registered");catalog.Publish(store);
        return WithForwardingLedger(Json{{"Version",1},{"Success",SUCCEEDED(result)},{"HResult",static_cast<std::uint32_t>(result)},{"Container",item},{"Revision",catalog.Revision()}},store,item);
    }
    auto& item=catalog.Find(Id(input.at("Id")),owner,Id(input.at("ExpectedEpoch")));
    if(item.at("Phase")=="Deleted")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    if(create)ContainerCCG::ResumeStore(store).RequireNoPendingCreate(item.at("Id").get<std::string>(),owner);
    if(start)
    {
        ContainerCCG::ResumeStore transfers(store);
        if(transfers.Pending(item.at("Id").get<std::string>(),owner))
        {
            transfers.RecoverForItem(item,ContainerCCG::ResumeStore::Consumers(store),owner);
            transfers.GuardStart(item,owner);
        }
    }
    // A credential consumer must be released by the typed CCG path after
    // successful scoped absence proof before any replacement can be created.
    if(create)
    {
        auto leasePath=store.RootPath()/L"ccg-consumers.json";
        auto attributes=::GetFileAttributesW(leasePath.c_str());
        if(attributes!=INVALID_FILE_ATTRIBUTES)
        {
            auto leases=Json::parse(RuntimeStorage::ReadProtectedText(leasePath,4*1024*1024),nullptr,false);
            if(!leases.is_array())throw winrt::hresult_access_denied();
            for(auto const& lease:leases)if(lease.at("ContainerId")==item.at("Id")&&lease.at("Phase")!="Released")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Release the retained credential consumer before re-creating this container.");
        }
        else if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
    }
    Native api;
    if(rebind)return WithForwardingLedger(HostedSystems::RebindParent(store,catalog,item,input,api),store,item);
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
        if(request.Action==HcsWorkflows::ProcessAction::List||request.Action==HcsWorkflows::ProcessAction::Read||request.Action==HcsWorkflows::ProcessAction::InspectExisting||
            request.Action==HcsWorkflows::ProcessAction::QuerySession)
        {auto result=Process(input,item,api,false);result["Revision"]=catalog.Revision();return result;}
        // Preserve the submitted process operation before mutation. Recovery
        // observes the container; it never retries a process launch or input.
        if(item.at("Phase")!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        auto selected=item;auto nonce=catalog.Begin(item,"Process");catalog.Publish(store);HRESULT code=S_OK;Json result;
        try{result=Process(input,selected,api,false);}catch(...){code=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,code,"Running");catalog.Publish(store);
        if(FAILED(code))result={{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(code)}};
        result["Container"]=item;result["Revision"]=catalog.Revision();return WithForwardingLedger(std::move(result),store,item);
    }
    if(status)
    {
        auto observed=api.Observe(item,item.at("RuntimeId")!="");
        Json response={{"Version",1},{"Success",true},{"Container",item},{"Observation",observed},{"Revision",catalog.Revision()},
            {"RecoveryRequired",item.at("Phase")=="Pending"||item.at("Phase")=="Uncertain"||
                (observed.is_null()&&(item.at("Phase")=="Running"||item.at("Phase")=="Created"))}};
        auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));
        if (configuration.IsHosted())
            response["HostedAttachment"]=HostedSystems::ReadAttachmentStatus(store,configuration,item,observed.is_null());
        return WithForwardingLedger(std::move(response),store,item);
    }
    auto configuration=HcsContainerConfiguration::Parse(item.at("Configuration"));RequireNamespace(configuration.NamespaceId);
    auto phase=item.at("Phase").get<std::string>();
    if(recover)
    {
        // Older builds could settle the outer record as Registered while a
        // pre-create mount still held the exact child dependency.
        auto retainedStagedMount=phase=="Registered"&&configuration.IsHosted()&&HostedSystems::HasStagedMountRecovery(store,item);
        if((phase!="Pending"&&phase!="Uncertain"&&phase!="Running"&&phase!="Created"&&phase!="Stopped"&&!retainedStagedMount)||item.at("Journal").empty()||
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
            if(configuration.IsHosted())HostedSystems::DeleteNative(store,configuration,item,api,true);
            ContainerOptions::ReleaseAbsentMappings(item);
            HcnNamespaceContainers::MembershipStore(store).RetireExited(item);
            References(store,configuration,item.at("Id").get<std::string>(),false,item.at("OwnerSid").get<std::string>(),ContainerNativeIds(store,item));
            Controllers().erase(item.at("Id").get<std::string>());
        }
        catch(...){code=Mile::WinRT::ToHResultError().code();}
        catalog.Complete(item,nonce,code,"Deleted");catalog.Publish(store);
        return WithForwardingLedger(Json{{"Version",1},{"Success",SUCCEEDED(code)},{"HResult",static_cast<std::uint32_t>(code)},{"Container",item},{"Revision",catalog.Revision()}},store,item);
    }
    // Establish an interrupted creation mapping before validating the network
    // lease: its native member is unknown until this exact held-handle proof.
    if(recover)
    {
        HcnNamespaceContainers::MembershipStore memberships(store);
        if(auto mapping=memberships.Find(item.at("Id").get<std::string>());mapping&&mapping->at("Phase")=="Intent")
        {
            auto observed=api.Observe(item,item.at("RuntimeId")!="");
            if(!observed.is_null())
            {
                Native::System held(api);auto identity=api.Open(item,held,item.at("RuntimeId")!="");
                item["RuntimeId"]=Id(identity.at("RuntimeId"));memberships.CompleteCreation(item,identity);
            }
        }
    }
    Resources pins(store,layers,configuration,item,!recover,create||start,create);
    std::string operation=recover?"Recover":create?"Create":start?"Start":stop?"Stop":terminate?"Terminate":"Delete";
    // Re-creation gets a new unguessable kernel name and epoch. The old scoped
    // object must be absent before publishing or submitting its replacement.
    if(create)
    {
        if(!api.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(configuration.IsHosted()&&phase=="Stopped")HostedSystems::DeleteNative(store,configuration,item,api);
        ContainerOptions::ReleaseAbsentMappings(item);
        HcnNamespaceContainers::MembershipStore(store).RetireExited(item);
        item["KernelId"]=HcsNamespaceIdentity::NewKernelId();item["Epoch"]=HcsNamespaceIdentity::NewKernelId();item["RuntimeId"]="";
        // NativeOwner includes the newly published epoch.
        pins.NativeDocument["Owner"]=NativeOwner(item);
    }
    auto original=LastOriginalIntent(item);
    auto previousOperation=original?original->at("Action").get<std::string>():std::string();
    auto previousPhase=original?original->at("Phase").get<std::string>():std::string();
    auto previousIntentId=original?original->at("OperationId").get<std::string>():std::string();
    const bool originalEpochMatches=original&&original->at("Epoch")==item.at("Epoch");
    const auto priorRuntime=item.at("RuntimeId").get<std::string>();
    auto nonce=catalog.Begin(item,operation);catalog.Publish(store);HRESULT result=S_OK;std::string finalPhase;
    bool creationAwaitingProof=false,exactProcessRecoveryOwner=false;
    try
    {
        if(create)
        {
            if(configuration.Options.Network)
                HcnNamespaceContainers::MembershipStore(store).BeforeCreate(item,configuration.Options.Network->NamespaceId);
            HcnNamespaceContainers::MembershipStore(store).BeforeSubmit(item);
            pins.BeforeSubmit(store,configuration,item);
            auto completed=[&](Json const& identity)
            {
                item["RuntimeId"]=Id(identity.at("RuntimeId"));
                HcnNamespaceContainers::MembershipStore(store).CompleteCreation(item,identity);
            };
            if(!configuration.IsHosted())pins.DeviceSelection.Verify(item.at("Id").get<std::string>(),owner,configuration.Describe(),configuration.Options.Extras);
            auto observed=configuration.IsHosted()?HostedSystems::CreateNative(store,configuration,item,pins.NativeDocument,api,false,{},completed):api.Create(item,pins.NativeDocument,completed);
            item["RuntimeId"]=Id(observed.at("RuntimeId"));
            if(observed.value("State",std::string())!="Created")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));finalPhase="Created";
        }
        else if(start||stop||terminate)
        {
            if(start)pins.BeforeSubmit(store,configuration,item);
            if(configuration.IsHosted())(void)HostedSystems::ControlNative(store,configuration,item,api,operation);
            else (void)api.Control(item,operation);finalPhase=start?"Running":"Stopped";
            if(!start)Controllers().erase(item.at("Id").get<std::string>());
        }
        else if(remove)
        {
            if(configuration.IsHosted())HostedSystems::DeleteNative(store,configuration,item,api);
            if(!api.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A container must disappear from its scoped HCS inventory before deletion.");
            ContainerOptions::ReleaseAbsentMappings(item);
            HcnNamespaceContainers::MembershipStore(store).RetireExited(item);
            References(store,configuration,item.at("Id").get<std::string>(),false,item.at("OwnerSid").get<std::string>(),ContainerNativeIds(store,item));finalPhase="Deleted";
            Controllers().erase(item.at("Id").get<std::string>());
        }
        else
        {
            auto observed=configuration.IsHosted()&&previousOperation!="Register"&&previousOperation!="Rebind"?
                HostedSystems::RecoverNative(store,configuration,item,api):api.Observe(item,item.at("RuntimeId")!="");
            creationAwaitingProof=RecoveryEvidence::AbsenceLeavesCreateUncertain(configuration.IsHosted(),
                previousOperation,previousPhase,item.at("RuntimeId")!="",observed.is_null());
            if(creationAwaitingProof)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING),
                    L"The interrupted container creation may still complete. Its resource mappings were retained.");
            // Repair only this consumer's durable references; never replay an
            // interrupted native create/start/stop/delete operation.
            References(store,configuration,item.at("Id").get<std::string>(),true,item.at("OwnerSid").get<std::string>(),ContainerNativeIds(store,item));
            if(observed.is_null())
            {
                ContainerOptions::ReleaseAbsentMappings(item);
                finalPhase=previousOperation=="Register"||
                    (configuration.IsHosted()&&item.at("RuntimeId")==""&&(previousOperation=="Rebind"||previousOperation=="Create"))?"Registered":"Stopped";
            }
            else
            {
                item["RuntimeId"]=Id(observed.at("RuntimeId"));auto state=observed.value("State",std::string());
                if(state!="Created"&&state!="Running"&&state!="Stopped")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
                if(configuration.Options.Mappings.Configured())
                {
                    ContainerOptions::NativeMappingAuthority authority(store,item.at("OwnerSid").get<std::string>());
                    auto restored=std::make_shared<ContainerOptions::AdmittedMappings>(configuration.Options.Mappings,authority);
                    ContainerOptions::RetainMappings(item,std::move(restored));
                }
                finalPhase=state;
                exactProcessRecoveryOwner=originalEpochMatches&&!priorRuntime.empty()&&
                    item.at("RuntimeId")==priorRuntime&&state=="Running";
            }
        }
    }
    catch(...){result=Mile::WinRT::ToHResultError().code();}
    catalog.Complete(item,nonce,result,finalPhase);catalog.Publish(store);
    Json response={{"Version",1},{"Success",SUCCEEDED(result)},{"HResult",static_cast<std::uint32_t>(result)},{"Container",item},{"Revision",catalog.Revision()}};
    if(creationAwaitingProof)
    {
        response["RecoveryRequired"]=true;
        response["RecoveryEvidence"]="NativeCreationOutcomeUnverified";
        response["ResourcesRetained"]=true;
    }
    auto processRecovery=RecoveryEvidence::ClassifyProcessRecovery(recover,previousOperation,previousPhase,
        SUCCEEDED(result),exactProcessRecoveryOwner);
    if(processRecovery!=RecoveryEvidence::ProcessRecovery::NotApplicable)
    {
        bool exact=processRecovery==RecoveryEvidence::ProcessRecovery::ExactRunningOwner;
        response["ProcessRecovery"]={{"OriginalOperationId",previousIntentId},{"ProcessOutcome","Unknown"},
            {"ContainerStateReconciled",processRecovery!=RecoveryEvidence::ProcessRecovery::ObservationFailed},
            {"ExactRunningOwnerObserved",exact},{"ReplayPerformed",false},
            {"NextStep",exact?"BindFreshAndInspectOwnedProcess":"InspectCurrentContainerWithoutReplay"}};
    }
    return WithForwardingLedger(std::move(response),store,item);
}
}
