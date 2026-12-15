// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/LinuxNetworkdIPv4DraftStage.h"
#include <filesystem>
#include <iomanip>
#include <iostream>
using namespace NanaBox::LinuxNetworkdIPv4;
template<class F>bool Denied(F f){try{f();}catch(std::exception const&){return true;}return false;}
int main()
{
    char path[]="/tmp/hcs-networkd-stage-XXXXXX";if(!mkdtemp(path))return 2;
    struct Cleanup{char const* Path;~Cleanup(){std::error_code e;std::filesystem::remove_all(Path,e);}} cleanup{path};
    std::filesystem::path base(path), live=base/"live", stage=base/"stage";
    std::filesystem::create_directory(live);std::filesystem::create_directory(stage);
    chmod(stage.c_str(),0700);
    Fd liveFd(open(live.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC)), stageFd(open(stage.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC));
    if(liveFd.Value<0||stageFd.Value<0)return 2;
    unsigned checks=0,failures=0;
    auto check=[&](bool ok,char const* message){++checks;if(!ok){++failures;std::cerr<<message<<'\n';}};
    const std::string mac="021122334455", name=ManagedFilename(mac);
    Link link{mac,"guest0",7};
    Json report={{"Index",7},{"Name","guest0"},{"HardwareAddress","02:11:22:33:44:55"},
        {"AdministrativeState","unmanaged"},{"Type","ether"}};
    auto resolve=[&](unsigned,std::string const&){return link;};
    auto describe=[&](unsigned){return report;};
    auto hash=[](std::string const& data){
        std::ostringstream h; h<<std::hex<<std::setw(64)<<std::setfill('0')<<std::hash<std::string>{}(data);return h.str();
    };
    Json target={{"AdapterMac",mac},{"InterfaceIndex",7}};
    auto revision=Dispatch(true,true,"Inspect",target,liveFd.Value,resolve,describe,hash).at("InitialPreparation").at("Revision");
    Json settings=target;
    settings.update(Json{{"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","InitialDraft"},
        {"Mode","Dhcp"},{"ExpectedPreparationRevision",revision}});
    auto prepare=[&](Json const& x){return Dispatch(true,true,"PrepareInitialProfile",x,liveFd.Value,resolve,describe,hash);};
    Json request={{"Action","StageInitialProfile"},{"Settings",settings}};
    auto run=[&](Json const& x){std::istringstream input(x.dump());return StageInitialDraft(input,stageFd.Value,prepare);};
    auto wrong=request;wrong["Path"]="/etc/systemd/network/"+name;
    check(Denied([&]{run(wrong);}),"arbitrary output path rejected");
    wrong=request;wrong["Settings"]["Contents"]="foreign";
    check(Denied([&]{run(wrong);}),"raw profile content rejected");
    wrong=request;wrong["Action"]="SaveForNextReload";
    check(Denied([&]{run(wrong);}),"distinct staging intent required");
    check(Denied([&]{Dispatch(true,true,"StageInitialProfile",settings,liveFd.Value,resolve,describe,hash);}),"staging never exposed over RPC");
    report["AdministrativeState"]="configured";
    check(Denied([&]{run(request);})&&std::filesystem::is_empty(stage),"lost selected-link evidence prevents first write");
    report["AdministrativeState"]="unmanaged";
    chmod(stage.c_str(),0755);
    check(Denied([&]{run(request);})&&std::filesystem::is_empty(stage),"nonprivate stage rejected");
    chmod(stage.c_str(),0700);
    std::filesystem::create_symlink(live/"victim",stage/(name+".draft"));
    check(Denied([&]{run(request);})&&!std::filesystem::exists(live/"victim"),"same-name symlink cannot redirect draft writer");
    std::filesystem::remove(stage/(name+".draft"));
    auto result=run(request);
    check(result.at("Staged")==true&&result.at("Installed")==false&&result.at("RuntimeChanged")==false&&
        result.at("AdminInstallAuthorized")==false&&result.at("Filename")==name+".draft"&&
        std::filesystem::exists(stage/(name+".draft"))&&std::filesystem::is_empty(live),"only inert file is created and verified");
    check(Denied([&]{run(request);})&&std::filesystem::is_empty(live),"repeat cannot overwrite or install");
    std::filesystem::remove(stage/(name+".draft"));
    std::istringstream input(request.dump());
    unsigned visits=0;
    check(Denied([&]{
        StageInitialDraft(input,stageFd.Value,[&](Json const& x){
            if(++visits==2)report["AdministrativeState"]="configuring";
            return prepare(x);
        });
    })&&std::filesystem::exists(stage/(name+".draft"))&&std::filesystem::is_empty(live),
        "evidence drift after publication reports uncertainty; retains only inactive draft");
    std::cout<<"Inactive networkd staging: "<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
