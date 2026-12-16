#include "../NanaBox/HostNatDhcpSettings.h"
#include "../NanaBox/HostDhcpProtocol.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>

using namespace NanaBox::HostNatDhcp;

namespace
{
    unsigned checks = 0, failures = 0;
    void Check(bool condition, char const* name)
    {
        ++checks;
        if (!condition) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Throws(F&& action)
    {
        try { action(); return false; } catch (...) { return true; }
    }
    Json Base()
    {
        return Json{
            {"Network", "192.168.50.0"}, {"PrefixLength", 24}, {"Gateway", "192.168.50.1"},
            {"PoolStart", "192.168.50.100"}, {"PoolEnd", "192.168.50.102"},
            {"LeaseSeconds", 600}, {"Dns", Json::array({"1.1.1.1"})},
            {"Exclusions", Json::array()}, {"Reservations", Json::array()}, {"Mappings", Json::array()}};
    }
    Json Reservation(std::string mac, std::string ip)
    { return {{"Mac", std::move(mac)}, {"Address", std::move(ip)}}; }
    Json Exclusion(std::string first, std::string last)
    { return {{"Start", std::move(first)}, {"End", std::move(last)}}; }
    Json Mapping(std::string protocol, int external, int internal, std::string ip)
    {
        return {{"Protocol", std::move(protocol)}, {"ExternalPort", external},
            {"InternalPort", internal}, {"InternalAddress", std::move(ip)}};
    }
    void RejectSettings(Json value, char const* name)
    { Check(Throws([&] { (void)Settings::Parse(value); }), name); }

    void TestSettings()
    {
        auto input = Base();
        auto parsed = Settings::Parse(input);
        Check(parsed.Network == 0xc0a83200 && parsed.Gateway == 0xc0a83201 &&
            parsed.Pool.First == 0xc0a83264 && parsed.Pool.Last == 0xc0a83266,
            "IPv4 typed fields use host-order integers");
        Check(parsed.LeaseSeconds == 600 && parsed.Dns == std::vector<uint32_t>{0x01010101},
            "lease and DNS values parse");
        Check(Text(parsed.Gateway) == "192.168.50.1", "host-order address renders back to dotted decimal");

        auto bad = Base(); bad["Unexpected"] = 1; RejectSettings(bad, "unknown root setting rejected");
        bad = Base(); bad["Exclusions"] = Json::array({{{"Start", "192.168.50.100"}, {"End", "192.168.50.100"}, {"Extra", 1}}});
        RejectSettings(bad, "unknown nested exclusion field rejected");
        bad = Base(); bad["PrefixLength"] = -1; RejectSettings(bad, "negative prefix rejected");
        bad = Base(); bad["LeaseSeconds"] = -1; RejectSettings(bad, "negative lease rejected");
        bad = Base(); bad["LeaseSeconds"] = 59; RejectSettings(bad, "lease below minimum rejected");
        bad = Base(); bad["LeaseSeconds"] = 604801; RejectSettings(bad, "lease above maximum rejected");
        bad = Base(); bad["PrefixLength"] = 7; RejectSettings(bad, "prefix below minimum rejected");
        bad = Base(); bad["PrefixLength"] = 30; RejectSettings(bad, "prefix above maximum rejected");
        bad = Base(); bad["Network"] = "192.168.50.1"; RejectSettings(bad, "noncanonical network address rejected");
        bad = Base(); bad["Network"] = "8.8.8.0"; RejectSettings(bad, "non-RFC1918 network rejected");
        bad = Base(); bad["Network"] = "172.15.0.0"; bad["PrefixLength"] = 16; RejectSettings(bad, "outside 172.16/12 rejected");
        bad = Base(); bad["Network"] = "172.16.0.0"; bad["PrefixLength"] = 8; RejectSettings(bad, "RFC1918 crossing prefix rejected");
        bad = Base(); bad["Network"] = "192.168.0.0"; bad["PrefixLength"] = 15; RejectSettings(bad, "RFC1918 crossing 192.168 prefix rejected");
        bad = Base(); bad["Network"] = "10.0.0.0"; bad["PrefixLength"] = 8;
        bad["Gateway"] = "10.0.0.1"; bad["PoolStart"] = "10.0.1.0"; bad["PoolEnd"] = "10.1.0.255";
        Check(!Throws([&] { (void)Settings::Parse(bad); }), "pool of exactly 65536 addresses accepted");
        bad["PoolEnd"] = "10.1.1.0"; RejectSettings(bad, "pool of 65537 addresses rejected");
        bad = Base(); bad["PoolStart"] = "192.168.50.0100"; RejectSettings(bad, "malformed IPv4 component rejected");
        bad = Base(); bad["PoolEnd"] = "192.168.50.256"; RejectSettings(bad, "IPv4 component above 255 rejected");
        bad = Base(); bad["PoolEnd"] = "192.168.50.102x"; RejectSettings(bad, "trailing IPv4 data rejected");
        bad = Base(); bad["Gateway"] = "192.168.50.0"; RejectSettings(bad, "network address cannot be gateway");
        bad = Base(); bad["Gateway"] = "192.168.51.1"; RejectSettings(bad, "gateway outside subnet rejected");
        bad = Base(); bad["Gateway"] = "192.168.50.100"; RejectSettings(bad, "gateway inside dynamic pool rejected");
        bad = Base(); bad["PoolStart"] = "192.168.50.102"; bad["PoolEnd"] = "192.168.50.100"; RejectSettings(bad, "reversed pool rejected");
        bad = Base(); bad["PoolEnd"] = "192.169.50.100"; RejectSettings(bad, "pool outside subnet rejected");
        bad = Base(); bad["PoolEnd"] = "192.168.50.100"; bad["PoolStart"] = "192.168.50.100";
        bad["Reservations"] = Json::array({Reservation("021122334455", "192.168.50.100")});
        RejectSettings(bad, "pool with no dynamic address after reservation rejected");
        bad = Base(); bad["PoolEnd"] = "192.168.50.102";
        bad["Exclusions"] = Json::array({Exclusion("192.168.50.100", "192.168.50.101"), Exclusion("192.168.50.102", "192.168.50.102")});
        RejectSettings(bad, "pool with no dynamic address after exclusions rejected");
        bad = Base(); bad["Dns"] = Json::array(); RejectSettings(bad, "empty DNS list rejected");
        bad = Base(); bad["Dns"] = Json::array({"0.0.0.0"}); RejectSettings(bad, "unspecified DNS rejected");
        bad = Base(); bad["Dns"] = Json::array({"255.255.255.255"}); RejectSettings(bad, "broadcast DNS rejected");
        bad = Base(); bad["Dns"] = Json::array({"127.0.0.1"}); RejectSettings(bad, "loopback DNS rejected");
        bad = Base(); bad["Dns"] = Json::array({"224.0.0.1"}); RejectSettings(bad, "multicast DNS rejected");
        bad = Base(); bad["Dns"] = Json::array({"1.1.1.1", "1.0.0.1", "8.8.8.8", "8.8.4.4", "9.9.9.9"});
        RejectSettings(bad, "more than four DNS addresses rejected");
        bad = Base(); bad["Dns"] = Json::array({"1.1.1.1", 3}); RejectSettings(bad, "non-string DNS item rejected");

        bad = Base(); bad["Exclusions"] = Json::array({Exclusion("192.168.50.99", "192.168.50.100")});
        RejectSettings(bad, "exclusion starting outside pool rejected");
        bad = Base(); bad["Exclusions"] = Json::array({Exclusion("192.168.50.102", "192.168.50.101")});
        RejectSettings(bad, "reversed exclusion rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("00112233445", "192.168.50.101")});
        RejectSettings(bad, "short reservation MAC rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("00112233445g", "192.168.50.101")});
        RejectSettings(bad, "nonhex reservation MAC rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("011122334455", "192.168.50.101")});
        RejectSettings(bad, "multicast reservation MAC rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("000000000000", "192.168.50.101")});
        RejectSettings(bad, "zero reservation MAC rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("001122334455", "192.168.50.101"), Reservation("001122334455", "192.168.50.102")});
        RejectSettings(bad, "duplicate reservation MAC rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("001122334455", "192.168.50.101"), Reservation("021122334455", "192.168.50.101")});
        RejectSettings(bad, "duplicate reservation address rejected");
        bad = Base(); bad["Reservations"] = Json::array({Reservation("001122334455", "192.168.50.1")});
        RejectSettings(bad, "gateway reservation rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("ICMP", 80, 80, "192.168.50.101")});
        RejectSettings(bad, "unknown mapping protocol rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("TCP", 0, 80, "192.168.50.101")});
        RejectSettings(bad, "zero external port rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("UDP", 80, 65536, "192.168.50.101")});
        RejectSettings(bad, "internal port above 65535 rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("TCP", 80, 8080, "192.168.50.1")});
        RejectSettings(bad, "gateway mapping target rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("TCP", 80, 8080, "192.168.50.101"), Mapping("TCP", 80, 9090, "192.168.50.102")});
        RejectSettings(bad, "duplicate protocol and external port rejected");
        bad = Base(); bad["Mappings"] = Json::array({Mapping("TCP", -1, 80, "192.168.50.101")});
        RejectSettings(bad, "negative mapping port rejected");

        for (auto key : {"Dns", "Exclusions", "Reservations", "Mappings"})
        {
            bad = Base(); bad[key] = Json::array();
            for (unsigned i = 0; i < 257; ++i)
                bad[key].push_back(key == std::string("Dns") ? Json("1.1.1.1") : Json::object());
            RejectSettings(bad, "settings list above 256 entries rejected");
        }
    }

    std::vector<uint8_t> IpBytes(uint32_t ip)
    { return {static_cast<uint8_t>(ip >> 24), static_cast<uint8_t>(ip >> 16), static_cast<uint8_t>(ip >> 8), static_cast<uint8_t>(ip)}; }
    void AddOption(std::vector<uint8_t>& packet, uint8_t code, std::vector<uint8_t> const& data)
    { packet.push_back(code); packet.push_back(static_cast<uint8_t>(data.size())); packet.insert(packet.end(), data.begin(), data.end()); }
    std::vector<uint8_t> Request(uint8_t type, std::string mac = "001122334455", uint32_t xid = 0x12345678,
        uint32_t ciaddr = 0, uint32_t requested = 0, uint32_t server = 0)
    {
        std::vector<uint8_t> packet(240, 0);
        packet[0] = 1; packet[1] = 1; packet[2] = 6;
        packet[4] = static_cast<uint8_t>(xid >> 24); packet[5] = static_cast<uint8_t>(xid >> 16);
        packet[6] = static_cast<uint8_t>(xid >> 8); packet[7] = static_cast<uint8_t>(xid);
        packet[12] = static_cast<uint8_t>(ciaddr >> 24); packet[13] = static_cast<uint8_t>(ciaddr >> 16);
        packet[14] = static_cast<uint8_t>(ciaddr >> 8); packet[15] = static_cast<uint8_t>(ciaddr);
        for (size_t i = 0; i < 6; ++i)
        {
            auto digit = [](char c) -> uint8_t { return static_cast<uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
            packet[28 + i] = static_cast<uint8_t>((digit(mac[i * 2]) << 4) | digit(mac[i * 2 + 1]));
        }
        packet[236] = 0x63; packet[237] = 0x82; packet[238] = 0x53; packet[239] = 0x63;
        AddOption(packet, 53, {type});
        if (requested) AddOption(packet, 50, IpBytes(requested));
        if (server) AddOption(packet, 54, IpBytes(server));
        packet.push_back(255);
        return packet;
    }
    std::vector<uint8_t> ReplyOption(std::vector<uint8_t> const& packet, uint8_t wanted)
    {
        for (size_t i = 240; i + 2 <= packet.size();)
        {
            auto code = packet[i++]; if (code == 255) break; if (!code) continue;
            auto size = packet[i++]; if (i + size > packet.size()) return {};
            if (code == wanted) return {packet.begin() + i, packet.begin() + i + size};
            i += size;
        }
        return {};
    }
    uint8_t ReplyType(std::vector<uint8_t> const& packet)
    {
        auto value = ReplyOption(packet, 53);
        return value.size() == 1 ? value[0] : 0;
    }
    Json Lease(std::string mac, std::string address, uint64_t expiry, std::string state)
    { return {{"Mac", std::move(mac)}, {"Address", Address(std::move(address))}, {"Expires", expiry}, {"State", std::move(state)}}; }
    void RejectLeaseStore(Settings const& settings, Json snapshot, char const* name)
    { Check(Throws([&] { (void)Handle(settings, Request(1), snapshot, 1000); }), name); }

    void TestDhcp()
    {
        constexpr uint64_t now = 1000;
        auto settings = Settings::Parse(Base());
        auto packet = Request(1, "001122334455", 0x89abcdef);
        auto offer = Handle(settings, packet, Json::array(), now);
        Check(offer.Bytes.size() >= 300 && ReplyType(offer.Bytes) == 2, "DHCPDISCOVER yields a padded DHCPOFFER");
        Check(Read32(offer.Bytes, 4) == 0x89abcdef && offer.Bytes[28] == 0 && offer.Bytes[29] == 0x11 && offer.Bytes[33] == 0x55,
            "reply echoes transaction ID and client hardware address");
        Check(Read32(offer.Bytes, 16) == 0xc0a83264 && offer.Leases.size() == 1 &&
            offer.Leases[0].at("State") == "offer" && offer.Leases[0].at("Address") == 0xc0a83264 &&
            offer.Leases[0].at("Expires") == now + 60,
            "first dynamic offer is tracked with its short expiry");

        auto discoverWithWrongServer = Handle(settings, Request(1, "001122334455", 1, 0, 0, 0xc0a832fe), Json::array(), now);
        Check(discoverWithWrongServer.Bytes.empty(), "wrong DHCP server identifier is ignored");
        auto wrongHardwareType = packet; wrongHardwareType[1] = 2;
        Check(Handle(settings, wrongHardwareType, Json::array(), now).Bytes.empty(), "wrong hardware type ignored");
        auto wrongHardwareLength = packet; wrongHardwareLength[2] = 5;
        Check(Handle(settings, wrongHardwareLength, Json::array(), now).Bytes.empty(), "wrong hardware address length ignored");
        auto zeroMac = packet; std::fill(zeroMac.begin() + 28, zeroMac.begin() + 34, uint8_t{});
        Check(Handle(settings, zeroMac, Json::array(), now).Bytes.empty(), "zero client MAC ignored");
        auto multicastMac = packet; multicastMac[28] = 0x01;
        Check(Handle(settings, multicastMac, Json::array(), now).Bytes.empty(), "multicast client MAC ignored");
        Check(Handle(settings, Request(9), Json::array(), now).Bytes.empty(), "unsupported DHCP message type ignored");
        auto wrongCookie = packet; wrongCookie[239] = 0;
        Check(Handle(settings, wrongCookie, Json::array(), now).Bytes.empty(), "invalid DHCP magic cookie ignored");
        for (size_t size : {size_t(0), size_t(240), size_t(241), size_t(1501)})
        {
            auto malformed = packet; malformed.resize(size);
            Check(Handle(settings, malformed, Json::array(), now).Bytes.empty(), "short or oversized packet ignored");
        }
        auto truncatedOption = packet; truncatedOption.resize(243); truncatedOption[241] = 4;
        Check(Handle(settings, truncatedOption, Json::array(), now).Bytes.empty(), "truncated DHCP option ignored");
        auto noEnd = packet; noEnd.pop_back();
        Check(Handle(settings, noEnd, Json::array(), now).Bytes.empty(), "option list without end marker ignored");
        auto duplicateType = packet; duplicateType.pop_back(); AddOption(duplicateType, 53, {1}); duplicateType.push_back(255);
        Check(Handle(settings, duplicateType, Json::array(), now).Bytes.empty(), "duplicate DHCP option ignored");

        auto discoverReservation = Base(); discoverReservation["Reservations"] = Json::array({Reservation("001122334455", "192.168.50.102")});
        auto reservedOffer = Handle(Settings::Parse(discoverReservation), Request(1), Json::array(), now);
        Check(Read32(reservedOffer.Bytes, 16) == 0xc0a83266, "reserved client receives its reserved address");
        auto excludedSettings = Base(); excludedSettings["Exclusions"] = Json::array({Exclusion("192.168.50.100", "192.168.50.100")});
        auto excludedOffer = Handle(Settings::Parse(excludedSettings), Request(1), Json::array(), now);
        Check(Read32(excludedOffer.Bytes, 16) == 0xc0a83265, "dynamic allocation skips excluded address");

        Json full = Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bound"),
            Lease("021122334456", "192.168.50.101", now + 500, "offer"),
            Lease("021122334457", "192.168.50.102", now + 500, "bound")});
        auto exhausted = Handle(settings, Request(1), full, now);
        Check(exhausted.Bytes.empty() && exhausted.Leases.size() == 3, "fully leased pool has no offer");
        auto expired = Handle(settings, Request(1), Json::array({Lease("021122334455", "192.168.50.100", now, "bound")}), now);
        Check(Read32(expired.Bytes, 16) == 0xc0a83264 && expired.Leases.size() == 1,
            "expired address becomes available and is replaced by a fresh offer");
        auto conflict = Handle(settings, Request(1), Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bound")}), now);
        Check(Read32(conflict.Bytes, 16) == 0xc0a83265, "active lease prevents duplicate allocation");

        auto ack = Handle(settings, Request(3, "001122334455", 0xaabbccdd, 0, 0xc0a83264, 0xc0a83201), offer.Leases, now + 1);
        Check(ReplyType(ack.Bytes) == 5 && Read32(ack.Bytes, 16) == 0xc0a83264 && Read32(ack.Bytes, 4) == 0xaabbccdd &&
            ack.Leases.size() == 1 && ack.Leases[0].at("State") == "bound",
            "matching DHCPREQUEST is acknowledged and binds the offered address");
        auto unknownRequest = Handle(settings, Request(3, "021122334455", 1, 0, 0xc0a83264, 0xc0a83201), Json::array(), now);
        Check(ReplyType(unknownRequest.Bytes) == 6, "unoffered requested address receives DHCPNAK");

        auto decline = Handle(settings, Request(4, "001122334455", 1, 0, 0xc0a83264, 0xc0a83201), offer.Leases, now + 2);
        Check(decline.Bytes.empty() && decline.Leases.size() == 1 && decline.Leases[0].at("State") == "declined" &&
            decline.Leases[0].at("Address") == 0xc0a83264,
            "DHCPDECLINE quarantines the offered address");
        auto reserved = Settings::Parse(discoverReservation);
        auto reservedDecline = Request(4, "001122334455", 1, 0, 0xc0a83266, 0xc0a83201);
        auto unsolicitedDecline = Handle(reserved, reservedDecline, Json::array(), now + 1);
        Check(unsolicitedDecline.Bytes.empty() && unsolicitedDecline.Leases.empty(),
            "a reservation without an offer or bound lease cannot be declined");
        auto firstReservedDecline = Handle(reserved, reservedDecline, reservedOffer.Leases, now + 2);
        auto repeatedReservedDecline = Handle(reserved, reservedDecline, firstReservedDecline.Leases, now + 3);
        Check(firstReservedDecline.Leases.size() == 1 &&
            firstReservedDecline.Leases[0].at("State") == "declined" &&
            repeatedReservedDecline.Leases == firstReservedDecline.Leases,
            "a repeated reserved-address decline cannot create duplicate quarantines");
        auto longHeldLease = Json::array({Lease("001122334455", "192.168.50.102", now + 3600, "bound")});
        auto longHeldDecline = Handle(reserved, reservedDecline, longHeldLease, now + 2);
        Check(longHeldDecline.Leases.size() == 1 && longHeldDecline.Leases[0].at("State") == "declined" &&
            longHeldDecline.Leases[0].at("Expires") == now + 3600,
            "declining a bound address after shortening lease duration cannot truncate quarantine");
        auto afterDecline = Handle(settings, Request(1, "021122334455"), decline.Leases, now + 3);
        Check(Read32(afterDecline.Bytes, 16) == 0xc0a83265, "declined address remains unavailable to another MAC");
        Json declinedSameMac = Json::array({Lease("001122334455", "192.168.50.100", now + 500, "declined"),
            Lease("001122334455", "192.168.50.101", now + 500, "declined")});
        auto repeatedDecline = Handle(settings, Request(1), declinedSameMac, now);
        Check(Read32(repeatedDecline.Bytes, 16) == 0xc0a83266, "multiple declined records for one MAC are retained and excluded");
        auto declinedExpired = Handle(settings, Request(1), Json::array({Lease("001122334455", "192.168.50.100", now, "declined")}), now);
        Check(Read32(declinedExpired.Bytes, 16) == 0xc0a83264, "expired declined quarantine returns to the pool");

        auto release = Handle(settings, Request(7, "001122334455", 1, 0xc0a83264), offer.Leases, now + 4);
        Check(release.Bytes.empty() && release.Leases.empty(), "matching DHCPRELEASE frees the lease without a reply");
        auto mismatchedRelease = Handle(settings, Request(7, "001122334455", 1, 0xc0a83265), offer.Leases, now + 4);
        Check(mismatchedRelease.Leases.size() == 1, "mismatched DHCPRELEASE preserves lease");

        RejectLeaseStore(settings, Json::object(), "nonarray lease store rejected");
        auto strict=Lease("021122334455","192.168.50.100",now+500,"bound");
        auto invalid=strict;invalid["Address"]=strict.at("Address").get<double>()+0.5;
        RejectLeaseStore(settings, Json::array({invalid}), "fractional persisted address rejected before narrowing");
        invalid=strict;invalid["Address"]=strict.at("Address").get<uint64_t>()+(uint64_t{1}<<32);
        RejectLeaseStore(settings, Json::array({invalid}), "out-of-range persisted address cannot alias a usable address");
        invalid=strict;invalid["Expires"]=-1;
        RejectLeaseStore(settings, Json::array({invalid}), "negative expiry rejected");
        invalid=strict;invalid["Expires"]=static_cast<double>(now+500);
        RejectLeaseStore(settings, Json::array({invalid}), "floating expiry rejected even if integral");
        invalid=strict;invalid["Mac"]="011122334455";
        RejectLeaseStore(settings, Json::array({invalid}), "multicast lease identity rejected");
        invalid=strict;invalid["Mac"]="000000000000";
        RejectLeaseStore(settings, Json::array({invalid}), "zero lease identity rejected");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bogus")}), "unknown lease state rejected");
        // Advertise the new duration without forgetting an outstanding claim.
        constexpr uint64_t historicalExpiry = now + 604800;
        auto historical = Json::array({Lease("021122334455", "192.168.50.100", historicalExpiry, "bound")});
        auto afterReconfiguration = Handle(settings, Request(1), historical, now);
        Check(Read32(afterReconfiguration.Bytes, 16) == 0xc0a83265 &&
            afterReconfiguration.Leases.size() == 2 && afterReconfiguration.Leases[0] == historical[0],
            "a historical lease at the maximum duration is preserved and its address is not reassigned");
        auto rediscover = Handle(settings, Request(1, "021122334455"), historical, now);
        Check(ReplyType(rediscover.Bytes) == 2 && Read32(rediscover.Bytes, 16) == 0xc0a83264 &&
            rediscover.Leases == historical,
            "rediscover reoffers a bound address without shortening the persisted lease");
        auto reloaded = Json::parse(rediscover.Leases.dump());
        auto afterOfferTimeout = Handle(settings, Request(1), reloaded, now + 61);
        Check(ReplyType(afterOfferTimeout.Bytes) == 2 && Read32(afterOfferTimeout.Bytes, 16) == 0xc0a83265,
            "bound address remains unavailable to another client after the ordinary offer timeout");
        auto renewed = Handle(settings, Request(3, "021122334455", 1, 0xc0a83264), historical, now);
        Check(ReplyType(renewed.Bytes) == 5 && renewed.Leases.size() == 1 &&
            renewed.Leases[0].at("State") == "bound" &&
            renewed.Leases[0].at("Expires") == historicalExpiry &&
            ReplyOption(renewed.Bytes, 51) == IpBytes(settings.LeaseSeconds),
            "shorter renewal advertises the configured duration but retains the outstanding expiry");

        // Discard the ACK to model loss. Only its persisted state survives.
        auto persisted = Json::parse(renewed.Leases.dump());
        auto nextClient = Handle(settings, Request(1), persisted, now + settings.LeaseSeconds + 1);
        Check(ReplyType(nextClient.Bytes) == 2 && Read32(nextClient.Bytes, 16) == 0xc0a83265,
            "lost shorter renewal ACK cannot make an outstanding address reusable after restart");
        auto atExpiry = Handle(settings, Request(1), persisted, historicalExpiry);
        Check(ReplyType(atExpiry.Bytes) == 2 && Read32(atExpiry.Bytes, 16) == 0xc0a83264,
            "the address can be offered once the original entitlement ends");
        auto explicitlyReleased = Handle(settings, Request(7, "021122334455", 1, 0xc0a83264), persisted, now + 2);
        Check(explicitlyReleased.Bytes.empty() && explicitlyReleased.Leases.empty(),
            "the matching release can still end a retained entitlement early");

        auto earlierExpiry = Json::array({Lease("021122334455", "192.168.50.100", now + 100, "bound")});
        auto extended = Handle(settings, Request(3, "021122334455", 1, 0xc0a83264), earlierExpiry, now);
        Check(ReplyType(extended.Bytes) == 5 && extended.Leases[0].at("Expires") == now + settings.LeaseSeconds,
            "a longer renewal advances the persisted expiry");

        auto offeredConflict = rediscover;
        QuarantineOfferConflict(offeredConflict, 0xc0a83264, now + settings.LeaseSeconds);
        Check(offeredConflict.Bytes.empty() && offeredConflict.Leases[0].at("State") == "declined" &&
            offeredConflict.Leases[0].at("Expires") == historicalExpiry,
            "host-side conflict suppresses a reoffer and cannot shorten its bound quarantine");
        auto blockedByConflict = Handle(settings, Request(1), Json::parse(offeredConflict.Leases.dump()), now + settings.LeaseSeconds + 1);
        Check(ReplyType(blockedByConflict.Bytes) == 2 && Read32(blockedByConflict.Bytes, 16) == 0xc0a83265,
            "a persisted conflict quarantine retains the original expiry after restart");
        auto newConflict = offer;
        QuarantineOfferConflict(newConflict, 0xc0a83264, now + settings.LeaseSeconds);
        Check(newConflict.Bytes.empty() && newConflict.Leases[0].at("State") == "declined" &&
            newConflict.Leases[0].at("Expires") == now + settings.LeaseSeconds,
            "host conflict still extends a fresh offer to the configured quarantine");
        auto missingConflict = offer;
        Check(Throws([&] { QuarantineOfferConflict(missingConflict, 0xc0a83265, now + settings.LeaseSeconds); }) &&
            missingConflict.Leases == offer.Leases, "unknown conflicting address cannot change another lease");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.50.100", historicalExpiry + 1, "bound")}),
            "lease beyond the protocol maximum duration rejected");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.51.100", now + 500, "bound")}), "lease outside subnet rejected");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.50.1", now + 500, "bound")}), "gateway lease rejected");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bound"),
            Lease("021122334456", "192.168.50.100", now + 500, "bound")}), "conflicting lease addresses rejected");
        RejectLeaseStore(settings, Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bound"),
            Lease("021122334455", "192.168.50.101", now + 500, "bound")}), "duplicate active MAC lease rejected");
        auto reservedScope = Base(); reservedScope["Reservations"] = Json::array({Reservation("001122334455", "192.168.50.102")});
        RejectLeaseStore(Settings::Parse(reservedScope), Json::array({Lease("021122334455", "192.168.50.102", now + 500, "bound")}),
            "foreign reservation lease rejected");
        auto excludedScope = Base(); excludedScope["Exclusions"] = Json::array({Exclusion("192.168.50.100", "192.168.50.100")});
        RejectLeaseStore(Settings::Parse(excludedScope), Json::array({Lease("021122334455", "192.168.50.100", now + 500, "bound")}),
            "lease in excluded range rejected");
    }
}

int main()
{
    TestSettings();
    TestDhcp();
    std::cout << "HostNatDhcp pure helper tests: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
