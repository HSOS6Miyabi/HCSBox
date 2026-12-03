// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGcsCapability.h"
#include "HcsHostedSystemParentLease.h"

namespace NanaBox::WcowGcsCapability
{
// Reads the real HCS GuestConnection property on the already scoped, pinned
// exact owned parent handle. This is not a new guest protocol connection.
inline Json QueryNative(HostedSystems::ParentLease& parent)
{
    auto handle=parent.Handle();auto text=winrt::to_hstring(Query().dump());
    HcsWorkflows::Operation operation;
    winrt::check_hresult(::HcsGetComputeSystemProperties(handle,operation.get(),text.c_str()));
    operation.MarkSubmitted();HcsWorkflows::Document result;
    winrt::check_hresult(operation.Wait(10000,result));
    auto properties=result.Parse();parent.Check();return properties;
}
// Reader returns the protected parent creation transaction/catalog record.
// No image hash catalog or separate storage feature manifest is required.
class NativeEffects
{
    HostedSystems::ParentLease& Lease;
    std::function<Json()> CreationReader;
public:
    NativeEffects(HostedSystems::ParentLease& lease,std::function<Json()> creation)
        :Lease(lease),CreationReader(std::move(creation))
    {if(!CreationReader)throw winrt::hresult_invalid_argument();}
    void CheckParent(){Lease.Check();}
    HostedSystems::ParentIdentity Parent()const{return Lease.Get();}
    Json QueryProperties(Json const& query)
    {Require(query==Query(),"Only GuestConnection query is supported");return QueryNative(Lease);}
    Json ReadProtectedCreation(){return CreationReader();}
};
}
