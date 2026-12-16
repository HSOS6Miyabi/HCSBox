// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/VirtualPciInspectionPresentation.h"
#include <iostream>
using namespace NanaBox::VirtualPciInspectionPresentation;
int main()
{
    int failures=0;
    auto check=[&](bool ok,char const* label){if(!ok){std::cerr<<label<<'\n';++failures;}};
    check(Current("PCI",2,"PCI",2,true),"allow exact current row");
    check(!Current("PCI",2,"pci",2,true),"never accept a spelling alias");
    check(!Current("PCI",2,"PCI",3,true),"ignore a stale generation after edit or navigation back");
    check(!Current("PCI",2,"PCI",2,false),"ignore a hidden or deleted row");
    check(!Current("",2,"",2,true),"no empty selection");
    check(Parse({{"Success",true}}).State==LedgerState::Unavailable,"old response is not attachment evidence");
    nlohmann::json reply={{"Success",true},{"Phase","NativeSucceeded"},{"MetadataCommitted",false},
        {"SelectedDeviceEvidence",{{"State","RecordedInOwnerLedger"}}}};
    auto pending=Parse(reply);
    check(pending.State==LedgerState::Recorded&&pending.PublicationPending,"show both ledger record and pending publication");
    reply["Phase"]="Committed";reply["MetadataCommitted"]=true;
    check(!Parse(reply).PublicationPending,"committed record is no longer publication-pending");
    reply["SelectedDeviceEvidence"]["State"]="NativeOutcomeUnknown";
    check(Parse(reply).State==LedgerState::UnknownOutcome,"map unknown without claiming absence");
    reply["Success"]=false;
    check(Parse(reply).State==LedgerState::Unavailable,"a failed response cannot present a selected result");
    return failures?1:0;
}
