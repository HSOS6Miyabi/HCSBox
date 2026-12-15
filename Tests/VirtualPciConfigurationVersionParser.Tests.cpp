// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Standalone fixture for production NativeParser VM configuration entrypoints.
#include "../NanaBox/NanaBox.Configuration.Parser.h"

#include <cstdint>
#include <functional>
#include <iostream>
#include <string>

namespace
{
    using nlohmann::json;
    int Failures = 0;
    int Cases = 0;

    void Check(bool condition, std::string const& label)
    {
        ++Cases;
        if (!condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }

    void CheckRejected(std::string const& label, std::function<void()> const& operation)
    {
        bool rejected = false;
        try { operation(); }
        catch (...) { rejected = true; }
        Check(rejected, label);
    }

    json MinimalConfiguration(std::uint32_t version)
    {
        auto value = json::parse(
            R"({"GuestType":"Linux","Name":"VirtualPciVersionFixture","ProcessorCount":1,"MemorySize":512})");
        value["Version"] = version;
        return value;
    }

    json ConfiguredPci()
    {
        return {
            {"PciInstanceA", {
                {"Functions", json::array({
                    {{"DeviceInstancePath", R"(PCI\VEN_1234&DEV_5678\1&ABCDEF&0&00)"}, {"VirtualFunction", 0}}
                })},
                {"PropagateNumaAffinity", false}
            }}
        };
    }

    void TestVersionSevenFeatureUpgradesAndRoundTrips()
    {
        auto input = MinimalConfiguration(7);
        input["HcsIdentity"] = nullptr;
        input["VirtualPci"] = ConfiguredPci();
        auto parsed = NanaBox::ToVirtualMachineConfiguration(input);

        Check(parsed.Version == 8 && parsed.VirtualPci.Configured,
            "nonempty VirtualPci loaded from v7 promotes the model to v8");
        auto saved = NanaBox::FromVirtualMachineConfiguration(parsed);
        Check(saved.at("Version") == 8 && saved.at("HcsIdentity").is_null() &&
            saved.at("VirtualPci") == input.at("VirtualPci"),
            "v7-to-v8 save preserves global identity and typed PCI options");
        auto reparsed = NanaBox::ToVirtualMachineConfiguration(saved);
        Check(NanaBox::FromVirtualMachineConfiguration(reparsed) == saved,
            "VirtualPci v8 global configuration survives a second production parser round-trip");
    }

    void TestV8ScopedIdentityRoundTrip()
    {
        auto input = MinimalConfiguration(8);
        input["HcsIdentity"] = {
            {"NamespaceId", "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee"},
            {"KernelId", "12345678-1234-1234-1234-123456789abc"}
        };
        input["VirtualPci"] = ConfiguredPci();
        auto saved = NanaBox::FromVirtualMachineConfiguration(
            NanaBox::ToVirtualMachineConfiguration(input));
        Check(saved.at("Version") == 8 && saved.at("HcsIdentity") == input.at("HcsIdentity") &&
            saved.at("VirtualPci") == input.at("VirtualPci"),
            "v8 scoped identity and VirtualPci survive production parser load/save");
    }

    void TestIdentityIsRequiredAndFutureVersionRejected()
    {
        auto missingIdentity = MinimalConfiguration(8);
        missingIdentity["VirtualPci"] = ConfiguredPci();
        CheckRejected("v8 VirtualPci without explicit HcsIdentity is rejected", [&] {
            (void)NanaBox::ToVirtualMachineConfiguration(missingIdentity);
        });

        auto future = MinimalConfiguration(10);
        future["HcsIdentity"] = nullptr;
        future["VirtualPci"] = ConfiguredPci();
        CheckRejected("unsupported v10 VirtualPci configuration is rejected", [&] {
            (void)NanaBox::ToVirtualMachineConfiguration(future);
        });
    }
}

int main()
{
    TestVersionSevenFeatureUpgradesAndRoundTrips();
    TestV8ScopedIdentityRoundTrip();
    TestIdentityIsRequiredAndFutureVersionRejected();
    std::cout << Cases << " VirtualPci configuration parser checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
