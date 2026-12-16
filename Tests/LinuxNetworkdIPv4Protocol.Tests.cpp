// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/LinuxNetworkdIPv4Protocol.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
using namespace NanaBox::LinuxNetworkdIPv4;
template<class F> bool Denied(F f){try{f();}catch(std::exception const&){return true;}return false;}
int main()
{
    char dirName[]="/tmp/hcs-networkd-wire-XXXXXX";
    if(!mkdtemp(dirName))return 2;
    struct Cleanup {char const* Name;~Cleanup(){std::error_code e;std::filesystem::remove_all(Name,e);}} cleanup{dirName};
    Fd dir(open(dirName,O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    unsigned checks=0,failures=0;
    auto check=[&](bool result,char const* name){++checks;if(!result){++failures;std::cerr<<name<<'\n';}};
    std::string mac="021122334455";
    Link link{mac,"guest0",7};
    Json report={{"Index",7},{"Name","guest0"},{"HardwareAddress","02:11:22:33:44:55"},
        {"AdministrativeState","configured"},{"NetworkFile","/etc/systemd/network/"+ManagedFilename(mac)},
        {"NetworkFileDropins",Json::array()}};
    auto fixture=Build(Intent{"SystemdNetworkd","Persistent",mac,"Dhcp",{},{},0,{}});
    Json request={{"AdapterMac",mac},{"InterfaceIndex",7}};
    unsigned probes=0;
    bool loseAfterPublish=false, unavailable=false;
    unsigned changeAddressAtProbe=0;
    auto resolve=[&](unsigned,std::string const&){return link;};
    auto describe=[&](unsigned){
        ++probes;
        if(unavailable)throw std::runtime_error("mock absent manager");
        auto result=report;
        if(probes==changeAddressAtProbe)
        {
            result["Addresses"][0]["Address"]=Json::array({192,168,8,3});
            result["Addresses"][0]["AddressString"]="192.168.8.3";
        }
        if(loseAfterPublish && Read(dir.Value,fixture)!=fixture.Contents)
            result["AdministrativeState"]="unmanaged";
        return DecodeDescribe(Json{{"type","s"},{"data",Json::array({result.dump()})}}.dump());
    };
    auto hash=[](std::string const& value){
        std::ostringstream out;out<<std::hex<<std::setw(64)<<std::setfill('0')<<std::hash<std::string>{}(value);
        return out.str();
    };
    auto dispatch=[&](auto action,auto settings,bool core=true,bool parent=true){
        return Dispatch(core,parent,action,settings,dir.Value,resolve,describe,hash);
    };
    check(Denied([&]{dispatch("Inspect",request,true,false);})&&probes==0,"non-parent request cannot inspect");
    check(Denied([&]{dispatch("Inspect",request,false,true);})&&probes==0,"non-core request cannot inspect");
    auto reason=[&]{
        auto result=dispatch("Inspect",request);
        if(result.at("SaveForNextReload")!=false||result.at("RuntimeChanged")!=false||
            result.at("ProvisioningAvailable")!=false||result.at("OwnedSelectedProfile")!=false||
            result.contains("Revision")||result.contains("ObservedIPv4"))
            throw std::runtime_error("setup readiness authorized work");
        return result.at("SetupReadiness").at("Reason");
    };
    check(reason()=="ProfileMissing"&&!Read(dir.Value,fixture),"missing profile is diagnosed without bootstrapping");
    auto missing=Dispatch(true,true,"Inspect",request,-1,resolve,describe,hash);
    check(missing.at("SetupReadiness").at("Reason")=="ProfileDirectoryMissing"&&missing.at("RuntimeChanged")==false,
        "missing directory is diagnosed without creating directory or file");
    report["AdministrativeState"]="unmanaged";
    report.erase("NetworkFile");
    check(reason()=="UnmanagedByNetworkdOnly","networkd unmanaged state never authorizes remote provisioning");
    check(!dispatch("Inspect",request).contains("InitialPreparation"),"missing interface type does not authorize even a draft");
    report["Type"]="ether";
    auto draftEvidence=dispatch("Inspect",request);
    check(draftEvidence.at("InitialPreparation").at("Available")==true &&
        draftEvidence.at("InitialPreparation").at("OtherManagerOwnershipVerified")==false &&
        !draftEvidence.contains("Revision") && draftEvidence.at("SaveForNextReload")==false,
        "unmanaged Ethernet with no selected/candidate file offers separate read-only draft revision");
    auto prepare=request;
    prepare.update(Json{{"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","InitialDraft"},
        {"Mode","Dhcp"},{"ExpectedPreparationRevision",draftEvidence.at("InitialPreparation").at("Revision")}});
    auto draft=dispatch("PrepareInitialProfile",prepare);
    check(draft.at("Prepared")==true && draft.at("Written")==false && draft.at("AdminInstallAuthorized")==false &&
        draft.at("OtherManagerOwnershipVerified")==false && draft.at("Filename")==fixture.Filename &&
        draft.at("Contents")==fixture.Contents && !Read(dir.Value,fixture),"DHCP draft is canonical data only");
    check(Denied([&]{dispatch("PrepareInitialProfile",prepare,true,false);}),"non-parent cannot render a candidate");
    auto badDraft=prepare;badDraft["Path"]="/tmp/override";
    check(Denied([&]{dispatch("PrepareInitialProfile",badDraft);}),"draft cannot accept a path");
    badDraft=prepare;badDraft["ExpectedPreparationRevision"]=std::string(64,'0');
    check(Denied([&]{dispatch("PrepareInitialProfile",badDraft);}),"stale preparation revision rejected");
    auto staticDraft=prepare;
    staticDraft.update(Json{{"Mode","Static"},{"Address","192.168.8.2"},{"PrefixLength",24},
        {"Gateway","192.168.8.1"},{"DnsServers",Json::array({"1.1.1.1"})}});
    check(dispatch("PrepareInitialProfile",staticDraft).at("Contents").get<std::string>().find("Address=192.168.8.2/24\n")!=
        std::string::npos && !Read(dir.Value,fixture),"static draft is normalized without a file or network change");
    staticDraft["Address"]="192.168.8.2\nDHCP=ipv4";
    check(Denied([&]{dispatch("PrepareInitialProfile",staticDraft);}),"draft cannot inject profile syntax");
    report["NetworkFile"]="/etc/systemd/network/foreign.network";
    check(Denied([&]{dispatch("PrepareInitialProfile",prepare);})&&!Read(dir.Value,fixture),
        "selected foreign profile appearing after inspection invalidates the draft");
    report.erase("NetworkFile");
    Publish(dir.Value,fixture,fixture.Contents,false);
    check(Denied([&]{dispatch("PrepareInitialProfile",prepare);}),"existing candidate cannot be rendered as initial setup");
    unlinkat(dir.Value,fixture.Filename.c_str(),0);
    auto fakeSave=prepare;fakeSave["ExpectedRevision"]=fakeSave.at("ExpectedPreparationRevision");
    fakeSave.erase("ExpectedPreparationRevision");fakeSave["Timing"]="NextReload";
    check(Denied([&]{dispatch("SaveForNextReload",fakeSave);})&&!Read(dir.Value,fixture),
        "preparation revision cannot unlock Save or create a profile");
    report["AdministrativeState"]="configured";
    report["NetworkFile"]="/etc/systemd/network/"+ManagedFilename(mac);
    unavailable=true;
    check(reason()=="ManagerEvidenceUnavailable","missing manager is reported without guessing");
    unavailable=false;
    Json fakeSeed={{"AdapterMac",mac},{"InterfaceIndex",7},{"ExpectedRevision",std::string(64,'a')},
        {"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","NextReload"},{"Mode","Dhcp"}};
    check(Denied([&]{dispatch("SaveForNextReload",fakeSeed);})&&!Read(dir.Value,fixture),
        "typed Save cannot seed a missing file even with a syntactically valid revision");
    auto foreignFilename=std::filesystem::path(dirName)/fixture.Filename;
    {std::ofstream f(foreignFilename); f<<"foreign"; }
    check(reason()=="ProfileUnsafeOrForeign"&&std::filesystem::file_size(foreignFilename)==7,
        "foreign candidate file is diagnosed without touching it");
    std::filesystem::remove(foreignFilename);
    Publish(dir.Value,fixture,fixture.Contents,false); // Fixture only, not allowed by the wire.
    auto first=dispatch("Inspect",request);
    check(first.at("OwnedSelectedProfile")==true,"managed selected IPv4 profile inspected");
    check(first.at("ObservedIPv4").at("Status")=="Unverified"&&first.at("ObservedIPv4").at("DhcpAddressObserved")==false,
        "missing networkd address evidence never verifies a DHCP lease or runtime apply");
    auto addr=Json{{"Family",2},{"Address",Json::array({192,168,8,2})},{"AddressString","192.168.8.2"},
        {"PrefixLength",24},{"Flags",0},{"ConfigState","configured"},{"ConfigSource","DHCPv4"}};
    auto bare=report;
    report["Addresses"]=Json::array({addr});
    auto dhcp=dispatch("Inspect",request);
    check(dhcp.at("ObservedIPv4").at("Status")=="DhcpAddressObserved"&&dhcp.at("Revision")==first.at("Revision"),
        "authenticated inspection witnesses DHCPv4 address without changing persistent revision");
    report["Addresses"][0]["Flags"]=64;
    check(dispatch("Inspect",request).at("ObservedIPv4").at("Status")=="DhcpAddressPending",
        "tentative DHCP address is not proof of an active address");
    report["Addresses"]=Json::array();
    check(dispatch("Inspect",request).at("ObservedIPv4").at("Status")=="DhcpAddressNotObserved",
        "an explicit empty list differs from omitted address evidence");
    report["Addresses"]=Json::array({addr});
    report["Addresses"][0]["ConfigSource"]="static";
    auto mismatch=dispatch("Inspect",request).at("ObservedIPv4");
    check(mismatch.at("Status")=="Differs"&&mismatch.at("DhcpAddressObserved")==false&&
        mismatch.at("DefaultRouteEvidence")=="Unavailable","configured static address contradicts the saved DHCP profile");
    report["Addresses"].push_back(addr);
    check(dispatch("Inspect",request).at("ObservedIPv4").at("Status")=="Differs",
        "an extra configured IPv4 address prevents a DHCP match");
    report["Addresses"]=Json::array({addr});
    changeAddressAtProbe=probes+2;
    auto unstable=dispatch("Inspect",request);
    check(unstable.at("ObservedIPv4").at("Status")=="ObservationChanged"&&
        unstable.at("Revision")==first.at("Revision")&&Read(dir.Value,fixture)==fixture.Contents,
        "a DHCP address change between verified reads is not reported as a stable match and cannot change disk authority");
    changeAddressAtProbe=0;
    report=bare;
    auto save=request;
    save.update(Json{{"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","NextReload"},
        {"Mode","Static"},{"Address","192.168.8.2"},{"PrefixLength",24},{"Gateway","192.168.8.1"},
        {"DnsServers",Json::array({"1.1.1.1"})},{"ExpectedRevision",first.at("Revision")}});
    auto changed=report;
    report["NetworkFile"]="/etc/systemd/network/foreign.network";
    check(reason()=="ForeignProfileSelected"&&Denied([&]{dispatch("SaveForNextReload",save);})&&
        Read(dir.Value,fixture)==fixture.Contents,"foreign selected profile diagnosed and never overwritten");
    report=changed;
    report.erase("NetworkFileDropins");
    check(reason()=="DropInEvidenceUnavailable","older manager without drop-in evidence fails closed");
    report=changed;
    report["NetworkFileDropins"]={"/etc/systemd/network/override.conf"};
    check(reason()=="ProfileDropInsPresent"&&Denied([&]{dispatch("SaveForNextReload",save);})&&
        Read(dir.Value,fixture)==fixture.Contents,"drop-ins are diagnosed without saving");
    report=changed;
    report["HardwareAddress"]="02:11:22:33:44:56";
    check(reason()=="ManagerIdentityMismatch","networkd MAC mismatch fails closed");
    report=changed;
    auto invalid=save;invalid["Timing"]="Now";
    check(Denied([&]{dispatch("SaveForNextReload",invalid);})&&Read(dir.Value,fixture)==fixture.Contents,"no runtime apply intent");
    invalid=save;invalid["Path"]="/tmp/other.network";
    check(Denied([&]{dispatch("SaveForNextReload",invalid);}),"no arbitrary RPC path");
    check(Denied([&]{dispatch("SaveForNextReload",save,true,false);})&&Read(dir.Value,fixture)==fixture.Contents,
        "non-parent request cannot save");
    Publish(dir.Value,fixture,fixture.Contents+"IPv6AcceptRA=no\n",true);
    check(reason()=="ProfileNotCanonical","marker alone never permits adoption of custom settings");
    Publish(dir.Value,fixture,fixture.Contents,true);
    loseAfterPublish=true;
    check(Denied([&]{dispatch("SaveForNextReload",save);})&&Read(dir.Value,fixture)==fixture.Contents,
        "loss of matching manager evidence restores previous owned file");
    loseAfterPublish=false;
    auto result=dispatch("SaveForNextReload",save);
    check(result.at("Saved")==true&&result.at("RuntimeChanged")==false&&
          result.at("EffectiveConfigurationVerified")==false&&result.at("Revision")!=first.at("Revision")&&
          Read(dir.Value,fixture)->find("Address=192.168.8.2/24")!=std::string::npos,
          "authorized typed save changes exact file only and reports no active configuration proof");
    check(Denied([&]{dispatch("SaveForNextReload",save);}),"stale revision rejected even if same desired content");
    auto staticInspect=[&]{return dispatch("Inspect",request).at("ObservedIPv4");};
    auto before=Read(dir.Value,fixture);
    addr["ConfigSource"]="static";
    report["Addresses"]=Json::array({addr});
    report["Routes"]=Json::array({{{"Family",2},{"Destination",Json::array({0,0,0,0})},
        {"DestinationPrefixLength",0},{"Table",254},{"Gateway",Json::array({192,168,8,1})},
        {"ConfigSource","static"},{"ConfigState","configured"},{"Type",1}}});
    report["DNS"]=Json::array({{{"Family",2},{"Address",Json::array({1,1,1,1})},{"ConfigSource","static"}}});
    auto exact=staticInspect();
    check(exact.at("Status")=="StaticMatchesNetworkdObservation"&&exact.at("RuntimeChanged")==false&&
        Read(dir.Value,fixture)==before,"exact post-reload static address, default route and DNS match using read-only inspection");
    auto exactReport=report;
    report["Routes"][0]["Gateway"]=Json::array({192,168,8,253});
    auto wrong=staticInspect();
    check(wrong.at("Status")=="Differs"&&wrong.at("DefaultRouteEvidence")=="Differs","changed gateway never verifies matches");
    report=exactReport;report.erase("DNS");
    check(staticInspect().at("Status")=="Unverified","missing DNS is not proof of no DNS");
    report=exactReport;report["DNS"][0]["InterfaceIndex"]=8;
    check(staticInspect().at("Status")=="Unavailable","cross-adapter DNS evidence is rejected");
    report=exactReport;report["Addresses"][0]["AddressString"]="192.168.8.3";
    check(staticInspect().at("Status")=="Unavailable","misreported address string is not trusted");
    report=exactReport;report["Addresses"].push_back({{"Family",10}});
    check(staticInspect().at("Status")=="StaticMatchesNetworkdObservation","IPv6 remains outside IPv4 comparison");
    report=exactReport;report["Addresses"].push_back(addr);
    check(staticInspect().at("AddressEvidence")=="Differs","extra active IPv4 address prevents exact match");
    report=exactReport;report["DNS"][0]["ConfigSource"]="runtime";
    check(staticInspect().at("DnsEvidence")=="Differs","runtime DNS overrides do not verify saved static state");
    std::cout<<"Linux networkd next-reload protocol: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
