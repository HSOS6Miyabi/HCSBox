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
    bool loseAfterPublish=false;
    auto resolve=[&](unsigned,std::string const&){return link;};
    auto describe=[&](unsigned){
        ++probes;
        auto result=report;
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
    check(Denied([&]{dispatch("Inspect",request);})&&!Read(dir.Value,fixture),"must not bootstrap missing profile");
    Publish(dir.Value,fixture,fixture.Contents,false); // Fixture only, not allowed by the wire.
    auto first=dispatch("Inspect",request);
    check(first.at("OwnedSelectedProfile")==true,"managed selected IPv4 profile inspected");
    auto save=request;
    save.update(Json{{"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","NextReload"},
        {"Mode","Static"},{"Address","192.168.8.2"},{"PrefixLength",24},{"Gateway","192.168.8.1"},
        {"DnsServers",Json::array({"1.1.1.1"})},{"ExpectedRevision",first.at("Revision")}});
    auto changed=report;
    report["NetworkFile"]="/etc/systemd/network/foreign.network";
    check(Denied([&]{dispatch("SaveForNextReload",save);})&&Read(dir.Value,fixture)==fixture.Contents,
        "foreign selected config never overwritten");
    report=changed;
    report.erase("NetworkFileDropins");
    check(Denied([&]{dispatch("Inspect",request);}),"older manager without drop-in evidence fails closed");
    report=changed;
    report["NetworkFileDropins"]={"/etc/systemd/network/override.conf"};
    check(Denied([&]{dispatch("SaveForNextReload",save);})&&Read(dir.Value,fixture)==fixture.Contents,
        "drop-ins fail closed");
    report=changed;
    report["HardwareAddress"]="02:11:22:33:44:56";
    check(Denied([&]{dispatch("Inspect",request);}),"networkd MAC mismatch fails closed");
    report=changed;
    auto invalid=save;invalid["Timing"]="Now";
    check(Denied([&]{dispatch("SaveForNextReload",invalid);})&&Read(dir.Value,fixture)==fixture.Contents,"no runtime apply intent");
    invalid=save;invalid["Path"]="/tmp/other.network";
    check(Denied([&]{dispatch("SaveForNextReload",invalid);}),"no arbitrary RPC path");
    check(Denied([&]{dispatch("SaveForNextReload",save,true,false);})&&Read(dir.Value,fixture)==fixture.Contents,
        "non-parent request cannot save");
    Publish(dir.Value,fixture,fixture.Contents+"IPv6AcceptRA=no\n",true);
    check(Denied([&]{dispatch("Inspect",request);}),"marker alone never permits adoption of custom settings");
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
    std::cout<<"Linux networkd next-reload protocol: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
