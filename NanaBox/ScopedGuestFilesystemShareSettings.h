// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ScopedGuestFilesystemShareStage.h"

namespace NanaBox::ScopedGuestFilesystemShare
{
    template<class Json> void RequireInert(Json const& reply)
    {
        Require(reply.at("Success").is_boolean()&&reply.at("Success")==true,"Scoped sharing result unavailable");
        for(auto key:{"Enabled","Applied","WriterAuthorized","GuestRootPinned"})
            Require(reply.at(key).is_boolean()&&reply.at(key)==false,"Unexpected scoped sharing result");
    }

    struct SettingsStageState { std::uint64_t Revision; bool Staged,ApprovalCurrent; };

    template<class Json> SettingsStageState ReadSettingsStage(Json const& reply,std::string const& id)
    {
        RequireInert(reply);
        Require(reply.at("Id")==id,"Scoped share result is for a different registration");
        auto revision=StageRevision(reply.at("Revision"));
        auto const& staged=reply.at("Staged");
        auto const& current=reply.at("ApprovalCurrent");
        Require(staged.is_boolean()&&current.is_boolean()&&
            (staged!=true||revision!=0)&&(current!=true||staged==true),"Invalid scoped sharing stage");
        return {revision,staged==true,current==true};
    }

    template<class Json> Json CanonicalSettingsAccounts(Json const& input)
    {
        Require(input.is_array()&&!input.empty()&&input.size()<=64,"Choose between one and 64 approved local accounts");
        std::set<std::string> accounts;
        for (auto const& value:input)
        {
            Require(value.is_string(),"Invalid scoped share account");
            auto sid=value.template get<std::string>();
            Require(!sid.empty()&&sid.size()<=192&&accounts.emplace(std::move(sid)).second,
                "Choose distinct approved local accounts");
        }
        return accounts;
    }

    template<class Json> void ConfirmSettingsPreview(Json const& reply, Json const& selected)
    {
        RequireInert(reply);
        Require(reply.at("RequestedEnabled")==true&&reply.at("PreviewOnly")==true&&
            reply.at("VmId")==selected.at("VmId")&&reply.at("Alias")==selected.at("Alias")&&
            reply.at("ApprovalRevision")==selected.at("ExpectedRevision")&&reply.at("Folder")==selected.at("Folder")&&
            CanonicalSettingsAccounts(reply.at("Users"))==CanonicalSettingsAccounts(selected.at("Users"))&&reply.at("ReadOnly")==selected.at("ReadOnly")&&
            reply.at("RequestedOperations")== (selected.at("ReadOnly")==true?Json::array({"Read"}):Json::array({"Read","Write","Append"})),
            "The scoped preview did not match the selected folder, account or mode");
    }
}
