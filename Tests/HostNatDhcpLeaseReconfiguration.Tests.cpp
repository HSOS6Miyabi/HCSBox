#include "../NanaBox/HostDhcpService.cpp"
#include "../NanaBox/HostDhcpProtocol.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>

using namespace NanaBox::HostNatDhcp;

namespace
{
    unsigned Failures{};
    void Check(bool condition, char const* name)
    {
        if (!condition) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    Json Base()
    {
        return Json{{"EnableNat", true}, {"EnableDhcp", true}, {"Network", "192.168.50.0"},
            {"PrefixLength", 24}, {"Gateway", "192.168.50.1"}, {"PoolStart", "192.168.50.100"},
            {"PoolEnd", "192.168.50.102"}, {"LeaseSeconds", 3600}, {"Dns", Json::array({"1.1.1.1"})},
            {"Exclusions", Json::array()}, {"Reservations", Json::array()}, {"Mappings", Json::array()}};
    }
    std::filesystem::path TempDirectory()
    {
        wchar_t path[MAX_PATH]{}; auto length = GetTempPathW(ARRAYSIZE(path), path);
        if (!length || length >= ARRAYSIZE(path)) throw std::runtime_error("GetTempPathW failed");
        auto result = std::wstring(path) + L"NanaBox-Dhcp-Lease-Reconfigure-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        if (!CreateDirectoryW(result.c_str(), nullptr)) winrt::throw_last_error();
        return result;
    }
    std::string Mac(uint64_t value)
    {
        char text[13]{}; sprintf_s(text, "%012llx", static_cast<unsigned long long>(value)); return text;
    }
    Json Lease(std::string mac, uint32_t address, uint64_t expires, char const* state)
    { return {{"Mac", std::move(mac)}, {"Address", address}, {"Expires", expires}, {"State", state}}; }
    std::vector<uint8_t> Discover(std::string const& mac)
    {
        std::vector<uint8_t> packet(240, 0); packet[0] = 1; packet[1] = 1; packet[2] = 6;
        for (size_t i = 0; i < 6; ++i)
        {
            auto digit = [](char c) -> uint8_t { return static_cast<uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
            packet[28 + i] = static_cast<uint8_t>((digit(mac[i * 2]) << 4) | digit(mac[i * 2 + 1]));
        }
        packet[236] = 0x63; packet[237] = 0x82; packet[238] = 0x53; packet[239] = 0x63;
        packet.insert(packet.end(), {53, 1, 1, 255}); return packet;
    }
    uint32_t Offered(Reply const& reply)
    { return reply.Bytes.empty() ? 0 : Read32(reply.Bytes, 16); }
    struct Fixture
    {
        std::filesystem::path Directory;
        std::string NetworkId = "11111111-1111-4111-8111-111111111111";
        std::string InterfaceGuid = "22222222-2222-4222-8222-222222222222";
        Fixture(Json const& previousSettings, Json const& leases)
        {
            Directory = TempDirectory();
            std::ofstream file(Directory / L"dhcp-leases.json", std::ios::binary);
            file << Json{{"Identity", {{"Version", 1}, {"NetworkId", NetworkId}, {"InterfaceGuid", InterfaceGuid},
                {"SettingsFingerprint", previousSettings.dump()}}}, {"Leases", leases}}.dump();
            if (!file) throw std::runtime_error("Cannot write isolated lease fixture");
        }
        ~Fixture() { std::error_code ignored; std::filesystem::remove_all(Directory, ignored); }
        Json Load(Json const& settings)
        {
            ServiceBinding binding{}; binding.NetworkId = NetworkId; binding.InterfaceGuid = InterfaceGuid;
            binding.ApprovalRevision = "33333333-3333-4333-8333-333333333333";
            binding.SettingsFingerprint = settings.dump(); binding.Configuration = Settings::Parse(settings);
            LeaseStore store(Directory, binding);
            return store.Load();
        }
    };
    uint64_t Now()
    { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }
    void TestReducedLeaseDuration()
    {
        auto oldSettings = Base(); auto nextSettings = Base(); nextSettings["LeaseSeconds"] = 60;
        auto expires = Now() + 1800;
        Fixture fixture(oldSettings, Json::array({Lease(Mac(0x021122334455), Address("192.168.50.100"), expires, "bound")}));
        auto leases = fixture.Load(nextSettings);
        Check(leases.size() == 1 && leases[0].at("Expires") == expires && leases[0].at("State") == "bound",
            "reducing lease duration preserves the existing bound lease expiry");
        auto reply = Handle(Settings::Parse(nextSettings), Discover(Mac(0x021122334456)), leases, Now());
        Check(Offered(reply) == Address("192.168.50.101") && reply.Leases[0].at("Expires") == expires,
            "a new client cannot take the still-bound address after the lease setting is shortened");
    }
    void TestOutOfPoolLeaseQuarantine()
    {
        auto oldSettings = Base(); auto nextSettings = Base(); nextSettings["PoolStart"] = "192.168.50.101";
        auto expires = Now() + 1200;
        Fixture fixture(oldSettings, Json::array({Lease(Mac(0x021122334455), Address("192.168.50.100"), expires, "bound")}));
        auto leases = fixture.Load(nextSettings);
        Check(leases.size() == 1 && leases[0].at("State") == "declined" && leases[0].at("Expires") == expires,
            "a live lease moved outside the edited pool is quarantined through its previous expiry");
        auto reply = Handle(Settings::Parse(nextSettings), Discover(Mac(0x021122334456)), leases, Now());
        Check(Offered(reply) != Address("192.168.50.100") && reply.Leases[0].at("State") == "declined",
            "a quarantined out-of-pool address is not reoffered");
    }
    void TestForeignReservationQuarantine()
    {
        auto oldSettings = Base(); auto nextSettings = Base();
        nextSettings["Reservations"] = Json::array({{{"Mac", Mac(0x021122334456)}, {"Address", "192.168.50.100"}}});
        auto expires = Now() + 1200;
        Fixture fixture(oldSettings, Json::array({Lease(Mac(0x021122334455), Address("192.168.50.100"), expires, "bound")}));
        auto leases = fixture.Load(nextSettings);
        Check(leases.size() == 1 && leases[0].at("State") == "declined" && leases[0].at("Expires") == expires,
            "a live lease conflicting with a new foreign reservation is quarantined");
        auto reply = Handle(Settings::Parse(nextSettings), Discover(Mac(0x021122334456)), leases, Now());
        Check(reply.Bytes.empty() && reply.Leases.size() == 1 && reply.Leases[0].at("State") == "declined" &&
            reply.Leases[0].at("Address") == Address("192.168.50.100"),
            "the new reservation owner receives no offer while the old lease still quarantines its address");
    }
    void TestMovedReservationQuarantine()
    {
        auto oldSettings = Base(); auto nextSettings = Base();
        auto mac = Mac(0x021122334455);
        oldSettings["Reservations"] = Json::array({{{"Mac", mac}, {"Address", "192.168.50.100"}}});
        nextSettings["Reservations"] = Json::array({{{"Mac", mac}, {"Address", "192.168.50.101"}}});
        auto expires = Now() + 1200;
        Fixture fixture(oldSettings, Json::array({Lease(mac, Address("192.168.50.100"), expires, "bound")}));
        auto leases = fixture.Load(nextSettings);
        Check(leases.size() == 1 && leases[0].at("State") == "declined" &&
            leases[0].at("Address") == Address("192.168.50.100") && leases[0].at("Expires") == expires,
            "moving a reservation quarantines the old leased address even when it remains inside the pool");
        auto reply = Handle(Settings::Parse(nextSettings), Discover(mac), leases, Now());
        Check(Offered(reply) == Address("192.168.50.101") && reply.Leases.size() == 2 &&
            reply.Leases[0].at("Address") == Address("192.168.50.100") && reply.Leases[0].at("State") == "declined",
            "a moved reservation serves its new address while preserving quarantine on the old one");
    }
}

int main()
{
    try
    {
        TestReducedLeaseDuration();
        TestOutOfPoolLeaseQuarantine();
        TestForeignReservationQuarantine();
        TestMovedReservationQuarantine();
    }
    catch (std::exception const& error) { ++Failures; std::cerr << "FATAL: " << error.what() << '\n'; }
    std::cout << "DHCP lease reconfiguration fixture: 8 assertions; " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
