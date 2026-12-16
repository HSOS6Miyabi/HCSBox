// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/ScopedGuestFilesystemShareStage.h"
#include <nlohmann/json.hpp>
#include <cassert>

using Json=nlohmann::json;
using namespace NanaBox::ScopedGuestFilesystemShare;

int main()
{
    ExistingApproval grant{"vm","alias",9,true,false,{"local"}};
    std::set<std::string> local{"local"};
    Json request={{"Version",1},{"Enabled",true},{"VmId","vm"},{"Alias","alias"},
        {"ExpectedRevision",9},{"Folder",Json::array({"data"})},{"Users",Json::array({"local"})},
        {"AcknowledgeGuestDataChanges",true}};
    auto stage=[&](Json const& previous,Json const& revision,Json const& selection)
    {return UpdateStage(previous,revision,selection,false,grant,local,"admin",123);};
    auto rejects=[](auto change)
    {
        try {change();} catch(std::invalid_argument const&) {return;}
        assert(false);
    };
    assert(StageSummary(Json(),9).at("Revision")==0);
    auto first=stage(Json(),0,request);
    assert(first.at("Policy").at("ReadOnly")==false);
    assert(first.at("Audit").at(0).at("ActorSid")=="admin");
    assert(first.at("Audit").at(0).at("TimeFileTimeUtc")==123);
    auto summary=StageSummary(first,9);
    assert(summary.at("Revision")==1&&summary.at("ApprovalCurrent")==true&&summary.at("Staged")==true);
    for(auto key:{"Enabled","Applied","WriterAuthorized","GuestRootPinned"})
    {
        assert(summary.at(key)==false);
        assert(first.at("Policy").at(key)==false);
    }
    assert(StageSummary(first,10).at("ApprovalCurrent")==false);
    rejects([&]{stage(first,0,request);});
    rejects([&]{stage(first,true,request);});
    auto bad=request;bad.erase("AcknowledgeGuestDataChanges");
    rejects([&]{stage(first,1,bad);});
    bad=request;bad["Enabled"]=false;
    rejects([&]{stage(first,1,bad);});
    bad=request;bad["Users"]=Json::array({"other"});
    rejects([&]{stage(first,1,bad);});
    bad=request;bad["ExpectedRevision"]=10;
    rejects([&]{stage(first,1,bad);});
    auto revoked=UpdateStage(first,Json(1),Json(),true,ExistingApproval{},local,"admin",124);
    assert(revoked.at("Revision")==2&&revoked.at("Policy").is_null());
    assert(revoked.at("Audit").at(1).at("Action")=="Revoke");
    assert(StageSummary(revoked,9).at("Staged")==false);
    rejects([&]{stage(revoked,1,request);});
    rejects([&]{UpdateStage(revoked,Json(2),Json(),true,ExistingApproval{},local,"admin",125);});
    grant.ReadOnly=true;
    rejects([&]{stage(revoked,2,request);});
    request["ReadOnly"]=true;
    auto ro=stage(revoked,2,request);
    assert(ro.at("Policy").at("RequestedOperations")==Json::array({"Read"}));
    for(unsigned i=3;i<20;++i)ro=stage(ro,i,request);
    assert(ro.at("Audit").size()==16&&ro.at("Audit").at(0).at("Revision")==5);
}
