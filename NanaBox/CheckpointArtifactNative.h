// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeErrorDetail.h"
#include "CheckpointArtifactConfiguration.h"
#include "CheckpointArtifactIdentity.h"
#include "CheckpointArtifactMaintenance.h"
#include "CheckpointArtifactSpace.h"

namespace NanaBox
{
    inline std::wstring CheckpointArtifactWorkingDirectory()
    {
        auto size=::GetCurrentDirectoryW(0,nullptr);if(!size||size>32768)winrt::throw_last_error();std::vector<wchar_t> buffer(size);
        auto count=::GetCurrentDirectoryW(size,buffer.data());if(!count||count>=size)winrt::throw_last_error();return std::wstring(buffer.data(),count);
    }
    // The caller holds the publication guard through the ensuing write or reference registration.
    inline void RequireCheckpointConfigurationPublication(std::wstring const& path,
        VirtualMachineConfiguration const& configuration,std::wstring const& workingDirectory)
    {
        try {CheckpointMaintenance::RequireFileAllowed(path);}
        catch(winrt::hresult_error const&)
        {RuntimeErrors::Rethrow("Register","RequireFileAllowed");}
        try {CheckpointMaintenance::RequireConfigurationAllowed(configuration,workingDirectory);}
        catch(winrt::hresult_error const&)
        {RuntimeErrors::Rethrow("Register","RequireConfigurationAllowed");}
    }
    inline std::string AcknowledgeNativeCheckpointFile(CheckpointArtifactRegistry& registry,std::string const& intent,
        std::wstring const& path,std::optional<std::string> expectedIdentity={})
    {
        winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();winrt::check_bool(::FlushFileBuffers(file.get()));auto identity=CheckpointArtifacts::Inspect(file.get()).Identity;
        if(expectedIdentity&&identity!=*expectedIdentity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));file.close();
        return registry.AcknowledgeCreation(intent,identity);
    }
    // Caller retains the artifact policy guard and the returned pins across
    // publication. This observes existing files only; there is no repair or
    // repeat of state creation when a path/identity has changed.
    inline std::vector<winrt::handle> PinNativeRestoreStateArtifacts(CheckpointArtifactStore::Guard const& guard,
        std::wstring const& configuration,std::string const& operation,VirtualMachineConfiguration const& next,bool memoryExpected)
    {
        if(next.GuestStateFile.empty()||next.RuntimeStateFile.empty()||memoryExpected!=(!next.SaveStateFile.empty()))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),L"Restored state file presence does not match the checkpoint.");
        auto ledger=CheckpointArtifactStore().Read(guard);
        auto const& artifacts=ledger.Value.at("Artifacts");
        auto owner=winrt::to_string(::GetAbsolutePath(configuration));
        std::vector<winrt::handle> pins;std::set<std::string> identities;
        auto samePath=[](std::string const& first,std::string const& second)
        {return !::_wcsicmp(winrt::to_hstring(first).c_str(),winrt::to_hstring(second).c_str());};
        auto pin=[&](std::string const& configured,char const* kind)
        {
            auto path=CheckpointArtifacts::Canonical(configured);
            auto parents=CheckpointArtifacts::PinAncestors(path);
            winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            auto observed=CheckpointArtifacts::Inspect(file.get());CheckpointArtifacts::PrivateAcl(file.get());
            if(!identities.emplace(observed.Identity).second||
                !MatchesCheckpointStateCreation(artifacts,operation,owner,winrt::to_string(path),
                    winrt::to_string(CheckpointArtifacts::VolumePath(file.get())),kind,observed.Identity,observed.Creation,samePath))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A restored state file does not match its protected creation record.");
            for(auto& parent:parents)pins.push_back(std::move(parent));
            pins.push_back(std::move(file));
        };
        pin(next.GuestStateFile,"GuestState");pin(next.RuntimeStateFile,"RuntimeState");
        if(memoryExpected)pin(next.SaveStateFile,"MemoryState");
        return pins;
    }
    inline std::vector<CheckpointArtifactReference> ExistingCheckpointConfigurationReferences(VirtualMachineConfiguration const& configuration,
        std::wstring const& workingDirectory)
    {
        auto references=CheckpointConfigurationReferences(configuration,workingDirectory);std::vector<CheckpointArtifactReference> existing;
        for(auto& reference:references)
        {
            auto attributes=::GetFileAttributesW(reference.Path.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES)
            {
                auto error=::GetLastError();if(reference.Kind!=CheckpointArtifactKind::VirtualDisk&&(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND))continue;
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
            existing.emplace_back(std::move(reference));
        }
        return existing;
    }
    inline bool IsAcknowledgedCheckpointArtifact(std::wstring const& path)
    {
        CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
        auto absolute=::GetAbsolutePath(path);winrt::handle file(::CreateFileW(absolute.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();auto observed=CheckpointArtifacts::Inspect(file.get());
        for(auto const& artifact:CheckpointArtifactStore::Artifacts(snapshot.Value))
            if(artifact.State!=CheckpointArtifactState::Deleted&&artifact.Origin==CheckpointArtifactOrigin::AcknowledgedCreation&&
                artifact.BackingIdentity==observed.Identity&&artifact.CreationTime==observed.Creation)return true;
        return false;
    }
    inline void RegisterCheckpointConfigurationImports(CheckpointArtifactRegistry& registry,std::wstring const& configuration,
        VirtualMachineConfiguration const& value,std::wstring const& workingDirectory)
    {
        CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto ledger=store.Read(guard);auto artifacts=CheckpointArtifactStore::Artifacts(ledger.Value);
        std::map<std::string,std::vector<CheckpointArtifact const*>> byIdentity;
        for(auto const& artifact:artifacts)if(artifact.State!=CheckpointArtifactState::Deleted)byIdentity[artifact.BackingIdentity].push_back(&artifact);
        auto owner=::GetAbsolutePath(configuration);
        for(auto const& reference:CheckpointConfigurationReferences(value,workingDirectory))if(reference.Kind==CheckpointArtifactKind::VirtualDisk)
        {
            bool external=false,topOwned=false;std::set<std::string> visited;std::size_t depth=0;
            for(auto path=reference.Path;;)
            {
                auto info=QueryCheckpointDisk(path);if(!visited.emplace(info.BackingIdentity).second||++depth>256)throw winrt::hresult_invalid_argument();
                if(auto found=byIdentity.find(info.BackingIdentity);found!=byIdentity.end())for(auto pointer:found->second)
                {
                    auto const& artifact=*pointer;
                    auto same=!::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(artifact.OwnerConfiguration).c_str()).c_str(),owner.c_str());
                    if(depth==1&&same&&artifact.Origin==CheckpointArtifactOrigin::AcknowledgedCreation)topOwned=true;
                    if(!same||!topOwned)external=true;
                }
                auto disk=CheckpointConsolidation::Open(path);auto type=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if(type==2||type==3)break;if(type!=4)throw winrt::hresult_not_implemented();path=CheckpointConsolidation::Parent(disk.get());
            }
            if(external)registry.RegisterExternalDisk(reference.Path);
        }
    }
    inline bool CompleteCheckpointArtifactPublication(std::wstring const& configuration,CheckpointCatalogSnapshot const& operation)noexcept
    {
        try
        {
            auto id=CanonicalNativeCheckpointId(operation.Value.at("Id").get<std::string>());CheckpointArtifactRegistry registry;
            registry.CompleteCreationOperation(id);
            registry.ReconcilePublishedRetirement(configuration,id,CheckpointArtifactWorkingDirectory());return true;
        }
        catch(...)
        {
            // The checkpoint is already committed. A retained artifact or
            // metadata failure must not prevent the original RAM continuation.
            ::OutputDebugStringW(L"Checkpoint publication completed; storage retirement remains pending verified maintenance.\n");return false;
        }
    }
    inline CheckpointCatalogSnapshot PublishCheckpointArtifactOperation(std::wstring const& configuration,CheckpointCatalogStore const& store,
        CheckpointCatalogSnapshot const& catalog,CheckpointCatalogSnapshot const& operation,nlohmann::json next,bool retainContinuationFence=false)
    {
        // Called with VM ownership held. No path from this global critical
        // section acquires VM ownership; catalog acquisition is always last.
        CheckpointArtifactStore::Guard guard;auto published=store.PublishOperation(catalog,operation,std::move(next));
        if(retainContinuationFence)return published;
        store.CompleteOperation(operation);if(!CompleteCheckpointArtifactPublication(configuration,operation))published.Value["ArtifactMaintenancePending"]=true;return published;
    }
}
