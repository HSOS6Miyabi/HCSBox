// c++ -std=c++17 -Wall -Wextra -Werror -I<path to nlohmann> Tests/GuestIPv4NextReloadUi.Tests.cpp -o test
#include "../NanaBox/GuestIPv4NextReloadUi.h"
#include <nlohmann/json.hpp>
#include <cassert>

using namespace NanaBox::GuestIPv4NextReloadUi;
using Json = nlohmann::json;

template<class Action> void Reject(Action action)
{
    try { action(); }
    catch (std::invalid_argument const&) { return; }
    assert(false);
}

int main()
{
    std::string mac = "00155d123456", revision(64,'a');
    assert(Index(Json{{"InterfaceIndex",5}}) == 5);
    for (auto const& bad : {Json(0),Json(-1),Json(2147483648u),Json(true),Json(5.0),Json("5"),Json(nullptr)})
        assert(Index(Json{{"InterfaceIndex",bad}}) == 0);
    assert(Index(Json::object()) == 0); // Windows/older Linux cannot open persistent controls.
    Json inspect={{"AdapterMac",mac},{"InterfaceIndex",5},{"Backend","SystemdNetworkd"},{"Revision",revision},
        {"RuntimeChanged",false},{"OwnedSelectedProfile",true},{"SaveForNextReload",true}};
    assert(RequireReceipt(inspect,mac,5,false) == revision);
    Reject([&]{ (void)RequireReceipt(inspect,mac,6,false); });
    Reject([&]{ (void)RequireReceipt(inspect,"02155d123456",5,false); });
    Reject([&]{ (void)RequireReceipt(inspect,mac,5,true); });
    inspect.erase("OwnedSelectedProfile");
    Reject([&]{ (void)RequireReceipt(inspect,mac,5,false); });

    assert(ReadSetupBlocker(inspect,mac,5) == SetupBlocker::None);
    Json readiness={{"AdapterMac",mac},{"InterfaceIndex",5},{"Backend","SystemdNetworkd"},
        {"RuntimeChanged",false},{"OwnedSelectedProfile",false},{"SaveForNextReload",false},{"ProvisioningAvailable",false},
        {"SetupReadiness",{{"Reason","UnmanagedByNetworkdOnly"},{"CandidateProfile","Missing"},{"NetworkdState","unmanaged"}}}};
    assert(ReadSetupBlocker(readiness,mac,5) == SetupBlocker::UnmanagedByNetworkd);
    Reject([&]{ (void)RequireReceipt(readiness,mac,5,false); });
    Reject([&]{ (void)ReadSetupBlocker(readiness,mac,6); });
    readiness["Revision"]=revision;
    Reject([&]{ (void)ReadSetupBlocker(readiness,mac,5); }); // Negative receipt cannot carry authority.
    readiness.erase("Revision");
    readiness["ProvisioningAvailable"]=true;
    Reject([&]{ (void)ReadSetupBlocker(readiness,mac,5); });
    readiness["ProvisioningAvailable"]=false;
    readiness["SetupReadiness"]["Reason"]="UnknownClaim";
    Reject([&]{ (void)ReadSetupBlocker(readiness,mac,5); });

    Json saved={{"AdapterMac",mac},{"InterfaceIndex",5},{"Backend","SystemdNetworkd"},{"Revision",revision},
        {"RuntimeChanged",false},{"Saved",true},{"Timing","NextReload"},{"EffectiveConfigurationVerified",false}};
    assert(RequireReceipt(saved,mac,5,true) == revision);
    saved["EffectiveConfigurationVerified"] = true;
    Reject([&]{ (void)RequireReceipt(saved,mac,5,true); });
    saved["EffectiveConfigurationVerified"] = false;
    saved["RuntimeChanged"] = true;
    Reject([&]{ (void)RequireReceipt(saved,mac,5,true); });

    auto dhcp = SaveSettings<Json>(mac,5,revision,false,"invalid draft","no","ignored","ignored");
    assert(dhcp.size() == 7 && dhcp.at("Mode") == "Dhcp" && !dhcp.contains("AllowNonPersistent"));
    auto stat = [&](std::string address, std::string prefix, std::string gateway, std::string dns)
    { return SaveSettings<Json>(mac,5,revision,true,address,prefix,gateway,dns); };
    auto settings = stat("192.0.2.10","24","192.0.2.1","192.0.2.53, 1.1.1.1");
    assert(settings.size() == 11 && settings.at("Mode") == "Static" && settings.at("PrefixLength") == 24 &&
        settings.at("DnsServers").size() == 2 && settings.at("ExpectedRevision") == revision);
    Reject([&]{ (void)stat("192.0.2.10","24x","",""); });
    Reject([&]{ (void)stat("192.0.2.10","0","",""); });
    Reject([&]{ (void)stat("192.0.2.0","24","",""); });
    Reject([&]{ (void)stat("192.0.2.10","24","192.0.3.1",""); });
    Reject([&]{ (void)stat("192.0.2.10","24","","192.0.2.53 192.0.2.53"); });
    Reject([&]{ (void)stat("192.0.2.10","24","","169.254.1.1"); });
    Reject([&]{ (void)SaveSettings<Json>(mac,5,"not a receipt",false,"","","",""); });
}
