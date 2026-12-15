// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef __linux__
#include "LinuxNetworkdIPv4Protocol.h"
#include <istream>

namespace NanaBox::LinuxNetworkdIPv4
{
    // Only the separate root-local command calls this function. The RPC
    // dispatch does not expose staging and never accepts a directory or path.
    template<class Prepare>
    Json StageInitialDraft(std::istream& input,int directory, Prepare prepare)
    {
        VerifyDirectory(directory);
        struct stat st{};
        if(fstat(directory,&st)!=0)Sys("stat inactive staging directory");
        Require((st.st_mode&0077)==0,"Inactive staging directory must be private");
        while(flock(directory,LOCK_EX|LOCK_NB)!=0)if(errno!=EINTR)Sys("lock inactive draft directory");
        struct Unlock {int Fd;~Unlock(){flock(Fd,LOCK_UN);}} unlock{directory};

        std::string raw;
        for(char ch;input.get(ch);)
        {
            Require(raw.size()<16384,"Draft request exceeds bounded input size");
            raw.push_back(ch);
        }
        Require(input.eof()&&!input.bad(),"Could not read the draft request");
        Json request=Json::parse(raw,[](int depth,Json::parse_event_t,Json&) {
            Require(depth<=16,"Draft request exceeds bounded nesting");
            return true;
        });
        Keys(request,{"Action","Settings"});
        Require(request.at("Action")=="StageInitialProfile","Explicit local StageInitialProfile intent is required");
        Json const& settings=request.at("Settings");
        Json prepared=prepare(settings);
        auto mac=settings.at("AdapterMac").get<std::string>();
        auto const name=ManagedFilename(mac);
        Require(prepared.at("Prepared")==true&&prepared.at("Written")==false&&
            prepared.at("AdminInstallAuthorized")==false&&prepared.at("RuntimeChanged")==false&&
            prepared.at("AdapterMac")==mac&&prepared.at("InterfaceIndex")==settings.at("InterfaceIndex")&&
            prepared.at("Filename")==name,"Draft preparation did not match the selected interface");
        auto contents=prepared.at("Contents").get<std::string>();
        VerifyCanonicalProfile(Link{mac,{},Number(settings.at("InterfaceIndex"),1,0x7fffffffu)},contents);
        Plan candidate{mac,name+".draft",contents};
        Require(!Read(directory,candidate,true).has_value(),"An inactive draft already exists; refusing to overwrite");
        // No-replace publication; the suffix is not a networkd profile even
        // if this inode is visible through an independently mounted alias.
        Publish(directory,candidate,contents,false,true);
        try
        {
            Sync(directory);
            Require(Read(directory,candidate,true)==contents&&prepare(settings)==prepared,
                "Readback or link evidence changed");
        }
        catch(...)
        {
            throw std::runtime_error("Draft verification failed after staging; an inactive file may remain. Inspect it locally before retrying.");
        }
        return {{"Staged",true},{"Filename",candidate.Filename},{"CandidateFilename",name},{"AdapterMac",mac},
            {"InterfaceIndex",settings.at("InterfaceIndex")},{"Installed",false},{"RuntimeChanged",false},
            {"AdminInstallAuthorized",false},{"OtherManagerOwnershipVerified",false}};
    }
}
#endif
