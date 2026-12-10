#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <string>
#include <vector>
#include <set>
#include <stdexcept>
#include <algorithm>

namespace NanaBox::HostNatDhcp
{
    using Json = nlohmann::json;
    inline uint32_t Address(std::string const& text)
    {
        uint32_t result = 0; size_t position = 0;
        for (unsigned part = 0; part != 4; ++part)
        {
            unsigned value = 0, digits = 0;
            while (position < text.size() && text[position] >= '0' && text[position] <= '9')
            { value = value * 10 + text[position++] - '0'; if (++digits > 3 || value > 255) throw std::invalid_argument("Invalid IPv4 address"); }
            if (!digits || (part != 3 && (position == text.size() || text[position++] != '.')))
                throw std::invalid_argument("Invalid IPv4 address");
            result = (result << 8) | value;
        }
        if (position != text.size()) throw std::invalid_argument("Invalid IPv4 address");
        return result;
    }
    inline std::string Text(uint32_t ip)
    { return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255) + "." + std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255); }
    struct Range { uint32_t First{}, Last{}; bool Contains(uint32_t value) const { return value >= First && value <= Last; } };
    struct Reservation { std::string Mac; uint32_t Ip{}; };
    struct Mapping { std::string Protocol; uint16_t ExternalPort{}, InternalPort{}; uint32_t InternalAddress{}; };
    struct Settings
    {
        bool EnableNat{true}, EnableDhcp{true};
        std::string ExistingNatName;
        uint32_t Network{}, Mask{}, Gateway{}; unsigned Prefix{}, LeaseSeconds{};
        Range Pool; std::vector<uint32_t> Dns; std::vector<Range> Exclusions;
        std::vector<Reservation> Reservations; std::vector<Mapping> Mappings;
        bool Usable(uint32_t value) const { return (value & Mask) == Network && value != Network && value != (Network | ~Mask); }
        bool Excluded(uint32_t value) const
        { for (auto const& range : Exclusions) if (range.Contains(value)) return true; return false; }
        static Settings Parse(Json const& data)
        {
            auto object = [](Json const& value, std::set<std::string> const& keys) {
                if (!value.is_object()) throw std::invalid_argument("Expected settings object");
                for (auto const& item : value.items()) if (!keys.count(item.key())) throw std::invalid_argument("Unknown settings field");
            };
            auto number = [](Json const& value, uint64_t maximum) {
                if (!(value.is_number_unsigned() || (value.is_number_integer() && value.get<int64_t>() >= 0)) || value.get<uint64_t>() > maximum)
                    throw std::invalid_argument("Expected bounded nonnegative integer");
            };
            object(data,{"ExistingNatName","EnableNat","EnableDhcp","Network","PrefixLength","Gateway","PoolStart","PoolEnd","LeaseSeconds","Dns","Exclusions","Reservations","Mappings"});
            number(data.at("PrefixLength"),32); number(data.at("LeaseSeconds"),604800);
            for (auto const& key : {"Dns","Exclusions","Reservations","Mappings"})
                if (data.contains(key) && (!data.at(key).is_array() || data.at(key).size() > 256)) throw std::invalid_argument("Invalid settings list");
            for (auto const& item : data.value("Exclusions",Json::array())) object(item,{"Start","End"});
            for (auto const& item : data.value("Reservations",Json::array())) object(item,{"Mac","Address"});
            for (auto const& item : data.value("Mappings",Json::array())) { object(item,{"Protocol","ExternalPort","InternalPort","InternalAddress"}); number(item.at("ExternalPort"),65535); number(item.at("InternalPort"),65535); }
            Settings s;
            for (auto key : {"EnableNat", "EnableDhcp"})
                if (data.contains(key) && !data.at(key).is_boolean()) throw std::invalid_argument("Enable flags must be booleans");
            if (data.contains("ExistingNatName"))
            {
                s.ExistingNatName = data.at("ExistingNatName").get<std::string>();
                if (s.ExistingNatName.size() > 256 || s.ExistingNatName.find_first_of("\r\n") != std::string::npos || s.ExistingNatName.find('\0') != std::string::npos)
                    throw std::invalid_argument("Invalid existing NAT name");
            }
            s.EnableNat = data.value("EnableNat", true); s.EnableDhcp = data.value("EnableDhcp", true);
            s.Prefix = data.at("PrefixLength").get<unsigned>();
            if (s.Prefix < 8 || s.Prefix > 29) throw std::invalid_argument("Prefix length must be 8 through 29");
            s.Mask = 0xffffffffu << (32 - s.Prefix); s.Network = Address(data.at("Network").get<std::string>());
            if ((s.Network & s.Mask) != s.Network || !((s.Network >> 24) == 10 || (s.Network >> 20) == 0xac1 || (s.Network >> 16) == 0xc0a8))
                throw std::invalid_argument("Select a canonical RFC1918 subnet");
            if (((s.Network >> 20) == 0xac1 && s.Prefix < 12) || ((s.Network >> 16) == 0xc0a8 && s.Prefix < 16)) throw std::invalid_argument("Subnet extends outside RFC1918 space");
            s.Gateway = Address(data.at("Gateway").get<std::string>());
            s.Pool = {Address(data.at("PoolStart").get<std::string>()), Address(data.at("PoolEnd").get<std::string>())};
            s.LeaseSeconds = data.at("LeaseSeconds").get<unsigned>();
            if (!s.Usable(s.Gateway) || !s.Usable(s.Pool.First) || !s.Usable(s.Pool.Last) || s.Pool.First > s.Pool.Last || uint64_t(s.Pool.Last) - s.Pool.First > 65535 || s.Pool.Contains(s.Gateway) || s.LeaseSeconds < 60 || s.LeaseSeconds > 604800)
                throw std::invalid_argument("Invalid gateway, pool, or lease duration");
            for (auto const& value : data.at("Dns"))
            { auto ip = Address(value.get<std::string>()); if ((ip >> 24) == 0 || ip == 0xffffffff || (ip >> 28) >= 14 || (ip >> 24) == 127) throw std::invalid_argument("Invalid DNS address"); s.Dns.push_back(ip); }
            if (s.Dns.empty() || s.Dns.size() > 4) throw std::invalid_argument("Supply one through four DNS addresses");
            for (auto const& value : data.value("Exclusions", Json::array()))
            { Range r{Address(value.at("Start")), Address(value.at("End"))}; if (!s.Pool.Contains(r.First) || !s.Pool.Contains(r.Last) || r.First > r.Last) throw std::invalid_argument("Exclusion outside pool"); s.Exclusions.push_back(r); }
            std::set<std::string> macs; std::set<uint32_t> ips;
            for (auto const& value : data.value("Reservations", Json::array()))
            {
                auto mac = value.at("Mac").get<std::string>();
                if (mac.size() != 12) throw std::invalid_argument("Reservation MAC must contain twelve hexadecimal digits");
                for (auto& c : mac) { if (c >= 'A' && c <= 'F') c += 32; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) throw std::invalid_argument("Invalid reservation MAC"); }
                if (mac == "000000000000" || (std::stoi(mac.substr(0, 2), nullptr, 16) & 1)) throw std::invalid_argument("Reservation requires unicast MAC");
                auto ip = Address(value.at("Address"));
                if (!s.Usable(ip) || ip == s.Gateway || !macs.insert(mac).second || !ips.insert(ip).second) throw std::invalid_argument("Invalid or duplicate reservation");
                s.Reservations.push_back({mac, ip});
            }
            std::set<std::pair<std::string, unsigned>> ports;
            for (auto const& value : data.value("Mappings", Json::array()))
            {
                auto protocol = value.at("Protocol").get<std::string>(); auto external = value.at("ExternalPort").get<unsigned>(), internal = value.at("InternalPort").get<unsigned>(); auto ip = Address(value.at("InternalAddress"));
                if ((protocol != "TCP" && protocol != "UDP") || !external || external > 65535 || !internal || internal > 65535 || !s.Usable(ip) || ip == s.Gateway || !ports.insert({protocol, external}).second) throw std::invalid_argument("Invalid or duplicate port mapping");
                s.Mappings.push_back({protocol, static_cast<uint16_t>(external), static_cast<uint16_t>(internal), ip});
            }
            if (!s.ExistingNatName.empty() && !s.Mappings.empty()) throw std::invalid_argument("Mappings on an existing shared NAT are read-only");
            bool available=false;
            for(uint32_t ip=s.Pool.First;;++ip) { bool reserved=false; for(auto const& r:s.Reservations) reserved |= r.Ip==ip; if(!reserved&&!s.Excluded(ip)){available=true;break;} if(ip==s.Pool.Last)break; }
            if(s.EnableDhcp && !available) throw std::invalid_argument("DHCP pool has no dynamic addresses after exclusions and reservations");
            return s;
        }
    };
}
