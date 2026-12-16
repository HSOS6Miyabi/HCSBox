// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NanaBox::GuestIPv4NextReloadUi
{
    // The preview can normalize line endings. Copy the verified response,
    // and never accept a completion from before an edit or target change.
    class InitialDraftCopy
    {
        std::uint64_t m_Revision = 0;
        std::string m_Contents;
    public:
        std::uint64_t Revision() const noexcept { return m_Revision; }
        void Clear() noexcept { ++m_Revision; m_Contents.clear(); }
        bool SetVerified(std::uint64_t revision, std::string contents)
        {
            if (revision != m_Revision || contents.empty()) return false;
            m_Contents = std::move(contents);
            return true;
        }
        std::string const& Contents() const noexcept { return m_Contents; }
    };

    template<class Json>
    unsigned Index(Json const& value)
    {
        auto i = value.find("InterfaceIndex");
        if (i == value.end() || !i->is_number_integer()) return 0;
        auto n = i->template get<std::uint64_t>();
        return n > 0 && n <= 0x7fffffffu ? static_cast<unsigned>(n) : 0;
    }

    inline bool ValidRevision(std::string_view value)
    {
        return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
    }

    template<class Json>
    std::string RequireReceipt(Json const& reply, std::string const& mac, unsigned index, bool saved)
    {
        auto flag = [&](char const* key, bool expected)
        {
            auto i = reply.find(key);
            return i != reply.end() && i->is_boolean() && *i == expected;
        };
        auto revision = reply.value("Revision", std::string());
        if (!index || Index(reply) != index || reply.value("AdapterMac", std::string()) != mac ||
            reply.value("Backend", std::string()) != "SystemdNetworkd" || !ValidRevision(revision) ||
            !flag("RuntimeChanged", false) || reply.contains("SetupReadiness") || reply.contains("InitialPreparation") ||
            (saved ? (!flag("Saved", true) || !flag("EffectiveConfigurationVerified", false) ||
                      reply.value("Timing", std::string()) != "NextReload")
                   : (!flag("OwnedSelectedProfile", true) || !flag("SaveForNextReload", true))))
            throw std::invalid_argument("The networkd receipt did not match the selected link and operation.");
        return revision;
    }

    enum class SetupBlocker
    {
        None, ManagerUnavailable, IdentityMismatch, UnmanagedByNetworkd,
        ProfileMissing, UnsafeProfile, NonCanonicalProfile, ForeignProfile,
        SelectionUnconfirmed, MissingDropInEvidence, DropIns, EvidenceChanged
    };

    template<class Json>
    SetupBlocker ReadSetupBlocker(Json const& reply,std::string const& mac,unsigned index)
    {
        auto readiness=reply.find("SetupReadiness");
        if(readiness==reply.end())return SetupBlocker::None;
        auto flag=[&](char const* key) {
            auto i=reply.find(key);
            return i!=reply.end()&&i->is_boolean()&&*i==false;
        };
        if(!index||Index(reply)!=index||reply.value("AdapterMac",std::string())!=mac||
            reply.value("Backend",std::string())!="SystemdNetworkd"||reply.contains("Revision")||
            reply.contains("ObservedIPv4")||!flag("SaveForNextReload")||!flag("OwnedSelectedProfile")||
            !flag("ProvisioningAvailable")||!flag("RuntimeChanged")||!readiness->is_object()||readiness->size()!=3||
            !readiness->contains("NetworkdState")||!readiness->at("NetworkdState").is_string()||
            !readiness->contains("CandidateProfile")||!readiness->at("CandidateProfile").is_string())
            throw std::invalid_argument("Networkd setup readiness did not match the selected link.");
        auto reason=readiness->value("Reason",std::string());
        if(reason=="ManagerEvidenceUnavailable")return SetupBlocker::ManagerUnavailable;
        if(reason=="ManagerIdentityMismatch")return SetupBlocker::IdentityMismatch;
        if(reason=="UnmanagedByNetworkdOnly")return SetupBlocker::UnmanagedByNetworkd;
        if(reason=="ProfileMissing"||reason=="ProfileDirectoryMissing")return SetupBlocker::ProfileMissing;
        if(reason=="ProfileUnsafeOrForeign")return SetupBlocker::UnsafeProfile;
        if(reason=="ProfileNotCanonical")return SetupBlocker::NonCanonicalProfile;
        if(reason=="ForeignProfileSelected")return SetupBlocker::ForeignProfile;
        if(reason=="OwnedProfileNotConfirmedSelected")return SetupBlocker::SelectionUnconfirmed;
        if(reason=="DropInEvidenceUnavailable")return SetupBlocker::MissingDropInEvidence;
        if(reason=="ProfileDropInsPresent")return SetupBlocker::DropIns;
        if(reason=="EvidenceChanged")return SetupBlocker::EvidenceChanged;
        throw std::invalid_argument("Unknown networkd setup readiness reason.");
    }

    template<class Json>
    std::string PreparationRevision(Json const& reply,std::string const& mac,unsigned index)
    {
        auto prep=reply.find("InitialPreparation");
        if(prep==reply.end())return {};
        if(ReadSetupBlocker(reply,mac,index)!=SetupBlocker::UnmanagedByNetworkd||
            reply.at("SetupReadiness").at("CandidateProfile")!="Missing"||
            reply.at("SetupReadiness").at("NetworkdState")!="unmanaged"||!prep->is_object()||prep->size()!=4||
            !prep->contains("Available")||prep->at("Available")!=true||
            !prep->contains("Type")||prep->at("Type")!="ether"||
            !prep->contains("OtherManagerOwnershipVerified")||prep->at("OtherManagerOwnershipVerified")!=false)
            throw std::invalid_argument("Initial profile evidence is not bound to the selected Ethernet link.");
        auto revision=prep->value("Revision",std::string());
        if(!ValidRevision(revision))throw std::invalid_argument("Invalid initial profile evidence revision.");
        return revision;
    }

    enum class ObservationKind { Unverified, StaticMatches, StaticDiffers, DhcpAddressObserved,
        DhcpDiffers, DhcpAddressPending, DhcpAddressNotObserved, ObservationChanged };
    struct Observation
    {
        ObservationKind Kind = ObservationKind::Unverified;
        bool AddressDiffers = false, RouteDiffers = false, DnsDiffers = false;
    };

    // Interpret optional read-only evidence only after RequireReceipt has
    // authenticated the outer MAC/index and owner revision. Unexpected
    // fields or inconsistent claims may never produce positive labels.
    template<class Json>
    Observation ReadObservation(Json const& inspect)
    {
        auto value = inspect.find("ObservedIPv4");
        if (value == inspect.end() || !value->is_object() || value->size() != 8) return {};
        auto field = [&](char const* key) -> std::string_view
        {
            auto i = value->find(key);
            return i == value->end() || !i->is_string() ? std::string_view() :
                std::string_view(i->template get_ref<std::string const&>());
        };
        auto flag = [&](char const* key, bool expected)
        {
            auto i = value->find(key);
            return i != value->end() && i->is_boolean() && *i == expected;
        };
        if (!flag("NetworkdObservationOnly",true) || !flag("RuntimeChanged",false)) return {};
        auto mode=field("PersistedMode"), status=field("Status");
        auto address=field("AddressEvidence"), route=field("DefaultRouteEvidence"), dns=field("DnsEvidence");
        if ((mode=="Static"||mode=="Dhcp")&&status=="ObservationChanged"&&address=="Unavailable"&&
            route=="Unavailable"&&dns=="Unavailable"&&flag("DhcpAddressObserved",false))
            return {ObservationKind::ObservationChanged};
        if (mode=="Static")
        {
            auto component=[](std::string_view v) { return v=="Matches"||v=="Differs"||v=="Unavailable"; };
            if (!component(address)||!component(route)||!component(dns)||
                (!flag("DhcpAddressObserved",true)&&!flag("DhcpAddressObserved",false))) return {};
            if (status=="StaticMatchesNetworkdObservation"&&address=="Matches"&&route=="Matches"&&dns=="Matches"&&
                flag("DhcpAddressObserved",false)) return {ObservationKind::StaticMatches};
            if (status=="Differs"&&(address=="Differs"||route=="Differs"||dns=="Differs"))
                return {ObservationKind::StaticDiffers,address=="Differs",route=="Differs",dns=="Differs"};
        }
        else if (mode=="Dhcp"&&status==address&&route=="Unavailable"&&dns=="Unavailable")
        {
            if(status=="DhcpAddressObserved"&&flag("DhcpAddressObserved",true)) return {ObservationKind::DhcpAddressObserved};
            if(status=="Differs"&&(flag("DhcpAddressObserved",true)||flag("DhcpAddressObserved",false)))
                return {ObservationKind::DhcpDiffers};
            if(status=="DhcpAddressPending"&&(flag("DhcpAddressObserved",true)||flag("DhcpAddressObserved",false)))
                return {ObservationKind::DhcpAddressPending};
            if(status=="DhcpAddressNotObserved"&&flag("DhcpAddressObserved",false)) return {ObservationKind::DhcpAddressNotObserved};
        }
        return {};
    }

    inline std::uint32_t Unicast(std::string_view text)
    {
        std::uint32_t result = 0;
        for (unsigned octet = 0; octet != 4; ++octet)
        {
            auto dot = text.find('.');
            if ((octet == 3) != (dot == text.npos)) throw std::invalid_argument("Expected IPv4.");
            auto word = text.substr(0, dot);
            if (word.empty() || word.size() > 3 || (word.size() > 1 && word.front() == '0'))
                throw std::invalid_argument("Expected IPv4.");
            unsigned n = 0;
            for (char c : word)
            {
                if (c < '0' || c > '9') throw std::invalid_argument("Expected IPv4.");
                n = n * 10 + static_cast<unsigned>(c - '0');
            }
            if (n > 255) throw std::invalid_argument("Expected IPv4.");
            result = (result << 8) | n;
            if (dot != text.npos) text.remove_prefix(dot + 1);
        }
        auto first = result >> 24;
        if (!first || first == 127 || first >= 224 || (result & 0xffff0000u) == 0xa9fe0000u)
            throw std::invalid_argument("Expected non-link-local IPv4 unicast.");
        return result;
    }

    template<class Json>
    void AddStatic(Json& settings, std::string const& address, std::string const& prefix,
        std::string const& gateway, std::string rawDns)
    {
        if (prefix.empty() || prefix.size() > 2 || prefix.front() == '0')
            throw std::invalid_argument("Expected prefix from 1 to 32.");
        unsigned bits = 0;
        for (char c : prefix)
        {
            if (c < '0' || c > '9') throw std::invalid_argument("Expected prefix from 1 to 32.");
            bits = bits * 10 + static_cast<unsigned>(c - '0');
        }
        if (bits < 1 || bits > 32) throw std::invalid_argument("Expected prefix from 1 to 32.");
        auto ip = Unicast(address);
        auto mask = UINT32_MAX << (32 - bits);
        auto usable = [&](std::uint32_t n) { auto host = n & ~mask; return bits >= 31 || (host && host != ~mask); };
        if (!usable(ip)) throw std::invalid_argument("Static address is the subnet or broadcast address.");
        if (!gateway.empty())
        {
            auto route = Unicast(gateway);
            if (bits == 32 || route == ip || !usable(route) || (route & mask) != (ip & mask))
                throw std::invalid_argument("Gateway must be a different usable IPv4 address in the same subnet.");
        }
        for (char& c : rawDns) if (c == ',' || c == ';') c = ' ';
        std::istringstream words(rawDns);
        std::vector<std::uint32_t> seen;
        Json dns = Json::array();
        for (std::string word; words >> word;)
        {
            auto server = Unicast(word);
            if (seen.size() == 16) throw std::invalid_argument("A maximum of 16 IPv4 DNS servers is supported.");
            for (auto known : seen) if (known == server) throw std::invalid_argument("Duplicate IPv4 DNS server.");
            seen.push_back(server);
            dns.push_back(word);
        }
        settings["Address"] = address;
        settings["PrefixLength"] = bits;
        settings["Gateway"] = gateway;
        settings["DnsServers"] = std::move(dns);
    }
    template<class Json>
    Json SaveSettings(std::string const& mac, unsigned index, std::string const& revision, bool staticMode,
        std::string const& address, std::string const& prefix, std::string const& gateway, std::string const& dns)
    {
        if (!index || index > 0x7fffffffu || !ValidRevision(revision))
            throw std::invalid_argument("Expected an inspected networkd link and revision.");
        Json settings={{"AdapterMac",mac},{"InterfaceIndex",index},{"ExpectedRevision",revision},
            {"Backend","SystemdNetworkd"},{"Persistence","Persistent"},{"Timing","NextReload"},
            {"Mode",staticMode?"Static":"Dhcp"}};
        if (staticMode) AddStatic(settings,address,prefix,gateway,dns);
        return settings;
    }

    template<class Json>
    Json PrepareSettings(std::string const& mac,unsigned index,std::string const& revision,bool staticMode,
        std::string const& address,std::string const& prefix,std::string const& gateway,std::string const& dns)
    {
        auto request=SaveSettings<Json>(mac,index,revision,staticMode,address,prefix,gateway,dns);
        request.erase("ExpectedRevision");
        request["ExpectedPreparationRevision"]=revision;
        request["Timing"]="InitialDraft";
        return request;
    }

    template<class Json>
    std::pair<std::string,std::string> RequirePreparedProfile(Json const& reply,Json const& request)
    {
        auto const& mac=request.at("AdapterMac").template get_ref<std::string const&>();
        auto flag=[&](char const* key,bool expected) {
            auto it=reply.find(key);
            return it!=reply.end()&&it->is_boolean()&&*it==expected;
        };
        if(request.at("Timing")!="InitialDraft"||mac.size()!=12||
            mac.find_first_not_of("0123456789abcdef")!=std::string::npos||!Index(request)||Index(reply)!=Index(request)||
            reply.value("AdapterMac",std::string())!=mac||reply.value("Backend",std::string())!="SystemdNetworkd"||
            reply.value("Type",std::string())!="ether"||!flag("Prepared",true)||!flag("Written",false)||
            !flag("RuntimeChanged",false)||!flag("OtherManagerOwnershipVerified",false)||!flag("AdminInstallAuthorized",false)||
            reply.contains("Revision")||reply.contains("Saved"))
            throw std::invalid_argument("Initial profile response did not match the selected link or read-only operation.");
        auto filename="05-hcsbox-ipv4-"+mac+".network";
        std::string contents="# HCSBox Guest Tool managed IPv4; version=1; mac="+mac+"\n[Match]\nMACAddress=";
        for(std::size_t i=0;i<mac.size();i+=2){if(i)contents+=':';contents+=mac.substr(i,2);}
        contents+="\n\n[Network]\n";
        if(request.at("Mode")=="Dhcp")contents+="DHCP=ipv4\n";
        else
        {
            contents+="DHCP=no\nAddress="+request.at("Address").template get<std::string>()+"/"+request.at("PrefixLength").dump()+"\n";
            auto gateway=request.at("Gateway").template get<std::string>();
            if(!gateway.empty())contents+="Gateway="+gateway+"\n";
            for(auto const& dns:request.at("DnsServers"))
                contents+="DNS="+dns.template get<std::string>()+"\n";
        }
        if(reply.value("Filename",std::string())!=filename||reply.value("Contents",std::string())!=contents)
            throw std::invalid_argument("Initial profile response did not match the canonical typed draft.");
        return {std::move(filename),std::move(contents)};
    }
}
