// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/VirtualPciLiveRequest.h"
#include <iostream>
using namespace NanaBox;
int main()
{
    int failures=0;
    auto check=[&](bool ok,char const* label){if(!ok){std::cerr<<label<<'\n';++failures;}};
    VirtualPciConfiguration ledger;
    ledger.Devices.emplace("DisplayPci",VirtualPciDeviceConfiguration{});
    auto read=[&](std::string const& id,std::string const& pending={},bool exited=false)
    {return DescribeVirtualPciSelection(id,ledger,pending,exited);};
    auto verified=read("DisplayPci");
    check(verified.at("State")=="RecordedInOwnerLedger"&&!verified.contains("InstanceId"),"recorded exact spelling, no repeated request ID");
    check(read("DisplayPci","DisplayPci").at("State")=="NativeOutcomeUnknown","pending removal does not imply present");
    check(read("NewPci","NewPci").at("State")=="NativeOutcomeUnknown","pending addition does not imply absent");
    check(read("DisplayPci","NewPci").at("State")=="RecordedInOwnerLedger","unrelated operation does not taint selection");
    check(read("NewPci").at("State")=="NotInOwnerLedger","absence from ledger only");
    check(read("displaypci").at("State")=="InstanceSpellingMismatch","no case alias binding");
    check(read("newpci","NewPci").at("State")=="InstanceSpellingMismatch","no case alias of a pending ID");
    check(read("DisplayPci","DisplayPci",true).at("State")=="EpochExited","exit does not report a live state");
    check(verified.at("HostSelection")=="NotQueried" && verified.at("KernelDeviceReadback")=="NotQueried" &&
        verified.at("GuestDeviceReadback")=="NotQueried" && verified.at("GuestWorkload")=="NotVerified",
        "ledger success never promotes guest readiness or workload");
    bool invalid=false;try{(void)read("a/b");}catch(std::invalid_argument const&){invalid=true;}
    check(invalid,"reject an untyped instance ID");
    auto config=VirtualPciSelectedPublication("DisplayPci","DisplayPci","NativeSucceeded",false);
    check(config&&std::string_view(config)=="ConfigurationCommitUnconfirmed","pending commit belongs to the stored request");
    auto journal=VirtualPciSelectedPublication("DisplayPci","DisplayPci","Committed",true);
    check(journal&&std::string_view(journal)=="FinalJournalPublicationUnconfirmed","commit callback returned but final journal write is unconfirmed");
    auto committed=VirtualPciSelectedPublication("DisplayPci","DisplayPci","Committed",false);
    check(committed&&std::string_view(committed)=="Committed","resolved selected journal");
    check(!VirtualPciSelectedPublication("DisplayPci","NewPci","NativeSucceeded",true),"unrelated journal operation never labels selected device");
    check(!VirtualPciSelectedPublication("displaypci","DisplayPci","Committed",true),"case alias never inherits pending publication");
    check(!VirtualPciSelectedPublication("DisplayPci","DisplayPci","Submitted",true),"submitted is not publication evidence");
    return failures?1:0;
}
