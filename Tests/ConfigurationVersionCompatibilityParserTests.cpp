// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Standalone fixture for the production NanaBox.Configuration.Parser entrypoints.
#include "../NanaBox/NanaBox.Configuration.Parser.h"

#include <cstdint>
#include <iostream>
#include <string>

namespace
{
    using nlohmann::json;
    int Failures = 0;
    int Cases = 0;

    void Check(bool Condition, std::string const& Label)
    {
        ++Cases;
        if (!Condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << Label << '\n';
        }
    }

    json MinimalConfiguration(std::uint32_t Version)
    {
        auto Result = json::parse(R"({"GuestType":"Linux","Name":"CompatibilityFixture","ProcessorCount":1,"MemorySize":512})");
        Result["Version"] = Version;
        return Result;
    }

    void TestVersionsOneThroughSevenDoNotUpgradeWithoutV8Features()
    {
        for (std::uint32_t Version = 1; Version <= 7; ++Version)
        {
            auto Input = MinimalConfiguration(Version);
            if (Version == 6)
                Input["HcsIdentity"] = {{"NamespaceId", ""}, {"KernelId", "12345678-1234-1234-1234-123456789abc"}};
            else if (Version >= 7)
                Input["HcsIdentity"] = nullptr;
            Input["NetworkAdapters"] = json::array({json{{"Connected", false}}});
            auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
            auto Saved = NanaBox::FromVirtualMachineConfiguration(Parsed);
            Check(Parsed.Version == Version && Saved.at("Version") == Version,
                "parser preserves no-feature configuration version " + std::to_string(Version));
            Check(!Saved.at("NetworkAdapters").at(0).contains("RetainDisconnectedDevice") &&
                !Saved.at("NetworkAdapters").at(0).contains("HcsOptions") &&
                !Saved.contains("VirtioSerialPorts") && !Saved.contains("VirtualPMem"),
                "version " + std::to_string(Version) + " does not invent optional feature defaults");
        }
    }

    void TestVersionSevenRetainDisconnectedAndTypedHcsOptionsRoundTrip()
    {
        auto Input = MinimalConfiguration(7);
        // Version 7 persists the explicit choice of the legacy global namespace.
        Input["HcsIdentity"] = nullptr;
        Input["NetworkAdapters"] = json::array({json{
            {"Connected", false},
            {"RetainDisconnectedDevice", true},
            {"HcsOptions", {
                {"InstanceId", "01234567-89ab-cdef-0123-456789abcdef"},
                {"DisableInterruptBatching", true},
                {"IovOffloadWeight", 4294967295u},
                {"IovQueuePairsRequested", 7u},
                {"IovInterruptModeration", "Adaptive"}
            }}
        }});

        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Parsed.Version == 7 && Parsed.NetworkAdapters.size() == 1,
            "v7 fixture loads through the production parser");
        Check(Parsed.NetworkAdapters[0].RetainDisconnectedDevice,
            "v7 RetainDisconnectedDevice is loaded");
        auto const& Options = Parsed.NetworkAdapters[0].HcsOptions;
        Check(Options.Configured && Options.InstanceId == "01234567-89ab-cdef-0123-456789abcdef" &&
            Options.DisableInterruptBatching && Options.IovOffloadWeight == 4294967295u &&
            Options.IovQueuePairsRequested == 7u && Options.IovInterruptModeration == "Adaptive",
            "typed HCS network options load with their exact values");

