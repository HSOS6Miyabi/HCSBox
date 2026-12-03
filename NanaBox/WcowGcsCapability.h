// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox::WcowGcsCapability
{
using Json=nlohmann::json;
inline constexpr char SourceRevision[]="d2eb0783cbd0beeb7e4060b69dd4230fc3548280";
inline Json Query(){return {{"PropertyTypes",Json::array({"GuestConnection"})}};}
inline void Require(bool value,char const* reason)
{if(!value)throw std::runtime_error(reason);}

// OS-free invocation admission, not a promise of guest-operation success.
// protectedCreation originates in the owned parent creation/catalog transaction,
// never in client JSON, an enumerated VM, or guest capabilities.
// RuntimeKind/GcsMode describe the creator's actual selected runtime path.
template<class Parent> Json Verify(Parent const& parent,Json const& properties,
    Json const& protectedCreation)
{
    auto const& c=protectedCreation;
    Require(c.is_object()&&c.at("Parent")==parent.Describe(),
        "WCOW parent creation record belongs to another instance");
    Require(c.value("RuntimeKind",std::string())=="WcowUtilityVm"&&
        c.value("GcsMode",std::string())=="HcsInboxGcs"&&
        !c.value("Confidential",true)&&!c.at("ParentEpoch").get<std::string>().empty(),
        "Parent was not created as a non-confidential WCOW inbox-GCS UVM");
    auto const& doc=c.at("CreateDocument");
    Require(doc.is_object()&&doc.contains("VirtualMachine")&&
        doc.at("VirtualMachine").is_object()&&!doc.contains("Container")&&
        doc.at("Owner")==parent.Describe().at("NativeOwner"),
        "Protected WCOW creation document does not describe the owned parent VM");
    auto const& hostSchema=doc.at("SchemaVersion");
    Require(hostSchema.at("Major").get<unsigned>()==2&&
        hostSchema.at("Minor").get<unsigned>()>=1,"Unsupported parent creation schema");
    // Parent host-side creation may use a newer schema than the minimal
    // guest storage payload. Do not demand guest support for host-only fields.
    Json schema={{"Major",2},{"Minor",1}};
    Require(properties.is_object()&&properties.contains("GuestConnectionInfo"),
        "HCS GuestConnection response absent");
    auto const& gc=properties.at("GuestConnectionInfo");
    // v4 is the implemented bridge baseline; another version requires an
    // explicit protocol implementation, not an image compatibility manifest.
    Require(gc.at("ProtocolVersion").get<unsigned>()==4,"Unsupported GCS protocol");
    Require(gc.at("GuestDefinedCapabilities").is_object(),"Malformed GCS capabilities");
    bool supported=false;
    for(auto const& version:gc.at("SupportedSchemaVersions"))
        if(version.at("Major").get<unsigned>()==2&&version.at("Minor").get<unsigned>()>=1)
            supported=true;
    Require(supported,"Guest did not negotiate the parent request schema range");
    // Public WCOW capabilities have no storage flag. Official WCOW disk/layer
    // request paths do not require one. Only the real Modify result proves
    // that the particular requested operation has been accepted/completed.
    return {{"Parent",parent.Describe()},{"ParentEpoch",c.at("ParentEpoch")},
        {"GuestConnectionInfo",gc},{"SchemaVersion",schema},
        {"InvocationAdmitted",true},{"StorageOperationAccepted",false}};
}
// Effects: CheckParent(), Parent(), QueryProperties(Query()),
// ReadProtectedCreation(). Ownership/epoch readers are service-controlled.
template<class Effects> Json Admit(Effects& effects)
{
    effects.CheckParent();auto parent=effects.Parent();
    auto properties=effects.QueryProperties(Query());
    auto creation=effects.ReadProtectedCreation();
    auto proof=Verify(parent,properties,creation);
    effects.CheckParent();Require(parent.Same(effects.Parent()),"Parent changed during GCS query");
    Require(creation==effects.ReadProtectedCreation(),"Parent creation epoch changed during query");
    return proof;
}
}
