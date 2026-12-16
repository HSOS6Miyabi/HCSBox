// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/AuthorizedGuestApprovalPage.h"
#include <nlohmann/json.hpp>
#include <cassert>
using Json=nlohmann::json;
using NanaBox::ReadAuthorizedGuestApprovalPage;

int main()
{
    auto denied=[](auto call){try { call(); }catch(std::exception const&){return;} assert(false);};
    Json rows=Json::array();
    auto empty=ReadAuthorizedGuestApprovalPage(rows,0);
    assert(empty.Rows.empty()&&!empty.HasNext()&&empty.Total==0);
    denied([&]{ReadAuthorizedGuestApprovalPage(rows,12);});
    for(unsigned i=0;i<12;++i)
        rows.push_back({{"Alias","vm"+std::to_string(i)},{"ReadOnly",i%2==0},
            {"Mounted",false},{"GuestPermissions",nullptr},{"Id","not rendered"}});
    auto first=ReadAuthorizedGuestApprovalPage(rows,0);
    assert(first.Rows.size()==12&&first.NextOffset==12&&!first.HasNext());
    assert(first.Rows.at(0).ApprovedReadOnly&&!first.Rows.at(1).ApprovedReadOnly);
    rows.push_back({{"Alias","vm12"},{"ReadOnly",false}});
    first=ReadAuthorizedGuestApprovalPage(rows,0);
    auto second=ReadAuthorizedGuestApprovalPage(rows,first.NextOffset);
    assert(first.HasNext()&&second.Rows.size()==1&&second.Rows.at(0).Alias=="vm12"&&!second.HasNext());
    assert(!second.Rows.at(0).ApprovedReadOnly); // Approval only, no mount/ACL input.
    denied([&]{ReadAuthorizedGuestApprovalPage(rows,1);});
    for(unsigned i=13;i<4096;++i)rows.push_back({{"Alias","vm"+std::to_string(i)},{"ReadOnly",true}});
    std::size_t offset=0;unsigned pages=0;
    do
    {
        auto page=ReadAuthorizedGuestApprovalPage(rows,offset);++pages;
        offset=page.NextOffset;
        if(!page.HasNext())break;
    } while (true);
    assert(offset==4096&&pages==342);
    rows[0]["ReadOnly"]=1;
    denied([&]{ReadAuthorizedGuestApprovalPage(rows,0);});
    rows.push_back({{"Alias","too many"},{"ReadOnly",true}});
    denied([&]{ReadAuthorizedGuestApprovalPage(rows,0);});
}
