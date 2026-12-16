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
    check(Parse(reply).Publication==PublicationState::NotReported,"legacy owner-wide NativeSucceeded is not selected-instance proof");
    reply["SelectedDeviceEvidence"]["PublicationState"]="ConfigurationCommitUnconfirmed";
    auto pending=Parse(reply);
    check(pending.State==LedgerState::Recorded&&pending.Publication==PublicationState::ConfigurationCommitUnconfirmed,
        "selected configuration commit remains unconfirmed");
    reply["Phase"]="Committed";
    reply["JournalPublicationPending"]=true;
    reply["SelectedDeviceEvidence"]["PublicationState"]="FinalJournalPublicationUnconfirmed";
    check(Parse(reply).Publication==PublicationState::FinalJournalPublicationUnconfirmed,
        "configuration completed but final selected journal write is unconfirmed");
    reply["JournalPublicationPending"]=false;reply["MetadataCommitted"]=true;
    reply["SelectedDeviceEvidence"]["PublicationState"]="Committed";
    check(Parse(reply).Publication==PublicationState::Committed,"exact selected publication committed");
    reply["SelectedDeviceEvidence"]["State"]="NotInOwnerLedger";
    check(Parse(reply).Publication==PublicationState::Committed,"exact completed removal can be absent from ledger");
    reply["SelectedDeviceEvidence"]["State"]="NativeOutcomeUnknown";
    auto unknown=Parse(reply);
    check(unknown.State==LedgerState::UnknownOutcome&&unknown.Publication==PublicationState::NotReported,
        "unresolved native outcome does not claim committed metadata");
    reply["SelectedDeviceEvidence"]["State"]="RecordedInOwnerLedger";
    reply["SelectedDeviceEvidence"]["PublicationState"]=true;
    check(Parse(reply).Publication==PublicationState::NotReported,"unsupported publication field is not evidence");
    reply["Success"]=false;
    check(Parse(reply).State==LedgerState::Unavailable,"a failed response cannot present a selected result");
    return failures?1:0;
}
