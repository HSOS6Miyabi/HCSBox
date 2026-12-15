// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/LinuxNetworkdIPv4Promote.h"
#include <filesystem>
#include <iomanip>
#include <fstream>
#include <iostream>
using namespace NanaBox::LinuxNetworkdIPv4;
template<class F> bool Failed(F f){try{f();}catch(std::exception const&){return true;}return false;}
int main()
{
    char path[]="/tmp/hcs-networkd-promote-XXXXXX";
    if(!mkdtemp(path))return 2;
    struct Cleanup{char const* Name;~Cleanup(){std::error_code e;std::filesystem::remove_all(Name,e);}} cleanup{path};
    std::filesystem::path base(path);
    std::filesystem::create_directory(base/"stage");
    std::filesystem::create_directory(base/"native");
    chmod((base/"stage").c_str(),0700);
    Fd stage(open((base/"stage").c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    Fd live(open((base/"native").c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    if(stage.Value<0||live.Value<0)return 2;
    unsigned n=0, failures=0;
    auto check=[&](bool ok,char const* text){++n;if(!ok){++failures;std::cerr<<"FAIL: "<<text<<'\n';}};
    auto mac=std::string("021122334455"), name=ManagedFilename(mac);
    Link link{mac,"guest0",7};
    Json report={{"Index",7},{"Name","guest0"},{"HardwareAddress","02:11:22:33:44:55"},
        {"AdministrativeState","unmanaged"},{"OperationalState","off"},{"Type","ether"}};
    auto resolve=[&](unsigned,std::string const&){return link;};
    auto describe=[&](unsigned){return report;};
    auto hash=[](std::string const& value){std::ostringstream out;out<<std::hex<<std::setw(64)<<std::setfill('0')<<std::hash<std::string>{}(value);return out.str();};
    Json target={{"AdapterMac",mac},{"InterfaceIndex",7}};
    auto rev=Dispatch(true,true,"Inspect",target,live.Value,resolve,describe,hash).at("InitialPreparation").at("Revision");
    Json settings=target;
    settings.update(Json{{"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","InitialDraft"},
        {"Mode","Dhcp"},{"ExpectedPreparationRevision",rev}});
    auto prepare=[&](Json const& input){return Dispatch(true,true,"PrepareInitialProfile",input,live.Value,resolve,describe,hash);};
    std::istringstream stageInput(Json{{"Action","StageInitialProfile"},{"Settings",settings}}.dump());
    StageInitialDraft(stageInput,stage.Value,prepare);
    Json req={{"Action","PromoteInitialProfile"},{"Settings",settings},{"OtherManagersExcluded",true},{"ReloadCoordinationHeld",true}};
    auto empty=Json::array();
    Json kernel=Json::array({{{"ifindex",7},{"ifname","guest0"},{"addr_info",empty},{"flags",empty}}});
    DormantLink observed{link,report,empty,empty,empty,kernel,false};
    unsigned probes=0;
    unsigned failOnce=0;
    unsigned driftAt=0, replaceAt=0;
    ino_t replacementInode=0;
    auto probe=[&](unsigned,std::string const&){
        ++probes;
        if(probes==failOnce)throw std::runtime_error("temporary readback loss");
        if(probes==replaceAt)
        {
            auto original=base/"native"/name;
            auto replacement=base/"native"/"replacement.tmp";
            std::filesystem::copy_file(original,replacement);
            std::filesystem::rename(replacement,original);
            struct stat now{};
            if(::stat(original.c_str(),&now)!=0)throw std::runtime_error("fixture stat");
            replacementInode=now.st_ino;
        }
        if(driftAt&&probes>=driftAt)observed.Up=true;
        return observed;
    };
    auto run=[&](Json const& request){
        probes=0;std::istringstream input(request.dump());return PromoteInactiveDraft(input,stage.Value,live.Value,prepare,probe);
    };
    auto untouched=[&]{return std::filesystem::is_empty(base/"native");};
    auto wrong=req;wrong["OtherManagersExcluded"]=false;
    check(Failed([&]{run(wrong);})&&untouched(),"explicit other-manager acknowledgement required");
    wrong=req;wrong["ReloadCoordinationHeld"]="true";
    check(Failed([&]{run(wrong);})&&untouched(),"reload coordination requires a typed true");
    wrong=req;wrong["Destination"]="/tmp/override";
    check(Failed([&]{run(wrong);})&&untouched(),"no arbitrary destinations");
    check(Failed([&]{Dispatch(true,true,"PromoteInitialProfile",settings,live.Value,resolve,describe,hash);}),"no RPC promotion");
    observed.Up=true;
    check(Failed([&]{run(req);})&&untouched(),"administratively up link is denied");
    observed.Up=false;
    observed.Addresses=Json::array({{{"Family","IPv6"}}});
    check(Failed([&]{run(req);})&&untouched(),"configured IPv6 link is denied");
    observed.Addresses=empty;
    observed.Routes6=Json::array({{{"dst","default"}}});
    check(Failed([&]{run(req);})&&untouched(),"per-link route evidence blocks promotion");
    observed.Routes6=empty;
    observed.ManagerReport["MasterInterfaceIndex"]=11;
    check(Failed([&]{run(req);})&&untouched(),"enslaved link is denied");
    observed.ManagerReport=report;
    wrong=req;wrong["Settings"]["Mode"]="Static";
    wrong["Settings"].update(Json{{"Address","192.0.2.10"},{"PrefixLength",24},{"Gateway",""},{"DnsServers",empty}});
    check(Failed([&]{run(wrong);})&&untouched(),"typed request cannot promote different staged bytes");
    observed.KernelAddressDump=empty;
    check(Failed([&]{run(req);})&&untouched(),"empty address query cannot prove the selected link");
    observed.KernelAddressDump=kernel;
    observed.KernelAddressDump[0].erase("addr_info");
    check(Failed([&]{run(req);})&&untouched(),"missing IPv4/IPv6 address records cannot establish verified absence");
    observed.KernelAddressDump=kernel;
    failOnce=3;
    check(Failed([&]{run(req);})&&!untouched(),"post-publication read failure never unlinks the target");
    failOnce=0;
    std::filesystem::remove(base/"native"/name);
    replaceAt=3;
    check(Failed([&]{run(req);})&&replacementInode!=0,"byte-identical replacement is rejected by the pinned inode witness");
    struct stat remaining{};
    check(::stat((base/"native"/name).c_str(),&remaining)==0&&remaining.st_ino==replacementInode,
        "the same-bytes replacement remains untouched");
    replaceAt=0;
    std::filesystem::remove(base/"native"/name);
    driftAt=3;
    check(Failed([&]{run(req);})&&!untouched(),"unverified post-publication drift leaves evidence and refuses success");
    driftAt=0;observed.Up=false;
    check(Failed([&]{run(req);}),"uncertain existing target cannot be overwritten on retry");
    std::filesystem::remove(base/"native"/name);
    auto result=run(req);
    check(result.at("Installed")==true&&result.at("ReloadRequested")==false&&result.at("ActivationVerified")==false&&
        result.at("OtherManagerOwnershipVerified")==false&&std::filesystem::exists(base/"native"/name)&&
        std::filesystem::exists(base/"stage"/(name+".draft")),"only canonical profile installed, draft retained, no activation claim");
    std::cout<<"Dormant networkd promotion: "<<n<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
