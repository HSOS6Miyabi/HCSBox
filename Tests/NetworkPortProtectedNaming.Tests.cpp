// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "NetworkPortCimSettings.h"

#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Value, std::string_view Name)
    {
        ++Checks;
        if (!Value) { ++Failures; std::cerr << "FAIL " << Name << '\n'; }
    }

    bool Rejects(nlohmann::json const& Value)
    {
        try { (void)NanaBox::ToNetworkPortSettings(Value); }
        catch (std::exception const&) { return true; }
        return false;
    }
}

int main()
{
    using namespace NanaBox;
    auto Legacy = ToNetworkPortSettings(nlohmann::json::object());
    Check(!Legacy.ProtectedNetwork.has_value() && !Legacy.GuestDeviceNaming.has_value(),
        "legacy PortSettings leaves optional flags unspecified");
    Check(!FromNetworkPortSettings(Legacy).contains("ProtectedNetwork") &&
        !FromNetworkPortSettings(Legacy).contains("GuestDeviceNaming"),
        "legacy serialization omits new optional flags");

    auto Explicit = ToNetworkPortSettings({{"ProtectedNetwork", true}, {"GuestDeviceNaming", false}});
    Check(Explicit.ProtectedNetwork == true && Explicit.GuestDeviceNaming == false,
        "optional true and explicit false parse distinctly");
    auto Serialized = FromNetworkPortSettings(Explicit);
    Check(Serialized.value("ProtectedNetwork", false) && Serialized.contains("GuestDeviceNaming") &&
        !Serialized.at("GuestDeviceNaming").get<bool>(),
        "serialization preserves false as an explicit optional setting");
    auto RoundTrip = ToNetworkPortSettings(Serialized);
    Check(RoundTrip.ProtectedNetwork == Explicit.ProtectedNetwork &&
        RoundTrip.GuestDeviceNaming == Explicit.GuestDeviceNaming,
        "new optional flags round trip");
    Check(SameNetworkPortSettings(Explicit, RoundTrip), "same-settings includes optional flags");

    Check(Rejects({{"ProtectedNetwork", "true"}}), "ProtectedNetwork rejects string instead of Boolean");
    Check(Rejects({{"ProtectedNetwork", 1}}), "ProtectedNetwork rejects integer instead of Boolean");
    Check(Rejects({{"ProtectedNetwork", nullptr}}), "ProtectedNetwork rejects null instead of Boolean");
    Check(Rejects({{"GuestDeviceNaming", "On"}}), "GuestDeviceNaming rejects string instead of Boolean");
    Check(Rejects({{"GuestDeviceNaming", 0}}), "GuestDeviceNaming rejects integer instead of Boolean");
    Check(Rejects({{"GuestDeviceNaming", nullptr}}), "GuestDeviceNaming rejects null instead of Boolean");

    bool ProtectedRejected = false;
    Explicit = NetworkPortConfiguration{};
    Explicit.ProtectedNetwork = false;
    try { (void)ToNetworkPortCimSettings(Explicit); } catch (std::invalid_argument const&) { ProtectedRejected = true; }
    Check(ProtectedRejected, "explicit ProtectedNetwork false rejects unsupported owned-HCN converter");
    bool NamingRejected = false;
    Explicit = NetworkPortConfiguration{};
    Explicit.GuestDeviceNaming = true;
    try { (void)ToNetworkPortCimSettings(Explicit); } catch (std::invalid_argument const&) { NamingRejected = true; }
    Check(NamingRejected, "explicit GuestDeviceNaming true rejects unsupported owned-HCN converter");
    bool BothRejected = false;
    Explicit.ProtectedNetwork = true;
    try { (void)ToNetworkPortCimSettings(Explicit); } catch (std::invalid_argument const&) { BothRejected = true; }
    Check(BothRejected, "converter rejects both explicit VMMS-only flags");

    std::cout << Checks << " checks; " << Failures << " failures.\n";
    return Failures ? 1 : 0;
}
