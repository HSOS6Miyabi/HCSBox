// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemModel.h"
namespace NanaBox::HostedSystems
{
struct StartSnapshot
{
    std::string Id,Epoch,Phase;
    std::uint64_t Revision=0;
    bool DependenciesReleased=false;
};
// Effects supply protected catalog/native observations. This helper never
// retries a failed submission, reconstructs unknown work, or changes a parent.
template<class Effects> Json EnsureCreatedAndStart(Effects& effects)
{
    auto current=effects.Inspect();
    if(current.Phase=="Running")return effects.AlreadyRunning(current);
    if(current.Phase=="Created"){effects.CheckParent();return effects.Start(current);}
    if((current.Phase!="Registered"&&current.Phase!="Stopped")||!current.DependenciesReleased)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    effects.RequireOldChildAbsent(current);effects.CheckParent();
    auto created=effects.Create(current);
    if(created.Phase!="Created"||created.Id!=current.Id||created.Epoch==current.Epoch||created.Revision<=current.Revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    effects.CheckParent();return effects.Start(created);
}
}
