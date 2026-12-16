#pragma once
#include "HostNatDhcpSettings.h"
#include "HostDhcpLeaseEvidence.h"
#include <array>
#include <limits>
#include <map>

namespace NanaBox::HostNatDhcp
{
    struct Reply { std::vector<uint8_t> Bytes; Json Leases = Json::array(); };
    inline uint32_t Read32(std::vector<uint8_t> const& bytes, size_t offset)
    { return (uint32_t(bytes.at(offset)) << 24) | (uint32_t(bytes.at(offset + 1)) << 16) | (uint32_t(bytes.at(offset + 2)) << 8) | bytes.at(offset + 3); }
    inline void Put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value)
    { for (unsigned i = 0; i < 4; ++i) bytes.at(offset + i) = static_cast<uint8_t>(value >> (24 - i * 8)); }
    inline uint64_t RetainedExpiry(Json const& lease, uint64_t proposed)
    {
        return (std::max)(LeaseEvidence::Unsigned(lease.at("Expires"),
            (std::numeric_limits<uint64_t>::max)()), proposed);
    }

    inline void QuarantineLease(Json& lease, uint64_t until)
    {
        lease["Expires"] = RetainedExpiry(lease, until);
        lease["State"] = "declined";
    }

    // Called only when the host's existing probe reports an address conflict.
    // The offer may reoffer an already bound address with a longer expiry.
    inline void QuarantineOfferConflict(Reply& reply, uint32_t address, uint64_t until)
    {
        auto tracked = std::find_if(reply.Leases.begin(), reply.Leases.end(), [&](auto const& lease)
        { return lease.at("Address") == address && lease.at("State") != "declined"; });
        if (tracked == reply.Leases.end())
            throw std::invalid_argument("Conflicting DHCP offer has no tracked lease");
        QuarantineLease(*tracked, until);
        reply.Bytes.clear();
    }

    // The transport serializes calls, validates ingress interface, persists Leases
    // atomically before sending Bytes, and broadcasts replies only on that interface.
    inline Reply Handle(Settings const& s, std::vector<uint8_t> const& request, Json snapshot, uint64_t now)
    {
        Reply result;
        if (!snapshot.is_array()||snapshot.size()>65536) throw std::invalid_argument("Invalid DHCP lease store");
        std::set<std::string> seenMac; std::set<uint32_t> seenIp;
        for (auto const& lease : snapshot)
        {
            auto [ip,mac,expiry,state]=LeaseEvidence::Decode(lease);
            bool reserved = false, foreignReservation = false;
            for (auto const& r : s.Reservations) { reserved |= r.Mac == mac && r.Ip == ip; foreignReservation |= r.Mac != mac && r.Ip == ip; }
            if (expiry <= now) continue;
            // A settings edit cannot revoke an address already in use. Retain
            // incompatible live leases as quarantines until their original
            // expiry; even a new reservation must not reuse such an address.
            bool quarantine = state == "declined";
            if (!s.Usable(ip) || ip == s.Gateway ||
                (!quarantine && ((!reserved && (!s.Pool.Contains(ip) || s.Excluded(ip))) || foreignReservation)) ||
                expiry - now > 604800 ||
                (!quarantine && !seenMac.insert(mac).second) || !seenIp.insert(ip).second)
                throw std::invalid_argument("Lease store does not match the authorized scope");
            result.Leases.push_back(lease);
        }
        if (request.size() < 241 || request.size() > 1500 || request[0] != 1 || request[1] != 1 || request[2] != 6 || request[3] || Read32(request,24) || Read32(request,236) != 0x63825363) return result;
        if ((request[28] & 1) || std::all_of(request.begin()+28,request.begin()+34,[](uint8_t b){return b==0;})) return result;
        static char const hex[] = "0123456789abcdef"; std::string mac;
        for (size_t i = 28; i != 34; ++i) { mac += hex[request[i] >> 4]; mac += hex[request[i] & 15]; }
        std::map<uint8_t,std::vector<uint8_t>> options; bool ended = false;
        for (size_t i = 240; i < request.size();)
        {
            auto code = request[i++]; if (!code) continue; if (code == 255) { ended = true; break; }
            if (i == request.size()) return result;
            auto length = request[i++];
            if (i + length > request.size() || options.count(code)) return result;
            options.emplace(code,std::vector<uint8_t>(request.begin()+i,request.begin()+i+length)); i += length;
        }
        if (!ended || options.count(52) || !options.count(53) || options[53].size()!=1) return result;
        auto type=options[53][0];
        auto optionIp=[&](uint8_t code)->uint32_t { auto it=options.find(code); if(it==options.end())return 0; if(it->second.size()!=4)throw std::invalid_argument("Malformed DHCP address option");return Read32(it->second,0); };
        uint32_t requested{}, server{};
        try { requested=optionIp(50); server=optionIp(54); } catch (std::invalid_argument const&) { return result; }
        if (server && server != s.Gateway) return result;
        auto ciaddr=Read32(request,12); uint32_t candidate=0;
        for(auto const& r:s.Reservations)if(r.Mac==mac)candidate=r.Ip;
        if(!candidate)for(auto const& l:result.Leases)if(l.at("Mac")==mac && l.at("State")!="declined")candidate=l.at("Address").get<uint32_t>();
        auto available=[&](uint32_t ip) {
            if(!s.Usable(ip)||ip==s.Gateway)return false;
            bool mine=false; for(auto const&r:s.Reservations){if(r.Ip==ip&&r.Mac!=mac)return false;if(r.Ip==ip&&r.Mac==mac)mine=true;}
            if(!mine&&(!s.Pool.Contains(ip)||s.Excluded(ip)))return false;
            for(auto const&l:result.Leases)if(l.at("Address")==ip&&(l.at("Mac")!=mac||l.at("State")=="declined"))return false;
            return true;
        };
        auto eraseMine=[&](){ for(auto it=result.Leases.begin();it!=result.Leases.end();)if(it->at("Mac")==mac && it->at("State")!="declined")it=result.Leases.erase(it);else ++it; };
        if(type==7) { if(ciaddr&&candidate==ciaddr){eraseMine();} return result; }
        if(type==4)
        {
            if(server==s.Gateway && requested)
            {
                // Only a tracked offer or lease can be declined. In particular,
                // a reservation alone must not create duplicate quarantines.
                for(auto& lease : result.Leases)
                {
                    if(lease.at("Mac")!=mac || lease.at("Address")!=requested || lease.at("State")=="declined") continue;
                    QuarantineLease(lease, now + s.LeaseSeconds);
                    break;
                }
            }
            return result;
        }
        uint8_t responseType=0;
        if(type==1)
        {
            if(!candidate&&requested&&available(requested))candidate=requested;
            if(!candidate)for(uint32_t ip=s.Pool.First;;++ip){if(available(ip)){candidate=ip;break;}if(ip==s.Pool.Last)break;}
            if (!candidate || !available(candidate)) return result;
            responseType = 2;
        }
        else if(type==3)
        {
            if((server&&!requested)||(!server&&requested&&ciaddr)||(!requested&&!ciaddr))return result;
            auto wanted=requested?requested:ciaddr;
            // Never ACK an address which this server did not offer or lease.
            if(candidate!=wanted||!available(wanted))responseType=6;else responseType=5;
        }
        else return result;
        if (responseType != 6)
        {
            auto bound = std::find_if(result.Leases.begin(), result.Leases.end(), [&](auto const& lease)
            { return lease.at("Mac") == mac && lease.at("Address") == candidate && lease.at("State") == "bound"; });
            if (bound == result.Leases.end())
            {
                eraseMine();
                result.Leases.push_back({{"Mac", mac}, {"Address", candidate},
                    {"Expires", now + (responseType == 2 ? 60 : s.LeaseSeconds)},
                    {"State", responseType == 2 ? "offer" : "bound"}});
            }
            else if (responseType == 5)
            {
                // The new ACK still advertises the configured duration. If
                // that ACK is lost, the client can keep using the prior lease.
                // Keep the later expiry in the persisted address hold.
                (*bound)["Expires"] = RetainedExpiry(*bound, now + s.LeaseSeconds);
            }
            // A DISCOVER may reoffer a bound address without changing its hold.
        }
        result.Bytes.assign(240,0);auto& out=result.Bytes;
        out[0]=2;out[1]=1;out[2]=6;std::copy(request.begin()+4,request.begin()+8,out.begin()+4);
        out[10]=0x80;std::copy(request.begin()+28,request.begin()+44,out.begin()+28);
        Put32(out,16,responseType==6?0:candidate);Put32(out,20,s.Gateway);Put32(out,236,0x63825363);
        auto option=[&](uint8_t code,std::vector<uint8_t> bytes){out.push_back(code);out.push_back(static_cast<uint8_t>(bytes.size()));out.insert(out.end(),bytes.begin(),bytes.end());};
        auto ipOption=[&](uint8_t code,uint32_t value){std::vector<uint8_t> b(4);Put32(b,0,value);option(code,b);};
        option(53,{responseType});ipOption(54,s.Gateway);
        if(responseType!=6){ipOption(1,s.Mask);ipOption(3,s.Gateway);ipOption(51,s.LeaseSeconds);ipOption(58,s.LeaseSeconds/2);ipOption(59,s.LeaseSeconds*7/8);std::vector<uint8_t> dns(s.Dns.size()*4);for(size_t i=0;i<s.Dns.size();++i)Put32(dns,i*4,s.Dns[i]);option(6,dns);}
        out.push_back(255);if(out.size()<300)out.resize(300);return result;
    }
}
