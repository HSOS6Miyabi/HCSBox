// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ScopedGuestFilesystemShareSettings.h"
#include <nlohmann/json.hpp>
#include <cassert>
using Json=nlohmann::json;
using namespace NanaBox::ScopedGuestFilesystemShare;

int main()
{
    auto denied=[](auto call){
        try { call(); } catch(std::exception const&) { return; }
        assert(false);
    };
    ExistingApproval const grant{"vm","alias",9,true,false,{"sid"}};
    auto share=Json{{"Version",1},{"Enabled",true},{"VmId","vm"},{"Alias","alias"},{"ExpectedRevision",9},
        {"Folder",Json::array({"data"})},{"Users",Json::array({"sid"})},{"ReadOnly",false}};
    auto preview=Preview(share,grant,{"sid"});
    preview["Success"]=true;
    ConfirmSettingsPreview(preview,share);
    for(auto const* key:{"WriterAuthorized","Enabled","Applied","GuestRootPinned"}){
        auto unexpected=preview;unexpected[key]=true;
        denied([&]{ConfirmSettingsPreview(unexpected,share);});
    }
    for(auto const* key:{"VmId","Users","Folder","ReadOnly","RequestedOperations","ApprovalRevision"}){
        auto wrong=preview;wrong[key]=nullptr;
        denied([&]{ConfirmSettingsPreview(wrong,share);});
    }
    share["AcknowledgeGuestDataChanges"]=true;
    auto record=UpdateStage(Json(),Json(0),share,false,grant,{"sid"},"admin",7);
    auto response=[&](Json const& value,std::uint64_t approvalRevision){
        auto reply=StageSummary(value,approvalRevision);reply["Success"]=true;reply["Id"]="vm";return reply;
    };
    auto stage=ReadSettingsStage(response(record,9),"vm");
    assert(stage.Staged&&stage.ApprovalCurrent&&stage.Revision==1);
    auto stale=ReadSettingsStage(response(record,10),"vm");
    assert(stale.Staged&&!stale.ApprovalCurrent);
    denied([&]{ReadSettingsStage(response(record,9),"other");});
    auto bad=response(record,9);bad["Staged"]=false;
    denied([&]{ReadSettingsStage(bad,"vm");});
    auto revoked=UpdateStage(record,Json(1),Json(),true,grant,{"sid"},"admin",8);
    stage=ReadSettingsStage(response(revoked,9),"vm");
    assert(!stage.Staged&&!stage.ApprovalCurrent&&stage.Revision==2);
}
