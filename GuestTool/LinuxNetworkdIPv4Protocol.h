// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef __linux__
#include "LinuxNetworkdIPv4Transaction.h"
#include <nlohmann/json.hpp>
#include <charconv>
#include <sstream>

namespace NanaBox::LinuxNetworkdIPv4
{
    using Json=nlohmann::json;
    struct Link { std::string Mac, Name; unsigned Index; };
    inline void Require(bool condition,char const* reason)
    { if(!condition)throw std::invalid_argument(reason); }
    inline void Keys(Json const& object,std::initializer_list<char const*> keys)
    {
        Require(object.is_object(),"Expected persistent IPv4 settings object");
        for(auto const& entry:object.items())
        {
            bool known=false;
            for(auto const* key:keys)if(entry.key()==key)known=true;
            Require(known,"Unknown persistent IPv4 field");
        }
    }
    inline unsigned Number(Json const& value,unsigned minimum,unsigned maximum)
    {
        Require(value.is_number_integer(),"Expected typed integer");
        auto n=value.get<std::uint64_t>();
        Require(n>=minimum&&n<=maximum,"Persistent IPv4 integer is out of range");
        return static_cast<unsigned>(n);
    }
    inline std::string ReportedMac(Json const& mac)
    {
        std::string result;
        if(mac.is_string())
        {
            auto const& text=mac.get_ref<std::string const&>();
            Require(text.size()==17,"Malformed networkd hardware address");
            for(std::size_t i=0;i<text.size();++i)
            {
                if(i%3==2){Require(text[i]==':',"Malformed networkd hardware address");continue;}
                auto ch=text[i];
                result+=ch>='A'&&ch<='F'?static_cast<char>(ch+('a'-'A')):ch;
            }
        }
        else
        {
            Require(mac.is_array()&&mac.size()==6,"Missing networkd hardware address");
            static constexpr char hex[]="0123456789abcdef";
            for(auto const& byte:mac)
            {
                auto value=Number(byte,0,255);
                result+=hex[value>>4];
                result+=hex[value&15];
            }
        }
        (void)ManagedFilename(result);
        return result;
    }
    inline Json DecodeDescribe(std::string const& response)
    {
        auto reply=Json::parse(response);
        Require(reply.at("type")=="s","Unexpected networkd D-Bus response type");
        auto const& data=reply.at("data");
        if(data.is_string())return Json::parse(data.get_ref<std::string const&>());
        Require(data.is_array()&&data.size()==1&&data.at(0).is_string(),"Malformed networkd D-Bus response body");
        return Json::parse(data.at(0).get_ref<std::string const&>());
    }
    inline Json VerifyDescription(Link const& link,Json const& report)
    {
        auto expected="/etc/systemd/network/"+ManagedFilename(link.Mac);
        Require(Number(report.at("Index"),1,0x7fffffffu)==link.Index &&
            report.at("Name")==link.Name && ReportedMac(report.at("HardwareAddress"))==link.Mac,
            "networkd did not describe the exact selected adapter");
        Require(report.at("AdministrativeState")=="configured"&&report.at("NetworkFile")==expected,
            "networkd is not configured with the exact HCSBox profile");
        auto const& drops=report.at("NetworkFileDropins");
        Require(drops.is_array()&&drops.empty(),"networkd profile drop-ins are present or unknown");
        return {{"Index",link.Index},{"Name",link.Name},{"Mac",link.Mac},{"File",expected}};
    }
    inline void VerifyCanonicalProfile(Link const& link,std::string const& profile)
    {
        Intent original{"SystemdNetworkd","Persistent",link.Mac,"Dhcp",{}, {},0,{}};
        if(Build(original).Contents==profile)return;
        original.Mode="Static";
        auto address=profile.find("\nAddress=");
        Require(address!=std::string::npos,"Existing networkd profile is not the canonical HCSBox format");
        std::istringstream lines(profile.substr(address+1));
        std::string line;
        std::getline(lines,line);
        auto slash=line.find('/');
        Require(slash!=std::string::npos&&slash>8,"Missing canonical static networkd prefix");
        original.Address=line.substr(8,slash-8);
        auto first=line.data()+slash+1;
        auto end=line.data()+line.size();
        auto parsed=std::from_chars(first,end,original.Prefix);
        Require(parsed.ec==std::errc{}&&parsed.ptr==end,"Malformed static networkd prefix");
        while(std::getline(lines,line))
        {
            if(line.compare(0,8,"Gateway=")==0)
            {
                Require(original.Gateway.empty(),"Duplicate networkd gateway");
                original.Gateway=line.substr(8);
            }
            else if(line.compare(0,4,"DNS=")==0)original.Dns.push_back(line.substr(4));
            else Require(false,"Existing networkd profile contains unowned settings");
        }
        Require(Build(original).Contents==profile,"Existing networkd profile is not the canonical HCSBox format");
    }
    inline void VerifyDirectory(int dir)
    {
        struct stat info{};
        if(fstat(dir,&info)!=0)Sys("stat the trusted networkd directory");
        Require(S_ISDIR(info.st_mode)&&info.st_uid==geteuid()&&!(info.st_mode&0022),
            "networkd configuration directory is not protected");
    }
    inline void CheckAuthentication(bool core,bool parentSocket)
    { Require(core&&parentSocket,"Persistent guest IPv4 requires the authenticated parent on the core service"); }

