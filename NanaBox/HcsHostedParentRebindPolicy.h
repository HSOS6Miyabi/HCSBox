// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemModel.h"
namespace NanaBox::HostedSystems
{
// Only the protected creation archives and fresh authenticated parent proof
// enter this policy. The backend separately proves inactive child + released
// dependencies; none of these records is accepted from management JSON.
inline void RequireRebindBinding(Selection const& original,Selection const& selected,std::string const& ownerSid,
    Json const& originalRecord,Json const& currentRecord,ParentIdentity const& currentParent)
{
    auto before=ParentIdentity::ReadProtected(originalRecord.at("Parent"));
    auto after=ParentIdentity::ReadProtected(currentRecord.at("Parent"));
    if(original.ManagedId!=selected.ManagedId||before.ManagedId!=original.ManagedId||
        after.ManagedId!=selected.ManagedId||before.OwnerSid!=ownerSid||after.OwnerSid!=ownerSid||
        !after.Same(currentParent))throw winrt::hresult_access_denied();
    RuntimeControlDetail::RequireInstance(original.Instance,before.Instance);
    RuntimeControlDetail::RequireInstance(selected.Instance,after.Instance);
    auto const& binding=originalRecord.at("ConfigBinding");
    if(binding!=currentRecord.at("ConfigBinding")||binding.at("ManagedId")!=original.ManagedId||
        binding.at("OwnerSid")!=ownerSid||binding.at("CreatorRole")!="WcowUtilityVm"||
        binding.at("NamespaceId")!=before.NamespaceId||binding.at("NamespaceId")!=after.NamespaceId||
        !binding.at("Settings").is_object()||binding.at("SnapshotPath").get<std::string>().empty())
        throw winrt::hresult_access_denied();
}
}
