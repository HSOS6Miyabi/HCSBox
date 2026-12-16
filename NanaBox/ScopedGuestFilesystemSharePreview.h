// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace NanaBox::ScopedGuestFilesystemShare
{
    inline void Require(bool ok,char const* message)
    {
        if(!ok)throw std::invalid_argument(message);
    }

    // A portable relative component syntax for review only. Actual access
    // requires the guest to pin the chosen directory under its authorized root.
    inline bool FolderComponent(std::string_view component)
    {
        if(component.empty()||component.size()>128||component=="."||component==".."||
            component.front()=='.'||component.back()=='.')return false;
        return std::all_of(component.begin(),component.end(),[](char c) {
            return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||
                c=='_'||c=='-'||c=='.';
        });
    }

    struct ExistingApproval
    {
        std::string VmId, GuestAlias;
        std::uint64_t Revision;
        bool Enabled, ReadOnly;
        std::vector<std::string> ApprovedUsers;
    };

    template<class Json>
    Json Preview(Json const& input,ExistingApproval const& grant,std::set<std::string> const& localUsers)
    {
        Require(input.is_object(),"Select one scoped guest filesystem share");
        for(auto const& [key,value]:input.items())
        {
            (void)value;
            Require(key=="Version"||key=="Enabled"||key=="VmId"||key=="Alias"||
                key=="ExpectedRevision"||key=="Folder"||key=="Users"||key=="ReadOnly"||key=="Operations",
                "Unexpected scoped share field");
        }
        Require(input.at("Version").is_number_integer()&&input.at("Version")==1,"Invalid scoped share version");
        if(input.contains("Enabled"))Require(input.at("Enabled").is_boolean(),"Enabled must be Boolean");
        if(!input.value("Enabled",false))
            return {{"Version",1},{"Enabled",false},{"PreviewOnly",true},{"Applied",false},{"WriterAuthorized",false}};
        auto const& revision=input.at("ExpectedRevision");
        Require(revision.is_number_integer()&&(revision.is_number_unsigned()||revision.template get<std::int64_t>()>=0),
            "Invalid scoped share approval revision");
        Require(grant.Enabled&&grant.Revision&&revision.template get<std::uint64_t>()==grant.Revision&&
            input.at("VmId")==grant.VmId&&input.at("Alias")==grant.GuestAlias,
            "Existing filesystem approval does not match the scoped share");
        if(input.contains("ReadOnly"))Require(input.at("ReadOnly").is_boolean(),"ReadOnly must be Boolean");
        bool const readOnly=input.value("ReadOnly",false);
        Require(!grant.ReadOnly||readOnly,"Existing approval is read-only; choose the read-only opt-out");
        auto operations=input.value("Operations",readOnly?Json::array({"Read"}):Json::array({"Read","Write","Append"}));
        Require(operations.is_array()&&!operations.empty()&&operations.size()<=3,"Choose bounded scoped file operations");
        std::set<std::string> chosenOperations;
        for(auto const& item:operations)
        {
            auto operation=item.template get<std::string>();
            Require((operation=="Read"||(!readOnly&&(operation=="Write"||operation=="Append")))&&
                chosenOperations.emplace(operation).second,"Unsupported or duplicate scoped file operation");
        }
        Require(chosenOperations.count("Read")!=0,"Scoped shares require Read; writes are optional");
        Require(readOnly||chosenOperations.size()>1,"Choose read-only for a Read-only operation set");
        auto const& folder=input.at("Folder");
        Require(folder.is_array()&&!folder.empty()&&folder.size()<=16,"Choose a bounded guest subdirectory");
        for(auto const& part:folder)
            Require(part.is_string()&&FolderComponent(part.template get<std::string>()),"Invalid guest subdirectory component");
        auto const& users=input.at("Users");
        Require(users.is_array()&&!users.empty()&&users.size()<=64,"Choose explicit local Windows accounts");
        std::set<std::string> selected;
        for(auto const& item:users)
        {
            auto sid=item.template get<std::string>();
            Require(!sid.empty()&&sid.size()<=192&&localUsers.count(sid)&&
                std::find(grant.ApprovedUsers.begin(),grant.ApprovedUsers.end(),sid)!=grant.ApprovedUsers.end()&&
                selected.emplace(sid).second,"Choose distinct local accounts within the existing approval");
        }
        return {{"Version",1},{"Enabled",false},{"RequestedEnabled",true},{"PreviewOnly",true},
            {"Applied",false},{"WriterAuthorized",false},{"GuestRootPinned",false},
            {"VmId",grant.VmId},{"Alias",grant.GuestAlias},{"ApprovalRevision",grant.Revision},
            {"Folder",folder},{"Users",selected},{"ReadOnly",readOnly},
            {"RequestedOperations",operations}};
    }
}
