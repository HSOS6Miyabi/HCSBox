// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowParentPublicationPlan.h"
#include "WcowCreationAdmission.h"
#include "WcowParentMutationGuard.h"
#include "WcowGuestStorageSlots.h"
#include "HostCompute.h"

namespace NanaBox::WcowParentPublication
{
// Construct ONLY in the typed WCOW creator, using the authenticated original
// caller and protected registration. This class has no Open/adopt constructor.
// Keep the owning worker alive; a service cannot synthesize its Instance.
class NativeEpoch
{
    std::unique_ptr<CreationAdmission> CreationFence;
    CreatorContract Contract;
    Json Exact,Binding;
    std::string Managed,OwnerSid,Namespace,Kernel,Epoch=HcsNamespaceIdentity::NewKernelId();
    winrt::com_ptr<ComputeSystem> Vm;
    bool Published=false;
    std::filesystem::path Intent(HcsLayers::Store const& store)const
    {return store.RootPath()/winrt::to_hstring("wcow-create."+Managed+"."+Epoch+".json").c_str();}
    std::filesystem::path Record(HcsLayers::Store const& store,std::string const& runtime)const
    {return store.RootPath()/winrt::to_hstring("wcow-parent."+Managed+"."+CanonicalNativeCheckpointId(runtime)+".json").c_str();}
public:
    NativeEpoch(CreatorContract contract,Json exactDocument,std::string managed,
        std::string originalOwnerSid,std::string namespaceId,std::string freshKernelId,Json protectedCreatorBinding)
        :Contract(contract),Exact(std::move(exactDocument)),Binding(std::move(protectedCreatorBinding)),Managed(CanonicalNativeCheckpointId(managed)),
        OwnerSid(std::move(originalOwnerSid)),Namespace(namespaceId.empty()?std::string():CanonicalNativeCheckpointId(namespaceId)),
        Kernel(CanonicalNativeCheckpointId(freshKernelId))
    {
        Validate(Contract,Exact);
        if(OwnerSid.empty()||OwnerSid=="S-1-5-18")throw winrt::hresult_access_denied();
        if(!Binding.is_object()||Binding.contains("SnapshotContent")||Binding.at("ManagedId")!=Managed||
            Binding.at("OwnerSid")!=OwnerSid||Binding.at("CreatorRole")!="WcowUtilityVm"||
            Binding.at("NamespaceId")!=Namespace||!Binding.at("SnapshotPath").is_string()||
            !Binding.at("Settings").is_object())throw winrt::hresult_access_denied();
        for(auto const& field:Binding.items())
            if(field.key()!="ManagedId"&&field.key()!="OwnerSid"&&field.key()!="CreatorRole"&&
                field.key()!="NamespaceId"&&field.key()!="Scope"&&field.key()!="SnapshotPath"&&field.key()!="Settings")
                throw winrt::hresult_invalid_argument();
        for(auto const& setting:Binding.at("Settings").items())
            if(setting.key()!="BaseLayerId"&&setting.key()!="MemoryMB"&&setting.key()!="ProcessorCount")
                throw winrt::hresult_invalid_argument();
        CreationFence=std::make_unique<CreationAdmission>(Managed);
        {
            HcsLayers::Store store;
            // Recheck under the same metadata lock that publishes this intent.
            // Native identity changes never supersede an unresolved ManagedId.
            RequireNoUnfinishedCreation(store,Managed);
            auto path=Intent(store);
            // A retained create intent permanently consumes its native ID,
            // including after an uncertain create. Never target a new parent
            // with an old in-flight operation's native identity.
            for(auto const& entry:std::filesystem::directory_iterator(store.RootPath()))
            {
                if(entry.path().filename().wstring().rfind(L"wcow-create.",0)!=0||entry.path().extension()!=L".json")continue;
                auto prior=Json::parse(RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
                auto previous=prior.contains("Parent")?prior.at("Parent").at("KernelId"):prior.at("KernelId");
                if(previous==Kernel)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),L"A previous creation epoch permanently owns this native identity.");
            }
            if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
            if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
            store.WriteMetadata(path,{{"Version",1},{"Phase","CreateIntent"},{"ManagedId",Managed},
                {"OwnerSid",OwnerSid},{"NamespaceId",Namespace},{"KernelId",Kernel},
                {"ParentEpoch",Epoch},{"ConfigBinding",Binding},{"CreateDocument",Exact}});
        }
        // Unknown Create/Wait outcome leaves the intent and unique native ID.
        // No recovery constructor reissues this call or adopts another handle.
        Vm=winrt::make_self<ComputeSystem>(winrt::to_hstring(Kernel),winrt::to_hstring(Exact.dump()),Namespace);
        if(Json::parse(winrt::to_string(Vm->SuccessfulCreateDocument()))!=Exact)
            throw winrt::hresult_error(E_UNEXPECTED);
    }
    // The worker installs callbacks and keeps the actual native owner alive.
    // All generic Modify entry points reject our durable CreateIntent already,
    // so exposing this owner handle cannot stale the exact creation slot proof.
    winrt::com_ptr<ComputeSystem> OwnedSystem()const{return Vm;}
    void Start(){Vm->Start();}
    std::string const& KernelId()const noexcept{return Kernel;}
    std::string const& CreationEpoch()const noexcept{return Epoch;}
    Json Publish(std::uint64_t generation)
    {
        if(Published||!generation)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        auto basic=BasicNative();auto runtime=CanonicalNativeCheckpointId(basic.at("RuntimeId").get<std::string>());
        HcsLayers::Store store;
        // Lock order: Store -> managed ParentLease -> runtime gate. No generic
        // mutator takes Store's catalog lock, avoiding a cross-process inversion.
        HostedSystems::ParentIdentity parent{Managed,OwnerSid,Namespace,Kernel,Exact.at("Owner").get<std::string>(),
            {{"RuntimeId",runtime},{"ProcessId",::GetCurrentProcessId()},
             {"ProcessCreationTime",RuntimeControlDetail::CreationTime(::GetCurrentProcess())},{"Generation",generation}}};
        auto revalidate=[&](){(void)BasicNative();return parent;};
        HostedSystems::ParentLease lease(parent,revalidate);
        NativeMutationGate mutation(runtime);auto current=BasicNative();
        if(current.at("Id")!=Kernel||current.at("Owner")!=parent.NativeOwner||
            CanonicalNativeCheckpointId(current.at("RuntimeId").get<std::string>())!=runtime)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        HostedSystems::VerifyParentProperties(parent,current);
        WcowGuestStorage::ParentSlots slots(store,lease);slots.RegisterCreatedParent(Exact);
        auto record=Json{{"Parent",parent.Describe()},{"ParentEpoch",Epoch},{"RuntimeKind","WcowUtilityVm"},
            {"GcsMode","HcsInboxGcs"},{"Confidential",false},{"ConfigBinding",Binding},{"CreateDocument",Exact}};
        auto path=Record(store,runtime);
        if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        if(::GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
        store.WriteMetadata(path,record);lease.Check();
        store.WriteMetadata(Intent(store),{{"Version",1},{"Phase","Published"},{"Parent",parent.Describe()},
            {"ParentEpoch",Epoch},{"ConfigBinding",Binding},{"CreateDocument",Exact}});
        Published=true;return record;
    }
private:
    Json BasicNative()const
    {
        auto basic=Json::parse(winrt::to_string(Vm->GetProperties(L"{\"PropertyTypes\":[\"Basic\"]}")));
        if(basic.at("Id")!=Kernel||basic.at("Owner")!=Exact.at("Owner")||
            basic.at("SystemType")!="VirtualMachine")throw winrt::hresult_access_denied();
        return basic;
    }
};
}
