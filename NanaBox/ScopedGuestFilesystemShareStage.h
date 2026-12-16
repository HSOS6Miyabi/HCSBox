// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ScopedGuestFilesystemSharePreview.h"
#include <limits>

namespace NanaBox::ScopedGuestFilesystemShare
{
    template<class Json> std::uint64_t StageRevision(Json const& value)
    {
        Require(value.is_number_integer()&&(value.is_number_unsigned()||value.template get<std::int64_t>()>=0),
            "Invalid scoped share revision");
        return value.template get<std::uint64_t>();
    }

    // This version describes admin intent only. Never feed Policy into a
    // runtime authorization or mount decision, even when ApprovalCurrent.
    template<class Json> Json StageSummary(Json const& prior,std::uint64_t approvalRevision)
    {
        auto revision=prior.is_null()?0:StageRevision(prior.at("Revision"));
        if(!prior.is_null())
            Require(revision&&prior.at("Version")==1&&prior.at("Audit").is_array()&&
                !prior.at("Audit").empty()&&prior.at("Audit").size()<=16&&
                (prior.at("Policy").is_null()||prior.at("Policy").is_object()),"Invalid stored scoped share");
        bool const staged=!prior.is_null()&&!prior.at("Policy").is_null();
        bool const current=staged&&approvalRevision&&StageRevision(prior.at("Policy").at("ApprovalRevision"))==approvalRevision;
        return {{"Revision",revision},{"Staged",staged},{"ApprovalCurrent",current},
            {"Enabled",false},{"Applied",false},{"WriterAuthorized",false},{"GuestRootPinned",false}};
    }

    template<class Json> Json UpdateStage(Json const& prior,Json const& expected,Json const& share,
        bool revoke,ExistingApproval const& approval,std::set<std::string> const& local,
        std::string const& actor,std::uint64_t time)
    {
        auto const summary=StageSummary(prior,approval.Revision);
        auto const revision=StageRevision(summary.at("Revision"));
        Require(StageRevision(expected)==revision,"Scoped share revision changed; inspect before making changes");
        Require(revision!=(std::numeric_limits<std::uint64_t>::max)(),"Scoped share revision is exhausted");
        Require(!actor.empty()&&actor.size()<=192&&time,"Scoped share audit identity unavailable");
        Json policy;
        if(!revoke)
        {
            Require(share.is_object()&&share.contains("AcknowledgeGuestDataChanges")&&
                share.at("AcknowledgeGuestDataChanges").is_boolean()&&
                share.at("AcknowledgeGuestDataChanges")==true,"Acknowledge that shared writes can modify existing guest data");
            auto selection=share;
            selection.erase("AcknowledgeGuestDataChanges");
            policy=Preview(selection,approval,local);
            Require(policy.contains("RequestedEnabled"),"Explicitly select the requested scoped share");
        }
        else
            Require(!prior.is_null()&&!prior.at("Policy").is_null(),"No staged scoped share to revoke");

        auto audit=prior.is_null()?Json::array():prior.at("Audit");
        if(audit.size()==16)audit.erase(audit.begin());
        audit.push_back({{"Action",revoke?"Revoke":"Stage"},{"Revision",revision+1},
            {"ActorSid",actor},{"TimeFileTimeUtc",time}});
        return {{"Version",1},{"Revision",revision+1},{"Policy",policy},{"Audit",audit}};
    }
    enum class HostExportEligibility
    {
        NoStage, ApprovalChanged, InvalidStage, DedicatedExportEvidenceMissing
    };

    // Reports only the pre-export blockers that can be established from two
    // protected catalog values. This never returns mount permission. Nothing
    // in the legacy owner Status or all-roots endpoints proves a pinned root.
    template<class Json> HostExportEligibility InspectHostExportEligibility(
        Json const& stage,ExistingApproval const& current)
    {
        if(stage.is_null())return HostExportEligibility::NoStage;
        try
        {
            auto const summary=StageSummary(stage,current.Enabled?current.Revision:0);
            if(summary.at("Staged")!=true)return HostExportEligibility::NoStage;
            if(summary.at("ApprovalCurrent")!=true)return HostExportEligibility::ApprovalChanged;
            auto const& policy=stage.at("Policy");
            auto const& users=policy.at("Users");
            // This set is the persisted selection, not proof of local account
            // liveness or token identity. Never use it to authorize a request.
            if(!users.is_array()||users.empty()||users.size()>64)return HostExportEligibility::InvalidStage;
            std::set<std::string> selected;
            for(auto const& value:users)
                if(!value.is_string()||!selected.insert(value.template get<std::string>()).second)
                    return HostExportEligibility::InvalidStage;
            Json const expected=Preview(Json{{"Version",1},{"Enabled",true},{"VmId",policy.at("VmId")},
                {"Alias",policy.at("Alias")},{"ExpectedRevision",policy.at("ApprovalRevision")},
                {"Folder",policy.at("Folder")},{"Users",users},{"ReadOnly",policy.at("ReadOnly")},
                {"Operations",policy.at("RequestedOperations")}},current,selected);
            return expected==policy?HostExportEligibility::DedicatedExportEvidenceMissing:HostExportEligibility::InvalidStage;
        }
        catch(std::exception const&) { return HostExportEligibility::InvalidStage; }
    }
    inline char const* HostExportBlocker(HostExportEligibility value) noexcept
    {
        switch(value)
        {
        case HostExportEligibility::NoStage:return "NoStage";
        case HostExportEligibility::ApprovalChanged:return "ApprovalChanged";
        case HostExportEligibility::DedicatedExportEvidenceMissing:return "DedicatedExportEvidenceMissing";
        default:return "InvalidStage";
        }
    }

}
