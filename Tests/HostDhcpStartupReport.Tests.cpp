#include <nlohmann/json.hpp>
#include "../NanaBox/HostDhcpLeaseEvidence.h"

int main()
{
    using NanaBox::HostNatDhcp::LeaseEvidence::ReadStartupReport;
    using Json=nlohmann::json;
    Json good{{"State","DhcpRunning"},{"Revision",4},{"DhcpLeaseStartup",{
        {"Revision",4},{"Restored",true},{"Retained",3},{"Expired",1},{"Quarantined",2}}}};
    auto report=ReadStartupReport(good);
    if(!report||!report->Restored||report->Retained!=3||report->Expired!=1||report->Quarantined!=2)return 1;
    auto altered=good;altered["DhcpLeaseStartup"].erase("Restored");
    if(ReadStartupReport(altered))return 2;
    altered=good;altered["DhcpLeaseStartup"]["Revision"]=4.0;
    if(ReadStartupReport(altered))return 3;
    altered=good;altered["DhcpLeaseStartup"]["Revision"]=3;
    if(ReadStartupReport(altered))return 4;
    altered=good;altered["DhcpLeaseStartup"]["Quarantined"]=4;
    if(ReadStartupReport(altered))return 5;
    altered=good;altered["DhcpLeaseStartup"]["Restored"]=false;
    if(ReadStartupReport(altered))return 6;
    altered["DhcpLeaseStartup"]={{"Revision",4},{"Restored",false},{"Retained",0},{"Expired",0},{"Quarantined",0}};
    report=ReadStartupReport(altered);
    if(!report||report->Restored)return 7;
    altered["State"]="DhcpStopped";
    if(ReadStartupReport(altered))return 8;
    altered=good;altered["DhcpLeaseStartup"]["Expired"]=-1;
    if(ReadStartupReport(altered))return 9;
}