        auto Saved = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Saved.at("Version") == 7 &&
            Saved.at("NetworkAdapters").at(0).at("RetainDisconnectedDevice") == true,
            "v7 RetainDisconnectedDevice survives production serialization");
        Check(Saved.at("NetworkAdapters").at(0).at("HcsOptions") == Input.at("NetworkAdapters").at(0).at("HcsOptions"),
            "typed HCS options survive production serialization");
        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Saved);
        Check(NanaBox::FromVirtualMachineConfiguration(Reparsed) == Saved,
            "v7 adapter options remain stable across a second parser round-trip");
    }

    void TestUnknownExpertHcsFieldsSurviveConfigLoadAndSave()
    {
        auto Input = MinimalConfiguration(4);
        Input["AdditionalHcsSettings"] = {
            {"Chipset", {{"UseUtc", true}, {"VendorExtension", {{"Mode", "preserve-me"}, {"Flags", json::array({1, 3, 5})}}}}},
            {"FutureRootOption", {{"Enabled", true}, {"Value", 19}}}
        };
        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        auto Saved = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Saved.at("AdditionalHcsSettings") == Input.at("AdditionalHcsSettings"),
            "unknown nested AdditionalHcsSettings fields survive production parser load/save");
    }

    void TestVersionEightAcceptsExplicitGlobalAndScopedIdentities()
    {
        auto Global = MinimalConfiguration(8);
        Global["HcsIdentity"] = nullptr;
        auto ParsedGlobal = NanaBox::ToVirtualMachineConfiguration(Global);
        auto SavedGlobal = NanaBox::FromVirtualMachineConfiguration(ParsedGlobal);
        Check(SavedGlobal.at("Version") == 8 && SavedGlobal.contains("HcsIdentity") &&
            SavedGlobal.at("HcsIdentity").is_null(),
            "v8 explicit null identity loads and saves as global scope");

        auto Scoped = MinimalConfiguration(8);
        Scoped["HcsIdentity"] = {{"NamespaceId", "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee"},
            {"KernelId", "12345678-1234-1234-1234-123456789abc"}};
        auto ParsedScoped = NanaBox::ToVirtualMachineConfiguration(Scoped);
        auto SavedScoped = NanaBox::FromVirtualMachineConfiguration(ParsedScoped);
        Check(SavedScoped.at("Version") == 8 && SavedScoped.at("HcsIdentity") == Scoped.at("HcsIdentity"),
            "v8 scoped namespace and persistent kernel identity load/save unchanged");
    }

    void TestV8VirtioSerialAndVirtualPMemCoexist()
    {
        auto PmemOnly = MinimalConfiguration(7);
        PmemOnly["HcsIdentity"] = nullptr;
        PmemOnly["VirtualPMem"] = {
            {"Devices", {{"0", {{"HostPath", R"(C:\fixture\pmem.vhdx)"}}}}}
        };
        auto ParsedPmemOnly = NanaBox::ToVirtualMachineConfiguration(PmemOnly);
        auto SavedPmemOnly = NanaBox::FromVirtualMachineConfiguration(ParsedPmemOnly);
        Check(ParsedPmemOnly.Version == 8 && SavedPmemOnly.at("Version") == 8 &&
            SavedPmemOnly.contains("VirtualPMem") && !SavedPmemOnly.contains("VirtioSerialPorts"),
            "VirtualPMem alone raises v7 config to v8 on native parse and save");

        auto VirtioOnly = MinimalConfiguration(7);
        VirtioOnly["HcsIdentity"] = nullptr;
        VirtioOnly["VirtioSerialPorts"] = json::array({json{
            {"PortId", 2u}, {"Name", "control"}, {"NamedPipe", R"(\\.\pipe\NanaBox.Control)"}
        }});
        auto ParsedVirtioOnly = NanaBox::ToVirtualMachineConfiguration(VirtioOnly);
        auto SavedVirtioOnly = NanaBox::FromVirtualMachineConfiguration(ParsedVirtioOnly);
        Check(ParsedVirtioOnly.Version == 8 && SavedVirtioOnly.at("Version") == 8 &&
            SavedVirtioOnly.contains("VirtioSerialPorts") && !SavedVirtioOnly.contains("VirtualPMem"),
            "VirtioSerial alone raises v7 config to v8 on native parse and save");

        auto Input = MinimalConfiguration(7);
        Input["HcsIdentity"] = nullptr;
        Input["VirtioSerialPorts"] = json::array({json{
            {"PortId", 2u}, {"Name", "control"}, {"NamedPipe", R"(\\.\pipe\NanaBox.Control)"},
            {"Description", "control channel"}
        }});
        Input["VirtualPMem"] = {
            {"Backing", "Virtual"},
            {"MaximumCount", 4},
            {"Devices", {{"0", {{"HostPath", R"(C:\fixture\pmem.vhdx)"}, {"ReadOnly", true}, {"ImageFormat", "Vhdx"}}}}}
        };

        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Parsed.Version == 8 && Parsed.VirtioSerialPorts.size() == 1 && Parsed.VirtualPMem.Configured,
            "both v8 device features load into one configuration");
        auto Saved = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Saved.at("Version") == 8 && Saved.at("HcsIdentity").is_null() &&
            Saved.at("VirtioSerialPorts").size() == 1 && Saved.contains("VirtualPMem"),
            "v8 serialization keeps explicit global identity and both device features");
        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Saved);
        Check(NanaBox::FromVirtualMachineConfiguration(Reparsed) == Saved,
            "coexisting v8 device fields are stable across production parser round-trip");
    }
}

int main()
{
    std::cerr << "TestVersionsOneThroughSevenDoNotUpgradeWithoutV8Features\n";
    TestVersionsOneThroughSevenDoNotUpgradeWithoutV8Features();
    std::cerr << "TestVersionSevenRetainDisconnectedAndTypedHcsOptionsRoundTrip\n";
    TestVersionSevenRetainDisconnectedAndTypedHcsOptionsRoundTrip();
    std::cerr << "TestUnknownExpertHcsFieldsSurviveConfigLoadAndSave\n";
    TestUnknownExpertHcsFieldsSurviveConfigLoadAndSave();
    std::cerr << "TestVersionEightAcceptsExplicitGlobalAndScopedIdentities\n";
    TestVersionEightAcceptsExplicitGlobalAndScopedIdentities();
    std::cerr << "TestV8VirtioSerialAndVirtualPMemCoexist\n";
    TestV8VirtioSerialAndVirtualPMemCoexist();
    std::cout << Cases << " configuration compatibility parser checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
