// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <optional>
#include <set>
#include <string>
#include <stdexcept>
namespace NanaBox::HostedCcg::Sharing
{
using Json=nlohmann::json;
inline void Require(bool value,char const* error){if(!value)throw std::runtime_error(error);}
inline bool Digest(std::string const& value)
{return value.size()==64&&value.find_first_not_of("0123456789abcdef")==std::string::npos;}
inline void Validate(Json const& services)
{
    std::set<std::string> epochs,leases;
    for(auto const& row:services)
    {
        Require(row.at("BindingReleased").is_boolean()&&row.at("AnchorEpoch").is_string()&&row.at("PolicyDigest").is_string(),"Invalid shared CCG binding");
        Require(epochs.insert(row.at("ChildEpoch").get<std::string>()).second&&leases.insert(row.at("ConsumerLease").get<std::string>()).second,"Duplicate shared CCG binding");
        auto const digest=row.at("PolicyDigest").get<std::string>();Require(digest.empty()||Digest(digest),"Invalid protected CCG policy digest");
        bool alias=row.at("AnchorEpoch")!=row.at("ChildEpoch");
        if(alias)Require(row.at("Action")=="Share"&&row.at("Phase")=="Installed"&&row.at("NativeHResult").is_null()&&row.at("ChildMayHaveSubmitted")==true&&Digest(digest),"Shared binding cannot claim a native mutation receipt");
        else Require(row.at("Action")!="Share","Native anchor cannot be an alias");
        if(row.at("Phase")=="Released")Require(row.at("BindingReleased")==true,"Removed native anchor retains a child binding");
    }
    for(auto const& row:services)if(row.at("AnchorEpoch")!=row.at("ChildEpoch"))
    {
        Json const* anchor=nullptr;for(auto const& candidate:services)if(candidate.at("ChildEpoch")==row.at("AnchorEpoch"))anchor=&candidate;
        Require(anchor&&anchor->at("AnchorEpoch")==anchor->at("ChildEpoch")&&anchor->at("PolicyDigest")==row.at("PolicyDigest"),"Shared CCG anchor identity changed");
        for(auto key:{"Parent","ServiceId","CcgId","CcgEpoch","OwnerSid"})Require(anchor->at(key)==row.at(key),"Shared CCG binding belongs to another native service");
        // A last-reference removal may settle before its alias-release metadata
        // commit. Such aliases remain pinned for metadata-only completion.

        if(anchor->at("Action")=="Install")Require(anchor->at("Phase")=="Installed"&&anchor->at("NativeHResult")==0u,"Shared CCG anchor has no successful installation receipt");
        else Require(anchor->at("Action")=="Remove"&&(anchor->at("BindingReleased")==true||row.at("BindingReleased")==true),"Shared CCG anchor has conflicting removal evidence");
    }
}
inline std::optional<std::string> FindInstalledAnchor(Json const& services,Json const& parent,std::string const& service,
    std::string const& credential,std::string const& epoch,std::string const& owner,std::string const& digest,std::string const& childEpoch)
{
    Validate(services);Require(Digest(digest),"Missing sealed CCG service policy digest");std::optional<std::string> result;
    for(auto const& row:services)
    {
        Require(row.at("ChildEpoch").get<std::string>()!=childEpoch,"CCG service intent already exists; inspect rather than retry");
        if(row.at("Parent")!=parent||row.at("ServiceId").get<std::string>()!=service)continue;
        if(row.at("AnchorEpoch")!=row.at("ChildEpoch"))continue;
        if(row.at("Phase")=="Released")continue;
        Require(row.at("Action")=="Install"&&row.at("Phase")=="Installed"&&row.at("NativeHResult")==0u,
            "Unknown native service installation cannot be shared");
        Require(row.at("CcgId").get<std::string>()==credential&&row.at("CcgEpoch").get<std::string>()==epoch&&
            row.at("OwnerSid").get<std::string>()==owner&&row.at("PolicyDigest").get<std::string>()==digest,
            "CCG parent service is reserved by another credential or sealed policy");
        Require(!result,"Duplicate native service anchors");result=row.at("ChildEpoch").get<std::string>();
    }
    return result;
}
inline bool OtherLiveReferences(Json const& services,Json const& selected)
{
    for(auto const& row:services)if(row.at("AnchorEpoch")==selected.at("AnchorEpoch")&&row.at("ChildEpoch")!=selected.at("ChildEpoch")&&row.at("BindingReleased")==false)return true;
    return false;
}
}
