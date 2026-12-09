// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Exercises the production configuration parser and serializer for dynamic memory.
#include "../NanaBox/NanaBox.Configuration.Parser.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    using nlohmann::json;
    int Cases = 0;
    int Failures = 0;

    void Check(bool Condition, std::string const& Label)
    {
        ++Cases;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Label << '\n';
    }

    template<class Callback>
    bool Rejects(Callback&& Action)
    {
        try { Action(); }
        catch (std::exception const&) { return true; }
        return false;
    }

    json BaseConfiguration()
    {
        // Match a persisted configuration: the positive MemorySize is parsed from JSON text.
        return json::parse(R"({"Version":8,"HcsIdentity":null,"GuestType":"Linux","Name":"dynamic-memory-test","ProcessorCount":2,"MemorySize":1024})");
    }

    void TestEnabledConfigurationRoundTrips()
    {
        auto Input = BaseConfiguration();
        Input["DynamicMemory"] = {
            {"Enabled", true}, {"MinimumMiB", 512}, {"MaximumMiB", 8192},
            {"BufferPercent", 35}, {"AdjustmentIntervalSeconds", 17}
        };

        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        auto const& Policy = Parsed.DynamicMemory;
        Check(Policy.Enabled && Policy.MinimumMiB == 512 && Policy.MaximumMiB == 8192 &&
            Policy.BufferPercent == 35 && Policy.AdjustmentIntervalSeconds == 17,
            "enabled policy parses signed-positive fields into exact values");

        auto Saved = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Saved.at("DynamicMemory") == Input.at("DynamicMemory"),
            "all dynamic-memory settings serialize with their values");
        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Saved);
        Check(NanaBox::FromVirtualMachineConfiguration(Reparsed) == Saved,
            "configuration remains stable across a second parser round trip");

        auto TypedSignedMemory = BaseConfiguration();
        TypedSignedMemory["MemorySize"] = std::int64_t{1024};
        TypedSignedMemory["DynamicMemory"] = Input.at("DynamicMemory");
        auto SignedParsed = NanaBox::ToVirtualMachineConfiguration(TypedSignedMemory);
        Check(SignedParsed.MemorySize == 1024 && SignedParsed.DynamicMemory.Enabled,
            "enabled policy accepts nonnegative signed MemorySize from typed JSON callers");
    }

    void TestDefaultsAndInclusiveBounds()
    {
        auto EmptyPolicy = BaseConfiguration();
        EmptyPolicy["DynamicMemory"] = json::object();
        auto Defaults = NanaBox::ToVirtualMachineConfiguration(EmptyPolicy);
        Check(!Defaults.DynamicMemory.Enabled && Defaults.DynamicMemory.MinimumMiB == 512 &&
            Defaults.DynamicMemory.MaximumMiB == 8192 && Defaults.DynamicMemory.BufferPercent == 20 &&
            Defaults.DynamicMemory.AdjustmentIntervalSeconds == 10,
            "omitted policy fields use the configuration defaults");
        Check(!NanaBox::FromVirtualMachineConfiguration(Defaults).contains("DynamicMemory"),
            "default disabled policy does not add redundant serialized fields");

        auto Lower = BaseConfiguration();
        Lower["MemorySize"] = std::uint64_t{32};
        Lower["DynamicMemory"] = {{"Enabled", true}, {"MinimumMiB", 32},
            {"MaximumMiB", 16777216}, {"BufferPercent", 5}, {"AdjustmentIntervalSeconds", 5}};
        auto LowerParsed = NanaBox::ToVirtualMachineConfiguration(Lower);
        Check(LowerParsed.DynamicMemory.Validate(32) ==
            NanaBox::DynamicMemoryConfiguration::ValidationError::None,
            "minimum memory, buffer, and interval accept their inclusive lower bounds");

        auto Upper = BaseConfiguration();
        Upper["MemorySize"] = std::uint64_t{16777216};
        Upper["DynamicMemory"] = {{"Enabled", true}, {"MinimumMiB", 32},
            {"MaximumMiB", 16777216}, {"BufferPercent", 200}, {"AdjustmentIntervalSeconds", 300}};
        auto UpperParsed = NanaBox::ToVirtualMachineConfiguration(Upper);
        Check(UpperParsed.DynamicMemory.Validate(16777216) ==
            NanaBox::DynamicMemoryConfiguration::ValidationError::None,
            "maximum memory, buffer, and interval accept their inclusive upper bounds");
    }

    void TestStrictValidation()
    {
        auto MustRejectPolicy = [](json Policy, char const* Label)
        {
            auto Input = BaseConfiguration();
            Input["DynamicMemory"] = std::move(Policy);
            Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(Input); }), Label);
        };

        MustRejectPolicy({{"Enabled", true}, {"MinimumMiB", 31}}, "rejects minimum below supported range");
        MustRejectPolicy({{"Enabled", true}, {"MinimumMiB", 16777217}}, "rejects minimum above supported range");
        MustRejectPolicy({{"Enabled", true}, {"MinimumMiB", 2048}, {"MaximumMiB", 1024}}, "rejects maximum below minimum");
        MustRejectPolicy({{"Enabled", true}, {"BufferPercent", 4}}, "rejects buffer below supported range");
        MustRejectPolicy({{"Enabled", true}, {"BufferPercent", 201}}, "rejects buffer above supported range");
        MustRejectPolicy({{"Enabled", true}, {"AdjustmentIntervalSeconds", 4}}, "rejects interval below supported range");
        MustRejectPolicy({{"Enabled", true}, {"AdjustmentIntervalSeconds", 301}}, "rejects interval above supported range");
        MustRejectPolicy({{"Enabled", true}, {"MinimumMiB", 2048}}, "rejects startup memory below minimum");
        MustRejectPolicy({{"Enabled", 1}}, "rejects non-boolean Enabled values");
        MustRejectPolicy({{"MinimumMiB", -1}}, "rejects negative integer settings");
        MustRejectPolicy({{"MinimumMiB", 1.5}}, "rejects fractional settings");
        MustRejectPolicy({{"MaximumMiB", (std::numeric_limits<std::uint64_t>::max)()}}, "rejects integers outside the supported range");
        MustRejectPolicy({{"Unknown", 1}}, "rejects unknown policy settings");

        auto MissingMemory = BaseConfiguration();
        MissingMemory.erase("MemorySize");
        MissingMemory["DynamicMemory"] = {{"Enabled", true}};
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(MissingMemory); }),
            "enabled policy requires startup memory");

        auto WrongShape = BaseConfiguration();
        WrongShape["DynamicMemory"] = json::array();
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(WrongShape); }),
            "rejects non-object DynamicMemory values");

        auto OddSingleton = BaseConfiguration();
        OddSingleton["MemorySize"] = std::uint64_t{633};
        OddSingleton["DynamicMemory"] = {{"Enabled", true}, {"MinimumMiB", 633}, {"MaximumMiB", 633}};
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(OddSingleton); }),
            "rejects an enabled odd singleton range with no valid 2 MiB target");

        auto AdjacentOddBounds = BaseConfiguration();
        AdjacentOddBounds["MemorySize"] = std::uint64_t{634};
        AdjacentOddBounds["DynamicMemory"] = {{"Enabled", true}, {"MinimumMiB", 633}, {"MaximumMiB", 635}};
        auto AdjacentParsed = NanaBox::ToVirtualMachineConfiguration(AdjacentOddBounds);
        Check(AdjacentParsed.DynamicMemory.Validate(634) ==
            NanaBox::DynamicMemoryConfiguration::ValidationError::None,
            "accepts adjacent odd bounds that contain an even 2 MiB target");

        auto OddStartup = BaseConfiguration();
        OddStartup["MemorySize"] = std::uint64_t{633};
        OddStartup["DynamicMemory"] = {{"Enabled", true}, {"MinimumMiB", 512}, {"MaximumMiB", 1024}};
        auto OddStartupParsed = NanaBox::ToVirtualMachineConfiguration(OddStartup);
        Check(OddStartupParsed.DynamicMemory.Validate(633) ==
            NanaBox::DynamicMemoryConfiguration::ValidationError::None,
            "accepts an odd startup allocation inside a range with valid even targets");

        auto DisabledOddSingleton = BaseConfiguration();
        DisabledOddSingleton["MemorySize"] = std::uint64_t{633};
        DisabledOddSingleton["DynamicMemory"] = {{"Enabled", false}, {"MinimumMiB", 633}, {"MaximumMiB", 633}};
        auto DisabledParsed = NanaBox::ToVirtualMachineConfiguration(DisabledOddSingleton);
        auto DisabledSaved = NanaBox::FromVirtualMachineConfiguration(DisabledParsed);
        Check(!DisabledParsed.DynamicMemory.Enabled && DisabledSaved.at("DynamicMemory").at("MinimumMiB") == 633 &&
            DisabledSaved.at("DynamicMemory").at("MaximumMiB") == 633,
            "disabled odd singleton bounds remain accepted and round-trip unchanged");
    }

    void TestAutoMemoryReclaim()
    {
        auto Omitted = BaseConfiguration();
        auto Default = NanaBox::ToVirtualMachineConfiguration(Omitted);
        Check(Default.AutoMemoryReclaim == NanaBox::AutoMemoryReclaimMode::Disabled,
            "omitted AutoMemoryReclaim defaults to Disabled");
        auto DefaultSaved = NanaBox::FromVirtualMachineConfiguration(Default);
        Check(!DefaultSaved.contains("AutoMemoryReclaim"),
            "default Disabled mode is omitted from serialized configuration");
        Check(NanaBox::FromVirtualMachineConfiguration(NanaBox::ToVirtualMachineConfiguration(DefaultSaved)) == DefaultSaved,
            "omitted Disabled mode remains stable across parser roundtrip");

        auto Enabled = BaseConfiguration();
        Enabled["AutoMemoryReclaim"] = "DropCache";
        auto EnabledParsed = NanaBox::ToVirtualMachineConfiguration(Enabled);
        Check(EnabledParsed.AutoMemoryReclaim == NanaBox::AutoMemoryReclaimMode::DropCache,
            "DropCache parses to enabled enum value");
        auto EnabledSaved = NanaBox::FromVirtualMachineConfiguration(EnabledParsed);
        Check(EnabledSaved.at("AutoMemoryReclaim") == "DropCache",
            "DropCache serializes by exact string");
        Check(NanaBox::FromVirtualMachineConfiguration(NanaBox::ToVirtualMachineConfiguration(EnabledSaved)) == EnabledSaved,
            "DropCache remains stable across parser roundtrip");

        auto Disabled = BaseConfiguration();
        Disabled["AutoMemoryReclaim"] = "Disabled";
        Check(NanaBox::ToVirtualMachineConfiguration(Disabled).AutoMemoryReclaim == NanaBox::AutoMemoryReclaimMode::Disabled,
            "explicit Disabled string parses");
        auto WrongType = BaseConfiguration();
        WrongType["AutoMemoryReclaim"] = true;
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(WrongType); }),
            "rejects boolean mode");
        auto NullMode = BaseConfiguration();
        NullMode["AutoMemoryReclaim"] = nullptr;
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(NullMode); }),
            "rejects null mode");
        auto UnknownMode = BaseConfiguration();
        UnknownMode["AutoMemoryReclaim"] = "FreePages";
        Check(Rejects([&] { (void)NanaBox::ToVirtualMachineConfiguration(UnknownMode); }),
            "rejects unknown mode string");
    }
}

int main()
{
    TestEnabledConfigurationRoundTrips();
    TestDefaultsAndInclusiveBounds();
    TestStrictValidation();
    TestAutoMemoryReclaim();
    std::cout << Cases << " dynamic-memory configuration checks; " << Failures << " failed\n";
    return Failures ? 1 : 0;
}
