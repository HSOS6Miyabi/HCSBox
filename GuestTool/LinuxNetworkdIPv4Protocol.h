// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef __linux__
#include "LinuxNetworkdIPv4Transaction.h"
#include <nlohmann/json.hpp>
#include <algorithm>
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
    inline void RequireDescriptionIdentity(Link const& link,Json const& report)
    {
        Require(Number(report.at("Index"),1,0x7fffffffu)==link.Index &&
            report.at("Name")==link.Name && ReportedMac(report.at("HardwareAddress"))==link.Mac,
            "networkd did not describe the exact selected adapter");
    }
    inline Json VerifyDescription(Link const& link,Json const& report)
    {
        auto expected="/etc/systemd/network/"+ManagedFilename(link.Mac);
        RequireDescriptionIdentity(link,report);
        Require(report.at("AdministrativeState")=="configured"&&report.at("NetworkFile")==expected,
            "networkd is not configured with the exact HCSBox profile");
        auto const& drops=report.at("NetworkFileDropins");
        Require(drops.is_array()&&drops.empty(),"networkd profile drop-ins are present or unknown");
        return {{"Index",link.Index},{"Name",link.Name},{"Mac",link.Mac},{"File",expected}};
    }
    inline Json VerifyInitialProfileEvidence(Link const& link,Json const& report)
    {
        RequireDescriptionIdentity(link,report);
        Require(report.at("AdministrativeState")=="unmanaged"&&report.at("Type")=="ether"&&
            !report.contains("MasterInterfaceIndex"),"Initial draft requires the exact unmanaged networkd Ethernet link");
        auto selected=report.find("NetworkFile");
        Require(selected==report.end()||(selected->is_string()&&*selected==""),
            "networkd already reports a selected profile");
        auto drops=report.find("NetworkFileDropins");
        Require(drops==report.end()||(drops->is_array()&&drops->empty()),"Existing networkd settings are ambiguous");
        return {{"Purpose","InitialProfileDraft/v1"},{"Mac",link.Mac},{"Name",link.Name},{"Index",link.Index},
            {"Type","ether"},{"NetworkdState","unmanaged"},{"CandidateMissing",true}};
    }
    inline Intent VerifyCanonicalProfile(Link const& link,std::string const& profile)
    {
        Intent original{"SystemdNetworkd","Persistent",link.Mac,"Dhcp",{}, {},0,{}};
        if(Build(original).Contents==profile)return original;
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
        return original;
    }
    inline std::string IPv4Bytes(Json const& row,char const* key,bool optional=false)
    {
        if(optional&&!row.contains(key))return {};
        auto const& value=row.at(key);
        Require(value.is_array()&&value.size()==4,"Malformed networkd IPv4 octets");
        std::string result;
        for(auto const& byte:value)
        {
            if(!result.empty())result+='.';
            result+=std::to_string(Number(byte,0,255));
        }
        auto display=std::string(key)+"String";
        Require(!row.contains(display)||row.at(display)==result,"Inconsistent networkd IPv4 rendering");
        return result;
    }
    // Classifies only rows described by networkd on the previously verified
    // link. Absence of a manager field is not proof of an empty kernel list.
    inline Json ObserveIPv4(Intent const& profile,Json const& report,unsigned index,Json* addressFacts=nullptr)
    {
        Json output={{"PersistedMode",profile.Mode},{"Status","Unverified"},
            {"AddressEvidence","Unavailable"},{"DefaultRouteEvidence","Unavailable"},{"DnsEvidence","Unavailable"},
            {"DhcpAddressObserved",false},{"RuntimeChanged",false},{"NetworkdObservationOnly",true}};
        bool const fixed=profile.Mode=="Static";
        auto rows=[&](char const* name,auto inspect) {
            if(!report.contains(name))return false;
            auto const& array=report.at(name);
            Require(array.is_array()&&array.size()<=512,"Malformed or excessive networkd observation");
            for(auto const& row:array)
            {
                auto family=Number(row.at("Family"),0,255);
                if(family==AF_INET6)continue;
                Require(family==AF_INET,"Unexpected networkd address family");
                inspect(row);
            }
            return true;
        };
        auto status=[](bool match){return match?"Matches":"Differs";};
        try
        {
            unsigned addresses=0, readyAddresses=0, matchingAddresses=0, activeDhcp=0, defaults=0, matchingDefaults=0;
            if(addressFacts)*addressFacts=Json::array();
            Json dns=Json::array();
            bool dnsQualified=true;
            if(rows("Addresses",[&](Json const& row){
                auto address=IPv4Bytes(row,"Address");
                auto prefix=Number(row.at("PrefixLength"),0,32);
                auto flags=Number(row.at("Flags"),0,0xffffffffu);
                // Linux address flags: DADFAILED=0x08, DEPRECATED=0x20, TENTATIVE=0x40.
                bool ready=row.at("ConfigState")=="configured"&&!(flags&0x68);
                auto source=row.at("ConfigSource").get<std::string>();
                ++addresses;
                if(ready)++readyAddresses;
                if(addressFacts)addressFacts->push_back(Json::array({address,prefix,source,ready}));
                if(ready&&source=="static"&&address==profile.Address&&prefix==profile.Prefix)++matchingAddresses;
                if(ready&&source=="DHCPv4")
                {
                    (void)Unicast(address);
                    Require(prefix!=0,"Invalid DHCPv4 address prefix");
                    ++activeDhcp;
                }
            }))
            {
                output["DhcpAddressObserved"]=activeDhcp!=0;
                if(fixed)output["AddressEvidence"]=status(addresses==1&&matchingAddresses==1);
                else if(readyAddresses>1||readyAddresses>activeDhcp)output["AddressEvidence"]="Differs";
                else if(addresses==1&&activeDhcp==1)output["AddressEvidence"]="DhcpAddressObserved";
                else if(addresses)output["AddressEvidence"]="DhcpAddressPending";
                else output["AddressEvidence"]="DhcpAddressNotObserved";
            }
            if(fixed&&rows("Routes",[&](Json const& row){
                if(Number(row.at("DestinationPrefixLength"),0,32)!=0||Number(row.at("Table"),0,0xffffffffu)!=254)return;
                Require(IPv4Bytes(row,"Destination")=="0.0.0.0","Malformed IPv4 default route");
                auto gateway=IPv4Bytes(row,"Gateway",true);
                ++defaults;
                if(!profile.Gateway.empty()&&gateway==profile.Gateway&&row.at("ConfigSource")=="static"&&
                    row.at("ConfigState")=="configured"&&Number(row.at("Type"),0,255)==1&&
                    !row.contains("Source")&&!row.contains("NextHopID"))++matchingDefaults;
            }))
                output["DefaultRouteEvidence"]=status(profile.Gateway.empty()?defaults==0:
                    defaults==1&&matchingDefaults==1);
            if(fixed&&rows("DNS",[&](Json const& row){
                if(row.contains("InterfaceIndex"))Require(Number(row.at("InterfaceIndex"),1,0x7fffffffu)==index,
                    "DNS observation refers to another link");
                if(row.at("ConfigSource")!="static"||
                    (row.contains("Port")&&Number(row.at("Port"),1,65535)!=53)||row.contains("ServerName"))dnsQualified=false;
                dns.push_back(IPv4Bytes(row,"Address"));
            }))
                output["DnsEvidence"]=status(dnsQualified&&dns==profile.Dns);
            if(fixed)
            {
                if(output.at("AddressEvidence")=="Differs"||output.at("DefaultRouteEvidence")=="Differs"||
                    output.at("DnsEvidence")=="Differs")output["Status"]="Differs";
                else if(output.at("AddressEvidence")=="Matches"&&output.at("DefaultRouteEvidence")=="Matches"&&
                    output.at("DnsEvidence")=="Matches")output["Status"]="StaticMatchesNetworkdObservation";
            }
            else if(output.at("AddressEvidence")!="Unavailable")
                output["Status"]=output.at("AddressEvidence");
        }
        catch(std::exception const&)
        {
            output["Status"]="Unavailable";
            output["AddressEvidence"]="Unavailable";
            output["DefaultRouteEvidence"]="Unavailable";
            output["DnsEvidence"]="Unavailable";
            output["DhcpAddressObserved"]=false;
            if(addressFacts)*addressFacts=nullptr;
        }
        return output;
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
    Json DispatchVerifiedLocalAuthority(std::string const& action,Json const& settings,int dir,
        Resolve resolve,Describe describe,Fingerprint fingerprint)
    {
        bool const prepare=action=="PrepareInitialProfile";
        if(action=="Inspect") Keys(settings,{"AdapterMac","InterfaceIndex"});
        else if(action=="SaveForNextReload") Keys(settings,{"AdapterMac","InterfaceIndex","ExpectedRevision",
            "Backend","Persistence","Timing","Mode","Address","PrefixLength","Gateway","DnsServers"});
        else if(prepare) Keys(settings,{"AdapterMac","InterfaceIndex","ExpectedPreparationRevision",
            "Backend","Persistence","Timing","Mode","Address","PrefixLength","Gateway","DnsServers"});
        else Require(false,"Unsupported persistent guest IPv4 action");
        auto mac=settings.at("AdapterMac").get<std::string>();
        auto index=Number(settings.at("InterfaceIndex"),1,0x7fffffffu);
        Plan const candidate{mac,ManagedFilename(mac),{}};
        auto selectedLink=[&]() {
            auto link=resolve(index,mac);
            Require(link.Index==index&&link.Mac==mac&&!link.Name.empty(),"Selected adapter changed");
            return link;
        };
        auto initialRead=[&]() {
            VerifyDirectory(dir);
            auto link=selectedLink();
            auto evidence=VerifyInitialProfileEvidence(link,describe(index));
            Require(!Read(dir,candidate).has_value(),"The candidate profile already exists");
            return evidence;
        };
        auto identity=[&](Json* observation=nullptr) {
            auto link=selectedLink();
            auto report=describe(index);
            auto evidence=VerifyDescription(link,report);
            if(observation)*observation=std::move(report);
            return evidence;
        };
        auto version=[&](Json const& evidence,std::string const& contents) {
            return fingerprint(Json::array({evidence,contents}).dump());
        };
        auto canonical=[&](std::optional<std::string> const& contents) {
            Require(contents.has_value(),"The selected networkd profile does not exist; adoption and bootstrap are unavailable");
            return VerifyCanonicalProfile(Link{mac,{},index},*contents);
        };
        if(action=="Inspect")
        {
            auto const& file=candidate;
            auto link=selectedLink();
            std::string disk="Unavailable", state="Unknown";
            auto blocked=[&](char const* reason) -> Json {
                return {{"Backend","SystemdNetworkd"},{"AdapterMac",mac},{"InterfaceIndex",index},
                    {"SaveForNextReload",false},{"OwnedSelectedProfile",false},{"ProvisioningAvailable",false},
                    {"RuntimeChanged",false},{"SetupReadiness",{{"Reason",reason},{"CandidateProfile",disk},{"NetworkdState",state}}}};
            };
            std::optional<std::string> contents;
            std::optional<Intent> desired;
            if(dir<0)disk="DirectoryMissing";
            else
            {
                try
                {
                    VerifyDirectory(dir);
                    contents=Read(dir,file);
                    disk=contents?"NotCanonical":"Missing";
                    if(contents)
                    {
                        desired=canonical(contents);
                        disk="CanonicalOwned";
                    }
                }
                catch(std::exception const&)
                {
                    if(disk!="NotCanonical")disk="UnsafeOrForeign";
                }
            }
            Json report;
            try {report=describe(index);}
            catch(std::exception const&) {return blocked("ManagerEvidenceUnavailable");}
            try {RequireDescriptionIdentity(link,report);}
            catch(std::exception const&) {return blocked("ManagerIdentityMismatch");}
            {
                auto admin=report.find("AdministrativeState");
                if(admin!=report.end()&&admin->is_string())
                {
                    auto const& value=admin->get_ref<std::string const&>();
                    if(value=="configured"||value=="configuring"||value=="unmanaged"||value=="pending"||
                        value=="initialized"||value=="failed"||value=="linger")state=value;
                }
            }
            auto selected=report.find("NetworkFile");
            auto expectedPath="/etc/systemd/network/"+file.Filename;
            if(selected!=report.end()&&selected->is_string()&&*selected!=""&&*selected!=expectedPath)
                return blocked("ForeignProfileSelected");
            if(state=="unmanaged")
            {
                auto result=blocked("UnmanagedByNetworkdOnly");
                if(disk=="Missing")
                {
                    try
                    {
                        auto before=VerifyInitialProfileEvidence(link,report);
                        if(initialRead()==before)
                            result["InitialPreparation"]={{"Available",true},{"Revision",fingerprint(before.dump())},
                                {"Type","ether"},{"OtherManagerOwnershipVerified",false}};
                    }
                    catch(std::exception const&) {} // Blocked inspection remains non-authorizing.
                }
                return result;
            }
            if(disk=="DirectoryMissing")return blocked("ProfileDirectoryMissing");
            if(disk=="Missing")return blocked("ProfileMissing");
            if(disk=="UnsafeOrForeign")return blocked("ProfileUnsafeOrForeign");
            if(!desired)return blocked("ProfileNotCanonical");
            if(state!="configured"||selected==report.end()||*selected!=expectedPath)
                return blocked("OwnedProfileNotConfirmedSelected");
            auto drops=report.find("NetworkFileDropins");
            if(drops==report.end()||!drops->is_array())return blocked("DropInEvidenceUnavailable");
            if(!drops->empty())return blocked("ProfileDropInsPresent");
            auto evidence=VerifyDescription(link,report);
            Json live;
            try
            {
                if(identity(&live)!=evidence||Read(dir,file)!=contents)return blocked("EvidenceChanged");
            }
            catch(std::exception const&) {return blocked("EvidenceChanged");}
            Json earlierAddresses, laterAddresses;
            auto earlier=ObserveIPv4(*desired,report,index,&earlierAddresses);
            auto observed=ObserveIPv4(*desired,live,index,&laterAddresses);
            // Manager ordering is not part of the address observation.
            if(earlierAddresses.is_array())std::sort(earlierAddresses.begin(),earlierAddresses.end());
            if(laterAddresses.is_array())std::sort(laterAddresses.begin(),laterAddresses.end());
            if(earlier!=observed||earlierAddresses!=laterAddresses)
                observed={{"PersistedMode",desired->Mode},{"Status","ObservationChanged"},
                    {"AddressEvidence","Unavailable"},{"DefaultRouteEvidence","Unavailable"},{"DnsEvidence","Unavailable"},
                    {"DhcpAddressObserved",false},{"RuntimeChanged",false},{"NetworkdObservationOnly",true}};
            return {{"Backend","SystemdNetworkd"},{"AdapterMac",mac},{"InterfaceIndex",index},
                {"SaveForNextReload",true},{"OwnedSelectedProfile",true},{"Revision",version(evidence,*contents)},
                {"RuntimeChanged",false},{"ObservedIPv4",std::move(observed)}};
        }
        VerifyDirectory(dir);
        auto expected=settings.at(prepare?"ExpectedPreparationRevision":"ExpectedRevision").get<std::string>();
        Require(expected.size()==64&&expected.find_first_not_of("0123456789abcdef")==std::string::npos,
            "Inspect the selected profile before requesting this operation");
        Require(settings.at("Timing")== (prepare?"InitialDraft":"NextReload"),
            "Explicit InitialDraft or NextReload timing is required for its corresponding operation");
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
        if(prepare)
        {
            auto evidence=initialRead();
            Require(fingerprint(evidence.dump())==expected&&initialRead()==evidence,
                "Initial preparation evidence changed; inspect the exact link again");
            return {{"Backend","SystemdNetworkd"},{"AdapterMac",mac},{"InterfaceIndex",index},{"Type","ether"},
                {"Prepared",true},{"Written",false},{"RuntimeChanged",false},{"OtherManagerOwnershipVerified",false},
                {"AdminInstallAuthorized",false},{"Filename",next.Filename},{"Contents",next.Contents}};
        }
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
    template<class Resolve,class Describe,class Fingerprint>
    Json Dispatch(bool core,bool parentSocket,std::string const& action,Json const& settings,int dir,
        Resolve resolve,Describe describe,Fingerprint fingerprint)
    {
        CheckAuthentication(core,parentSocket);
        return DispatchVerifiedLocalAuthority(action,settings,dir,std::move(resolve),std::move(describe),std::move(fingerprint));
    }
}
#endif
