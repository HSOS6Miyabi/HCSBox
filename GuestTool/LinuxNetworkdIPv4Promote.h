// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef __linux__
#include "LinuxNetworkdIPv4DraftStage.h"

namespace NanaBox::LinuxNetworkdIPv4
{
    struct DormantLink
    {
        Link Target;
        Json ManagerReport, Addresses, Routes4, Routes6, KernelAddressDump;
        bool Up;
    };

    inline Json VerifyDormantLink(DormantLink const& observed)
    {
        auto evidence=VerifyInitialProfileEvidence(observed.Target,observed.ManagerReport);
        auto const& dump=observed.KernelAddressDump;
        Require(dump.is_array()&&dump.size()==1,"Address query did not return exactly one selected kernel link");
        auto const& row=dump.at(0);
        Require(Number(row.at("ifindex"),1,0x7fffffffu)==observed.Target.Index&&row.at("ifname")==observed.Target.Name&&
            row.at("addr_info").is_array()&&row.at("addr_info").empty()&&row.at("flags").is_array(),
            "Kernel address query is incomplete or does not identify an address-free selected link");
        for(auto const& flag:row.at("flags"))
            Require(flag.is_string()&&flag!="UP","Kernel link flags are malformed or indicate an up interface");

        Require(!observed.Up && observed.ManagerReport.at("OperationalState")=="off" &&
            observed.Addresses.is_array() && observed.Addresses.empty() &&
            observed.Routes4.is_array() && observed.Routes4.empty() &&
            observed.Routes6.is_array() && observed.Routes6.empty(),
            "Promotion requires a physically identified down link with no IPv4/IPv6 addresses or routes");
        return evidence;
    }

    inline void RequirePublishedProfile(int directory,Plan const& plan,int fd,struct stat const& witness)
    {
        auto same=[&](struct stat const& value) {
            return S_ISREG(value.st_mode)&&value.st_uid==geteuid()&&!(value.st_mode&0022)&&
                value.st_nlink==1&&value.st_size==static_cast<off_t>(plan.Contents.size())&&
                value.st_dev==witness.st_dev&&value.st_ino==witness.st_ino;
        };
        struct stat pinned{}, named{};
        if(fstat(fd,&pinned)!=0||fstatat(directory,plan.Filename.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0)
            Sys("verify published networkd inode");
        Require(same(pinned)&&same(named),"Published filename no longer points at the exact created inode");
        std::string bytes(plan.Contents.size(),'\0');
        std::size_t offset=0;
        while(offset<bytes.size())
        {
            auto got=pread(fd,bytes.data()+offset,bytes.size()-offset,static_cast<off_t>(offset));
            if(got<0&&errno==EINTR)continue;
            if(got<0)Sys("read published networkd inode");
            Require(got>0,"Incomplete pinned profile readback");
            offset+=static_cast<std::size_t>(got);
        }
        if(fstat(fd,&pinned)!=0||fstatat(directory,plan.Filename.c_str(),&named,AT_SYMLINK_NOFOLLOW)!=0)
            Sys("recheck published networkd inode");
        Require(bytes==plan.Contents&&same(pinned)&&same(named),"Published profile changed during exact readback");
    }

    // Intentionally not a Guest Tool RPC. No activation or reload callback.
    template<class Prepare,class Probe>
    Json PromoteInactiveDraft(std::istream& input,int stageDir,int profileDir,Prepare prepare,Probe probe)
    {
        VerifyDirectory(stageDir);VerifyDirectory(profileDir);
        struct stat stage{}, profile{};
        if(fstat(stageDir,&stage)!=0||fstat(profileDir,&profile)!=0)Sys("stat promotion directories");
        Require(!(stage.st_mode&0077) && (stage.st_ino!=profile.st_ino||stage.st_dev!=profile.st_dev),
            "Promotion requires distinct private staging and protected profile directories");

        std::string raw;
        for(char ch;input.get(ch);)
        {
            Require(raw.size()<16384,"Promotion request exceeds bounded input size");
            raw.push_back(ch);
        }
        Require(input.eof()&&!input.bad(),"Could not read the promotion request");
        Json request=Json::parse(raw,[](int depth,Json::parse_event_t,Json&){
            Require(depth<=16,"Promotion request exceeds bounded nesting");return true;
        });
        Keys(request,{"Action","Settings","OtherManagersExcluded","ReloadCoordinationHeld"});
        auto confirmed=[&](char const* key){return request.at(key).is_boolean()&&request.at(key)==true;};
        Require(request.at("Action")=="PromoteInitialProfile"&&confirmed("OtherManagersExcluded")&&
            confirmed("ReloadCoordinationHeld"),"Explicit local manager-exclusion and reload-coordination acknowledgements required");
        auto lock=[](int fd){while(flock(fd,LOCK_EX|LOCK_NB)!=0)if(errno!=EINTR)Sys("lock profile promotion directory");};
        struct Unlock{int Fd;~Unlock(){flock(Fd,LOCK_UN);}};
        lock(stageDir);Unlock stageLock{stageDir};lock(profileDir);Unlock profileLock{profileDir};

        Json const& settings=request.at("Settings");
        auto mac=settings.at("AdapterMac").get<std::string>();
        auto index=Number(settings.at("InterfaceIndex"),1,0x7fffffffu);
        auto observe=[&]() {
            auto sample=probe(index,mac);
            Require(sample.Target.Mac==mac&&sample.Target.Index==index,"Promotion link identity changed");
            return VerifyDormantLink(sample);
        };
        auto evidence=observe();
        Json const prepared=prepare(settings);
        auto name=ManagedFilename(mac);
        Require(prepared.at("Prepared")==true&&prepared.at("Filename")==name&&
            prepared.at("AdapterMac")==mac&&prepared.at("InterfaceIndex")==index&&
            prepared.at("Written")==false&&prepared.at("RuntimeChanged")==false&&prepared.at("AdminInstallAuthorized")==false,
            "Prepared bytes are not tied to this exact link and inactive request");
        auto bytes=prepared.at("Contents").get<std::string>();
        VerifyCanonicalProfile(Link{mac,{},index},bytes);
        Plan draft{mac,name+".draft",bytes}, target{mac,name,bytes};
        Require(Read(stageDir,draft,true)==bytes&&!Read(profileDir,target)&&observe()==evidence,
            "Existing draft or networkd link no longer matches the exact promotion intent");
        Fd published(-1);
        Publish(profileDir,target,bytes,false,false,&published);
        struct stat witness{};
        try
        {
            if(fstat(published.Value,&witness)!=0)Sys("capture published inode witness");
            Sync(profileDir);
            RequirePublishedProfile(profileDir,target,published.Value,witness);
            Require(Read(stageDir,draft,true)==bytes&&observe()==evidence,"Promotion postcondition changed");
            RequirePublishedProfile(profileDir,target,published.Value,witness);
        }
        catch(...)
        {
            // No atomic conditional unlink by inode. Never delete a name
            // after publication, even if it currently has identical bytes.
            throw std::runtime_error("Promotion outcome is uncertain; nothing was deleted. Inspect "+
                name+" (published device="+std::to_string(witness.st_dev)+", inode="+std::to_string(witness.st_ino)+
                ") locally before any reload; do not retry blindly.");
        }
        return {{"Installed",true},{"Filename",name},{"AdapterMac",mac},{"InterfaceIndex",index},
            {"PublishedDevice",witness.st_dev},{"PublishedInode",witness.st_ino},
            {"ReloadRequested",false},{"ActivationVerified",false},{"OtherManagerOwnershipVerified",false}};
    }
}
#endif
