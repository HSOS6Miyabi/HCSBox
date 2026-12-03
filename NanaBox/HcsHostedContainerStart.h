// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerManagement.h"
#include "HcsContainerCredentialGuardService.h"
#include "HcsHostedContainerStartPolicy.h"
namespace NanaBox::HostedSystems
{
class NativeStartEffects
{
    StartSnapshot Selected;
    Json Status;
    HcsContainers::HcsContainerConfiguration Configuration;
public:
    explicit NativeStartEffects(StartSnapshot selected):Selected(std::move(selected)){}
    StartSnapshot Inspect()
    {
        ContainerCCG::ReconcileCredentialResumeForContainer({Selected.Id,Selected.Epoch,Selected.Revision});
        Status=HcsContainers::Execute({{"Version",1},{"Action","HcsContainerStatus"},{"Id",Selected.Id},{"ExpectedEpoch",Selected.Epoch}});
        auto const& item=Status.at("Container");
        if(HcsLayers::Unsigned(Status.at("Revision"))!=Selected.Revision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Configuration=HcsContainers::HcsContainerConfiguration::Parse(item.at("Configuration"));
        if(!Configuration.IsHosted())throw winrt::hresult_invalid_argument();
        auto result=Selected;result.Phase=item.at("Phase");
        HcsLayers::Store store;auto catalog=HcsContainers::Catalog::Read(store);catalog.RequireRevision(result.Revision);
        (void)catalog.Find(result.Id,HcsContainers::CallerSid(),result.Epoch);
        auto dependencies=Dependencies::Read(store);bool found=false;
        for(auto const& child:dependencies.Snapshot().at("Children"))if(child.at("ChildId")==result.Id)
        {found=true;result.DependenciesReleased=child.at("Phase")=="Released";}
        if(!found)result.DependenciesReleased=result.Phase=="Registered"&&item.at("RuntimeId")=="";
        return result;
    }
    void RequireOldChildAbsent(StartSnapshot const&)
    {if(!Status.at("Observation").is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));}
    void CheckParent(){(void)ResolveParent(Configuration);}
    StartSnapshot Create(StartSnapshot const& selected)
    {
        auto credentialed=ContainerCCG::ResumeOwnedContainerCredential({selected.Id,selected.Epoch,selected.Revision});
        if(credentialed)
        {
            if(!credentialed->value("Success",false))throw winrt::hresult_error(E_PENDING);
            return {credentialed->at("ContainerId"),credentialed->at("ContainerEpoch"),"Created",
                HcsLayers::Unsigned(credentialed->at("ContainerRevision")),false};
        }
        auto result=HcsContainers::Execute({{"Version",1},{"Action","HcsContainerCreate"},{"Id",selected.Id},
            {"ExpectedEpoch",selected.Epoch},{"ExpectedRevision",selected.Revision},{"Confirmed",true}});
        if(!result.value("Success",false))throw winrt::hresult_error(E_PENDING);
        auto const& item=result.at("Container");
        return {item.at("Id"),item.at("Epoch"),item.at("Phase"),HcsLayers::Unsigned(result.at("Revision")),false};
    }
    Json Start(StartSnapshot const& selected)
    {
        return HcsContainers::Execute({{"Version",1},{"Action","HcsContainerStart"},{"Id",selected.Id},
            {"ExpectedEpoch",selected.Epoch},{"ExpectedRevision",selected.Revision},{"Confirmed",true}});
    }
    Json AlreadyRunning(StartSnapshot const&)
    {
        CheckParent();
        if(Status.at("Observation").is_null()||Status.at("Observation").at("State")!="Running")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));return Status;
    }
};
inline Json StartHostedContainer(std::string const& id,std::string const& epoch,std::uint64_t revision)
{NativeStartEffects effects({id,epoch,{},revision,false});return EnsureCreatedAndStart(effects);}
}
