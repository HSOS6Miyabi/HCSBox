// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedContainerLifecycle.h"
#include "HcsHostedParentRebindPolicy.h"
#include "RuntimeService.h"
#include <optional>
namespace NanaBox::HostedSystems
{
inline Json ReadSelectionArchive(HcsLayers::Store& store,Selection const& selected)
{
    auto runtime=CanonicalNativeCheckpointId(selected.Instance.at("RuntimeId").get<std::string>());
    auto path=store.RootPath()/(L"wcow-parent."+std::wstring(winrt::to_hstring(selected.ManagedId))+L"."+
        std::wstring(winrt::to_hstring(runtime))+L".json");
    auto record=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
    auto identity=ParentIdentity::ReadProtected(record.at("Parent"));
    if(identity.ManagedId!=selected.ManagedId)throw winrt::hresult_access_denied();
    RuntimeControlDetail::RequireInstance(selected.Instance,identity.Instance);return record;
}
inline ParentIdentity ResolveParent(HcsContainers::HcsContainerConfiguration const& config)
{
    if(!config.IsHosted()||!config.Hosting)throw winrt::hresult_invalid_argument();
    auto response=ExecuteRuntimeServiceAction({{"Action","HcsHostedParentResolve"},{"Selection",config.Hosting->Describe()}});
    if(!response.value("Success",false))throw winrt::hresult_access_denied();
    auto parent=ParentIdentity::ReadProtected(response.at("Parent"));
    if(parent.NamespaceId!=config.NamespaceId)throw winrt::hresult_access_denied();return parent;
}
inline Json ReadParentCreation(HcsLayers::Store& store,ParentIdentity const& parent)
{
    parent.Validate();auto runtime=HcsContainers::Id(parent.Instance.at("RuntimeId"));
    auto path=store.RootPath()/(L"wcow-parent."+std::wstring(winrt::to_hstring(parent.ManagedId))+L"."+
        std::wstring(winrt::to_hstring(runtime))+L".json");
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
        L"This VM was not created with an owned WCOW utility-VM configuration.");winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
    auto record=Json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
    auto current=ExecuteRuntimeServiceAction({{"Action","HcsHostedParentResolve"},{"Selection",Selection{parent.ManagedId,parent.Instance}.Describe()}});
    if(record.at("Parent")!=parent.Describe()||current.at("Parent")!=parent.Describe()||
        record.at("ConfigBinding")!=current.at("CreatorBinding"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));return record;
}
template<class Native> Json CreateNative(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& config,
    Json const& item,Json const& prepared,Native& native,bool credentialed,
    std::function<void(ParentLease&)> beforeNativeCreate={},std::function<void(Json const&)> nativeCreated={})
{
    auto parent=ResolveParent(config);if(parent.OwnerSid!=item.at("OwnerSid").get<std::string>())throw winrt::hresult_access_denied();
    ParentLease lease(parent,[&](){return ResolveParent(config);});
    WcowGuestStorage::Provider storage(store,lease,[&](){return ReadParentCreation(store,lease.Get());});
    auto dependencies=Dependencies::Read(store);StoreDependencyPersistence disk(store);
    NativeChildEffects<Native> effects(store,config,item,prepared,lease,storage,native,credentialed,[&](){return ReadParentCreation(store,lease.Get());},std::move(beforeNativeCreate),false,std::move(nativeCreated));
    ChildLifecycle flow(dependencies,disk,effects);auto receipt=HcsNamespaceIdentity::NewKernelId();
    auto resources=config.Resources();resources.push_back(config.SandboxId);
    // The registration pin is transferred while the same store lock excludes
    // sandbox deletion. The durable child intent is written by flow first.
    return flow.Create(parent,item.at("Id"),item.at("Epoch"),resources,receipt);
}
template<class Native> Json ControlNative(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& config,
    Json const& item,Native& native,std::string const& action)
{
    auto parent=ResolveParent(config);if(parent.OwnerSid!=item.at("OwnerSid").get<std::string>())throw winrt::hresult_access_denied();
    ParentLease lease(parent,[&](){return ResolveParent(config);});
    WcowGuestStorage::Provider storage(store,lease,[&](){return ReadParentCreation(store,lease.Get());});
    auto dependencies=Dependencies::Read(store);StoreDependencyPersistence disk(store);Json unused=Json::object();
    NativeChildEffects<Native> effects(store,config,item,unused,lease,storage,native,false,[&](){return ReadParentCreation(store,lease.Get());},{},action!="Start");ChildLifecycle flow(dependencies,disk,effects);
    return flow.Control(parent,item.at("Id"),item.at("Epoch"),action);
}
// A verified Released record returns no parent: it can never select a VM
// for provider cleanup, even after the registration has been rebound.
inline std::optional<ParentIdentity> RequireHostedDependencyBinding(HcsLayers::Store& store,
    HcsContainers::HcsContainerConfiguration const& config,Json const& item,Json const& dependency)
{
    if (!config.IsHosted() || !config.Hosting || dependency.at("ChildId") != item.at("Id") ||
        dependency.at("ChildEpoch") != item.at("Epoch"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto parent=ParentIdentity::ReadProtected(dependency.at("Parent"));
    if (parent.ManagedId != config.Hosting->ManagedId || parent.OwnerSid != item.at("OwnerSid").get<std::string>() ||
        parent.NamespaceId != config.NamespaceId)
        throw winrt::hresult_access_denied(L"The retained dependency belongs to another hosted parent or owner.");
    if (dependency.at("Phase")!="Released")
    {
        RuntimeControlDetail::RequireInstance(config.Hosting->Instance,parent.Instance);
        return parent;
    }
    auto resources=config.Resources();resources.push_back(config.SandboxId);
    if (dependency.at("Resources")!=Json(resources)) throw winrt::hresult_access_denied();
    auto selected=RuntimeControlDetail::ValidateInstance(config.Hosting->Instance);
    auto recorded=RuntimeControlDetail::ValidateInstance(parent.Instance);
    if (::_stricmp(selected.c_str(),recorded.c_str())==0)
    {
        RuntimeControlDetail::RequireInstance(config.Hosting->Instance,parent.Instance);
        return std::nullopt;
    }
    if (!CanReadReboundRelease(dependency.at("Action").get<std::string>(),dependency.at("Phase").get<std::string>(),
        dependency.at("MountReceiptId")=="",item.at("Epoch").get<std::string>(),item.at("Journal")))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Selection prior{parent.ManagedId,parent.Instance};
    auto archives=RequireCompatibleParentArchives(prior,*config.Hosting,parent.OwnerSid,
        ReadSelectionArchive(store,prior),ReadSelectionArchive(store,*config.Hosting));
    if (!archives.first.Same(parent)) throw winrt::hresult_access_denied();
    return std::nullopt;
}

// Owned catalog selection and exact native observation are supplied by Status.
// Expose only bounded readback, never protected provider identifiers or paths.
inline Json ReadAttachmentStatus(HcsLayers::Store& store, HcsContainers::HcsContainerConfiguration const& config,
    Json const& item, bool exactChildAbsent)
{
    try
    {
        auto dependencies=Dependencies::Read(store);
        for (auto const& child:dependencies.Snapshot().at("Children"))
        {
            if (child.at("ChildId")!=item.at("Id")) continue;
            if (child.at("ChildEpoch")!=item.at("Epoch"))
            {
                if (child.at("Phase")=="Released" && exactChildAbsent && item.at("RuntimeId")=="")
                    break; // receipt belongs to a previous incarnation
                return {{"Evidence","BindingUnverified"},{"NeedsAttention",true}};
            }
            (void)RequireHostedDependencyBinding(store,config,item,child);
            auto action=child.at("Action").get<std::string>(), phase=child.at("Phase").get<std::string>();
            auto diagnosis=DescribeHostedAttachment(action,phase,exactChildAbsent);
            return {{"Evidence",diagnosis.Evidence},{"NeedsAttention",diagnosis.NeedsAttention},
                {"RetainedAction",action},{"RetainedPhase",phase}};
        }
        if (!exactChildAbsent || item.at("RuntimeId")!="")
            return {{"Evidence","BindingUnverified"},{"NeedsAttention",true}};
        return {{"Evidence","NoCurrentAttachmentRecorded"},{"NeedsAttention",false}};
    }
    catch (winrt::hresult_error const&)
    {return {{"Evidence","BindingUnverified"},{"NeedsAttention",true}};}
    catch (Json::exception const&)
    {return {{"Evidence","BindingUnverified"},{"NeedsAttention",true}};}
}

template<class Native> void DeleteNative(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& config,
    Json const& item,Native& native,bool recoverCleanup=false)
{
    auto dependencies=Dependencies::Read(store);
    bool hasDependency=false;for(auto const& child:dependencies.Snapshot().at("Children"))
        hasDependency=hasDependency||child.at("ChildId")==item.at("Id");
    if(!hasDependency)
    {
        // Never mistake a missing dependency catalog for a stopped runtime's
        // release. Only a registration that never reached Attach may lack it.
        if(item.at("RuntimeId")!="")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(!native.Observe(item,false).is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        return;
    }
    auto const dependency=dependencies.Child(item.at("Id"));
    // A registration can have a new epoch that never reached Attach. Its old
    // released row is not cleanup authority for the fresh incarnation.
    if (dependency.at("ChildEpoch") != item.at("Epoch"))
    {
        if(dependency.at("Phase")!="Released"||item.at("RuntimeId")!=""||!native.Observe(item,false).is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return;
    }
    auto expected=RequireHostedDependencyBinding(store,config,item,dependency);
    if (!expected)
    {
        if(!native.Observe(item,item.at("RuntimeId")!="").is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        return; // Parent may already have exited after durable cleanup.
    }
    auto parent=ResolveParent(config);if(!parent.Same(*expected))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    ParentLease lease(parent,[&](){return ResolveParent(config);});
    WcowGuestStorage::Provider storage(store,lease,[&](){return ReadParentCreation(store,lease.Get());});
    StoreDependencyPersistence disk(store);Json unused=Json::object();
    NativeChildEffects<Native> effects(store,config,item,unused,lease,storage,native,false,[&](){return ReadParentCreation(store,lease.Get());});ChildLifecycle flow(dependencies,disk,effects);
    if (recoverCleanup && dependency.at("Action") == "Delete" &&
        CanResumeHostedRelease("Delete",dependency.at("Phase").get<std::string>()))
        flow.RecoverRelease(parent,item.at("Id"),item.at("Epoch"),dependency.at("IntentId"));
    else
        flow.Delete(parent,item.at("Id"),item.at("Epoch"));
}
inline StagedMountRecovery ClassifyStagedMountForItem(Json const& item,Json const& child)
{
    if(child.at("ChildId")!=item.at("Id")||child.at("ChildEpoch")!=item.at("Epoch"))
        return StagedMountRecovery::None;
    auto const& journal=item.at("Journal");
    for(auto entry=journal.rbegin();entry!=journal.rend();++entry)
    {
        if(entry->at("Action")=="Recover")continue;
        auto const& phase=entry->at("Phase");
        bool pendingCreate=entry->at("Action")=="Create"&&entry->at("Epoch")==item.at("Epoch")&&
            (phase=="Pending"||phase=="Uncertain");
        return ClassifyStagedMountRecovery(child.at("Action").get<std::string>(),child.at("Phase").get<std::string>(),
            pendingCreate,item.at("RuntimeId")!="");
    }
    return StagedMountRecovery::None;
}
inline bool HasStagedMountRecovery(HcsLayers::Store& store,Json const& item)
{
    auto dependencies=Dependencies::Read(store);
    for(auto const& child:dependencies.Snapshot().at("Children"))
        if(ClassifyStagedMountForItem(item,child)!=StagedMountRecovery::None)return true;
    return false;
}
inline void RequireNoUnreleasedDependency(HcsLayers::Store& store,Json const& item)
{
    auto dependencies=Dependencies::Read(store);
    for(auto const& child:dependencies.Snapshot().at("Children"))
        if(child.at("ChildId")==item.at("Id")&&child.at("Phase")!="Released")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the retained hosted attachment before creating a new container instance.");
}

template<class Native> Json RecoverNative(HcsLayers::Store& store,HcsContainers::HcsContainerConfiguration const& config,
    Json const& item,Native& native)
{
    auto dependencies=Dependencies::Read(store);bool recorded=false;
    for(auto const& entry:dependencies.Snapshot().at("Children"))recorded=recorded||entry.at("ChildId")==item.at("Id");
    if(!recorded)
    {
        // Every hosted native/guest effect requires its durable dependency
        // receipt first. Missing child intent is only a metadata pre-submit
        // failure; still require successful exact scoped/global absence proof.
        auto observed=native.Observe(item,item.at("RuntimeId")!="");
        if(!observed.is_null()||item.at("RuntimeId")!="")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        return nullptr;
    }
    auto const& child=dependencies.Child(item.at("Id"));
    if(child.at("ChildEpoch")!=item.at("Epoch"))
    {
        if(child.at("Phase")!="Released"||item.at("RuntimeId")!=""||!native.Observe(item,false).is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return nullptr; // fresh epoch never replaced the released dependency
    }
    auto expected=RequireHostedDependencyBinding(store,config,item,child);
    if (!expected)
    {
        if(!native.Observe(item,item.at("RuntimeId")!="").is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        return nullptr; // Reconcile outer metadata, not released providers.
    }
    auto parent=ResolveParent(config);if(!parent.Same(*expected))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    ParentLease lease(parent,[&](){return ResolveParent(config);});
    WcowGuestStorage::Provider storage(store,lease,[&](){return ReadParentCreation(store,lease.Get());});
    StoreDependencyPersistence disk(store);Json unused=Json::object();
    std::string original;for(auto entry=item.at("Journal").rbegin();entry!=item.at("Journal").rend();++entry)
        if(entry->at("Action")!="Recover"){original=entry->at("Action");break;}
    bool stoppedIntent=original=="Stop"||original=="Terminate";
    NativeChildEffects<Native> effects(store,config,item,unused,lease,storage,native,false,[&](){return ReadParentCreation(store,lease.Get());},{},stoppedIntent);ChildLifecycle flow(dependencies,disk,effects);
    auto staged=ClassifyStagedMountForItem(item,child);
    if(staged!=StagedMountRecovery::None)
    {
        auto resources=config.Resources();resources.push_back(config.SandboxId);
        if(child.at("Resources")!=Json(resources))throw winrt::hresult_access_denied();
        flow.RecoverStagedMount(parent,item.at("Id"),item.at("Epoch"),child.at("IntentId"),staged);
        return nullptr;
    }
    if(child.at("Action")=="CancelAttach")
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The retained cleanup no longer matches the interrupted Create.");
    if (stoppedIntent && CanResumeHostedRelease(child.at("Action").get<std::string>(),child.at("Phase").get<std::string>()))
    {
        lease.Check();
        if (effects.Observe().is_null())
        {
            flow.RecoverRelease(parent,item.at("Id"),item.at("Epoch"),child.at("IntentId"));
            return nullptr;
        }
    }
    auto observed=flow.Recover(item.at("Id"),child.at("IntentId"));
    if(dependencies.Child(item.at("Id")).at("Phase")=="Uncertain")
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_IO_PENDING),L"An unacknowledged create can still complete late; absence alone cannot release its resources.");
    if(stoppedIntent&&observed.is_null())flow.Delete(parent,item.at("Id"),item.at("Epoch"));
    return observed;
}
template<class Native,class Catalog> Json RebindParent(HcsLayers::Store& store,Catalog& catalog,Json& item,
    Json const& input,Native& native)
{
    auto config=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    if(!config.IsHosted()||!config.Hosting||(item.at("Phase")!="Registered"&&item.at("Phase")!="Stopped"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    if(!native.Observe(item,item.at("RuntimeId")!="").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto dependencies=Dependencies::Read(store);
    bool released=false;
    for(auto const& child:dependencies.Snapshot().at("Children"))if(child.at("ChildId")==item.at("Id"))
    {
        if(child.at("Phase")!="Released")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(child.at("ChildEpoch")==item.at("Epoch"))
        {
            (void)RequireHostedDependencyBinding(store,config,item,child);
            released=true;
        }
    }
    // A fresh registration may never have reached Attach. A stopped runtime
    // must have a release for this exact epoch before changing its parent.
    if(!released&&(item.at("Phase")=="Stopped"||item.at("RuntimeId")!=""))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto selected=Selection::Parse(input.at("Parent"));
    if(selected.ManagedId!=config.Hosting->ManagedId)throw winrt::hresult_access_denied();
    auto original=ReadSelectionArchive(store,*config.Hosting);
    if(original.at("Parent").at("OwnerSid")!=item.at("OwnerSid"))throw winrt::hresult_access_denied();
    config.Hosting=selected;auto parent=ResolveParent(config);
    if(parent.OwnerSid!=item.at("OwnerSid").get<std::string>())throw winrt::hresult_access_denied();
    ParentLease lease(parent,[&](){return ResolveParent(config);});auto current=ReadParentCreation(store,parent);
    auto previous=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
    RequireRebindBinding(*previous.Hosting,selected,item.at("OwnerSid"),original,current,parent);
    WcowGcsCapability::NativeEffects gcs(lease,[&](){return ReadParentCreation(store,parent);});
    (void)WcowGcsCapability::Admit(gcs);lease.Check();
    item["Configuration"]=config.Describe();auto nonce=catalog.Begin(item,"Rebind");catalog.Publish(store);
    catalog.Complete(item,nonce,S_OK,item.at("RuntimeId")==""?"Registered":"Stopped");catalog.Publish(store);
    return {{"Version",1},{"Success",true},{"Container",item},{"Revision",catalog.Revision()}};
}
}
