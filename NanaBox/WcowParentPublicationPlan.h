// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox::WcowParentPublication
{
using Json=nlohmann::json;
inline void Require(bool ok,char const* why){if(!ok)throw std::runtime_error(why);}
// Trusted creator output: never deserialize this from a VM name or client
// configuration. The creator selects the Windows inbox-GCS boot path itself.
struct CreatorContract
{
    enum class Role { OrdinaryVm, WindowsInboxUtilityVm };
    Role Selected=Role::OrdinaryVm;
    bool Confidential=true;
};
inline void Validate(CreatorContract const& contract,Json const& document)
{
    Require(contract.Selected==CreatorContract::Role::WindowsInboxUtilityVm&&!contract.Confidential,
        "Only the explicit non-confidential Windows inbox utility-VM creator can publish");
    Require(document.is_object()&&document.contains("VirtualMachine")&&!document.contains("Container")&&
        !document.contains("HostedSystem"),"Not a utility VM create document");
    auto const& vm=document.at("VirtualMachine");
    Require(vm.at("GuestConnection").is_object()&&vm.at("Devices").at("VirtualSmb").is_object(),
        "Creator must actually configure GuestConnection and VirtualSmb");
    Require(document.at("SchemaVersion").at("Major")==2&&document.at("SchemaVersion").at("Minor").get<unsigned>()>=1,
        "Unsupported host schema");
}
// Effects is service/owner supplied: PersistIntent, CreateAndWait(exactDoc),
// QueryBasic, StartAndFinishBootstrap, BindParent(basic), CheckParent(parent),
// RegisterSlots(parent,exactDoc), Publish(record), MarkPublished(record).
// PersistIntent must use create-new semantics, before any native submission.
// A thrown/unknown native result leaves intent intact. There is NO replay path.
template<class Effects> Json Create(CreatorContract contract,Json exactDocument,
    std::string const& epoch,Effects& effects)
{
    Validate(contract,exactDocument);Require(!epoch.empty(),"Missing creator epoch");
    effects.PersistIntent(epoch,exactDocument);
    effects.CreateAndWait(exactDocument);
    effects.StartAndFinishBootstrap();
    auto basic=effects.QueryBasic();auto parent=effects.BindParent(basic);
    auto identity=parent.Describe();
    Require(basic.at("Id")==identity.at("KernelId")&&basic.at("Owner")==identity.at("NativeOwner")&&
        basic.at("RuntimeId")==identity.at("Instance").at("RuntimeId")&&
        basic.at("State")=="Running"&&basic.at("SystemType")=="VirtualMachine"&&
        exactDocument.at("Owner")==identity.at("NativeOwner"),"Create result does not match exact owned instance");
    effects.CheckParent(parent);
    effects.RegisterSlots(parent,exactDocument);
    Json record={{"Parent",identity},{"ParentEpoch",epoch},{"RuntimeKind","WcowUtilityVm"},
        {"GcsMode","HcsInboxGcs"},{"Confidential",false},{"CreateDocument",exactDocument}};
    effects.Publish(record);effects.CheckParent(parent);effects.MarkPublished(record);return record;
}
}
