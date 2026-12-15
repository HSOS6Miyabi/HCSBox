// c++ -std=c++17 -Wall -Wextra -Werror -I<path to nlohmann> Tests/GuestIPv4ObservationUi.Tests.cpp -o test
#include "../NanaBox/GuestIPv4NextReloadUi.h"
#include <nlohmann/json.hpp>
#include <cassert>

using namespace NanaBox::GuestIPv4NextReloadUi;
using Json = nlohmann::json;

int main()
{
    std::string mac = "00155d123456", revision(64,'a');
    Json receipt={{"AdapterMac",mac},{"InterfaceIndex",5},{"Backend","SystemdNetworkd"},{"Revision",revision},
        {"RuntimeChanged",false},{"OwnedSelectedProfile",true},{"SaveForNextReload",true}};
    auto read = [&](Json const& r) {
        try { (void)RequireReceipt(r,mac,5,false); }
        catch (std::invalid_argument const&) { return Observation{}; }
        return ReadObservation(r);
    };
    assert(read(receipt).Kind == ObservationKind::Unverified);
    Json fixed={{"PersistedMode","Static"},{"Status","StaticMatchesNetworkdObservation"},
        {"AddressEvidence","Matches"},{"DefaultRouteEvidence","Matches"},{"DnsEvidence","Matches"},
        {"DhcpAddressObserved",false},{"RuntimeChanged",false},{"NetworkdObservationOnly",true}};
    receipt["ObservedIPv4"] = fixed;
    assert(read(receipt).Kind == ObservationKind::StaticMatches);
    auto altered = receipt;
    altered["AdapterMac"] = "02155d123456";
    assert(read(altered).Kind == ObservationKind::Unverified);
    altered=receipt; altered["InterfaceIndex"] = 6;
    assert(read(altered).Kind == ObservationKind::Unverified);
    altered=receipt; altered["Revision"] = "bad";
    assert(read(altered).Kind == ObservationKind::Unverified);
    auto& observed = receipt["ObservedIPv4"];
    observed["DnsEvidence"] = "Unavailable";
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed = fixed; observed["RuntimeChanged"] = true;
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed = fixed; observed["DhcpAddressObserved"] = true;
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed = fixed; observed["InterfaceIndex"] = 6;
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed = fixed; observed["Status"] = "Differs";
    observed["DefaultRouteEvidence"] = "Differs";
    auto differs = read(receipt);
    assert(differs.Kind == ObservationKind::StaticDiffers && differs.RouteDiffers && !differs.AddressDiffers && !differs.DnsDiffers);

    observed={{"PersistedMode","Dhcp"},{"Status","DhcpAddressObserved"},{"AddressEvidence","DhcpAddressObserved"},
        {"DefaultRouteEvidence","Unavailable"},{"DnsEvidence","Unavailable"},{"DhcpAddressObserved",true},
        {"RuntimeChanged",false},{"NetworkdObservationOnly",true}};
    assert(read(receipt).Kind == ObservationKind::DhcpAddressObserved);
    observed["DhcpAddressObserved"] = false;
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed["DhcpAddressObserved"] = "true";
    assert(read(receipt).Kind == ObservationKind::Unverified);
    observed = nullptr;
    assert(read(receipt).Kind == ObservationKind::Unverified);
}