    // resolve(index,mac) must resolve OS interface identity. describe(index)
    // reads networkd's active matching file; it does not reload or mutate it.
    template<class Resolve,class Describe,class Fingerprint>
    Json Dispatch(bool core,bool parentSocket,std::string const& action,Json const& settings,int dir,
        Resolve resolve,Describe describe,Fingerprint fingerprint)
    {
        CheckAuthentication(core,parentSocket);
        if(action=="Inspect") Keys(settings,{"AdapterMac","InterfaceIndex"});
        else if(action=="SaveForNextReload") Keys(settings,{"AdapterMac","InterfaceIndex","ExpectedRevision",
            "Backend","Persistence","Timing","Mode","Address","PrefixLength","Gateway","DnsServers"});
        else Require(false,"Unsupported persistent guest IPv4 action");
        auto mac=settings.at("AdapterMac").get<std::string>();
        auto index=Number(settings.at("InterfaceIndex"),1,0x7fffffffu);
        auto identity=[&]() {
            auto link=resolve(index,mac);
            Require(link.Index==index&&link.Mac==mac&&!link.Name.empty(),"Selected adapter changed");
            return VerifyDescription(link,describe(index));
        };
        auto version=[&](Json const& evidence,std::string const& contents) {
            return fingerprint(Json::array({evidence,contents}).dump());
        };
        auto canonical=[&](std::optional<std::string> const& contents) {
            Require(contents.has_value(),"The selected networkd profile does not exist; adoption and bootstrap are unavailable");
            VerifyCanonicalProfile(Link{mac,{},index},*contents);
        };
        VerifyDirectory(dir);
        if(action=="Inspect")
        {
            Plan file{mac,ManagedFilename(mac),{}};
            auto evidence=identity();
            auto contents=Read(dir,file);
            canonical(contents);
            Require(identity()==evidence&&Read(dir,file)==contents,"networkd identity or file changed during inspection");
            return {{"Backend","SystemdNetworkd"},{"AdapterMac",mac},{"InterfaceIndex",index},
                {"SaveForNextReload",true},{"OwnedSelectedProfile",true},{"Revision",version(evidence,*contents)},
                {"RuntimeChanged",false}};
        }
        auto expected=settings.at("ExpectedRevision").get<std::string>();
        Require(expected.size()==64&&expected.find_first_not_of("0123456789abcdef")==std::string::npos,
            "Inspect the selected owned networkd profile before saving");
        Require(settings.at("Timing")=="NextReload","Explicit NextReload timing is required; no runtime reload is supported");
        Intent wanted{settings.at("Backend").get<std::string>(),settings.at("Persistence").get<std::string>(),
            mac,settings.at("Mode").get<std::string>(),{}, {},0,{}};
        if(wanted.Mode=="Static")
        {
            wanted.Address=settings.at("Address").get<std::string>();
            wanted.Prefix=Number(settings.at("PrefixLength"),1,32);
            wanted.Gateway=settings.at("Gateway").get<std::string>();
            auto const& dns=settings.at("DnsServers");
            Require(dns.is_array()&&dns.size()<=16,"Invalid persistent IPv4 DNS list");
            wanted.Dns=dns.get<std::vector<std::string>>();
        }
        else Require(!settings.contains("Address")&&!settings.contains("PrefixLength")&&!settings.contains("Gateway")&&
            !settings.contains("DnsServers"),"DHCP mode must not include static settings");
        auto next=Build(wanted);
        Json evidence;
        Apply(dir,wanted,[&](Plan const&,std::optional<std::string> const& previous) {
            evidence=identity();
            canonical(previous);
            Require(version(evidence,*previous)==expected,"Owned networkd profile changed since inspection");
            return true;
        },[&](Plan const&,std::optional<std::string> const&) {
            // This witnesses continued file selection, never runtime convergence.
            return identity()==evidence;
        });
        return {{"Backend","SystemdNetworkd"},{"AdapterMac",mac},{"InterfaceIndex",index},{"Saved",true},
            {"Timing","NextReload"},{"RuntimeChanged",false},{"EffectiveConfigurationVerified",false},
            {"Revision",version(evidence,next.Contents)}};
    }
}
#endif
