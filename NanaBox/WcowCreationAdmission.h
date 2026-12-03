// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"
#include "HcsHostedSystemMutationGate.h"
#include <memory>

namespace NanaBox::WcowParentPublication
{
// The worker calls this after protected registration resolution, BEFORE it
// allocates a fresh native identity or creates/copies any utility-VM assets.
// Recipe, namespace, epoch and native ID changes cannot escape ManagedId.
inline void RequireNoUnfinishedCreation(HcsLayers::Store const& store,std::string const& managedId)
{
    auto managed=CanonicalNativeCheckpointId(managedId);
    auto prefix="wcow-create."+managed+".";
    for(auto const& entry:std::filesystem::directory_iterator(store.RootPath()))
    {
        auto name=winrt::to_string(entry.path().filename().wstring());
        if(name.rfind(prefix,0)!=0||entry.path().extension()!=L".json")continue;
        auto record=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(entry.path(),4*1024*1024));
        auto recorded=record.contains("Parent")?record.at("Parent").at("ManagedId"):record.at("ManagedId");
        if(recorded!=managed||!record.at("Phase").is_string())throw winrt::hresult_access_denied();
        // Published is the existing journal's sole completed create state.
        // CreateIntent includes submitted, unknown and interrupted outcomes.
        // No native absence query, timestamp or caller claim retires it.
        if(record.at("Phase")!="Published")
            throw winrt::hresult_error(E_PENDING,
                L"A previous utility-VM creation has an unresolved outcome. Resolve that managed creation epoch before starting another one.");
    }
}

class CreationAdmission
{
    std::unique_ptr<HostedSystems::MutationGate> Gate;
public:
    explicit CreationAdmission(std::string const& managedId)
    {
        auto managed=CanonicalNativeCheckpointId(managedId);
        HcsLayers::Store store;
        Gate=std::make_unique<HostedSystems::MutationGate>(managed);
        RequireNoUnfinishedCreation(store,managed);
        // Store's short lock ends here; ManagedGate remains until Start and
        // publication finish (or unwind), including native unknown outcomes.
    }
    CreationAdmission(CreationAdmission const&)=delete;
    CreationAdmission& operator=(CreationAdmission const&)=delete;
};
}
