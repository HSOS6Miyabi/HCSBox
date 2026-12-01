// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/NanaBox.Configuration.Parser.h"

#include <functional>
#include <iostream>
#include <stdexcept>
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

    void CheckRejected(std::string const& Label, std::function<void()> const& Operation)
    {
        bool Threw = false;
        try { Operation(); }
        catch (std::exception const&) { Threw = true; }
        Check(Threw, Label);
    }

    json MinimalConfiguration()
    {
        // Parse the fixture as a .7b file would be parsed, so nonnegative
        // integer tokens use the same unsigned JSON representation.
        return json::parse(R"({"Version":1,"GuestType":"Linux","Name":"ParserRoundTrip","ProcessorCount":1,"MemorySize":512})");
    }

    void TestLegacyDefaultsDoNotEmitPreferences()
    {
        auto Parsed = NanaBox::ToVirtualMachineConfiguration(MinimalConfiguration());
        Check(Parsed.Version == 1, "legacy configuration version remains one");
        Check(!Parsed.GuestFilesystemAccess.Enabled && Parsed.GuestFilesystemAccess.ReadOnly &&
            Parsed.GuestFilesystemAccess.Alias.empty() && Parsed.GuestFilesystemAccess.AuthorizedUserSids.empty(),
            "parser applies disabled and read-only defaults");
        auto Serialized = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Serialized.value("Version", 0u) == 1, "legacy version survives serialization");
        Check(!Serialized.contains("GuestFilesystemAccess"), "default preferences are omitted from legacy output");
    }

    void TestPreferencesSurviveNativeParserRoundTrip()
    {
        auto Input = MinimalConfiguration();
        Input["GuestFilesystemAccess"] = {
            {"Enabled", true},
            {"ReadOnly", false},
            {"Alias", "GuestFiles"},
            {"AuthorizedUserSids", json::array({
                "S-1-5-21-111-222-333-1001",
                "S-1-12-1-321-654-987-123",
                "S-1-5-21-111-222-333-1001"
            })}
        };
        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Parsed.GuestFilesystemAccess.Enabled, "native parser reads Enabled");
        Check(!Parsed.GuestFilesystemAccess.ReadOnly, "native parser reads ReadOnly");
        Check(Parsed.GuestFilesystemAccess.Alias == "GuestFiles", "native parser reads Alias");
        Check(Parsed.GuestFilesystemAccess.AuthorizedUserSids == std::vector<std::string>({
            "S-1-12-1-321-654-987-123", "S-1-5-21-111-222-333-1001"
        }), "native parser canonicalizes and deduplicates SIDs");

        auto Serialized = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Serialized.contains("GuestFilesystemAccess"), "nondefault preferences are serialized");
        auto const& Access = Serialized.at("GuestFilesystemAccess");
        Check(Access.at("Enabled") == true, "serialized Enabled retained");
        Check(Access.at("ReadOnly") == false, "serialized ReadOnly retained");
        Check(Access.at("Alias") == "GuestFiles", "serialized alias retained");
        Check(Access.at("AuthorizedUserSids") == json::array({
            "S-1-12-1-321-654-987-123", "S-1-5-21-111-222-333-1001"
        }), "serialized users remain canonical");

        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Serialized);
        auto Reserialized = NanaBox::FromVirtualMachineConfiguration(Reparsed);
        Check(Reserialized.at("GuestFilesystemAccess") == Access, "native parser JSON round-trip is stable");
    }

    void TestNativeParserRejectsInvalidPreferences()
    {
        const json ValidUsers = json::array({"S-1-5-21-111-222-333-1001"});
        for (auto const& Access : {
            json(nullptr),
            json::array(),
            json{{"Enabled", "true"}},
            json{{"ReadOnly", 0}},
            json{{"Unknown", false}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}},
            json{{"Enabled", true}, {"AuthorizedUserSids", ValidUsers}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array()}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array({"S-1-1-0"})}},
            json{{"Enabled", false}, {"Alias", "CON"}}
        })
        {
            auto Input = MinimalConfiguration();
            Input["GuestFilesystemAccess"] = Access;
            CheckRejected("NativeParser rejects invalid guest filesystem preferences", [&] {
                NanaBox::ToVirtualMachineConfiguration(Input);
            });
        }

        auto InvalidModel = NanaBox::ToVirtualMachineConfiguration(MinimalConfiguration());
        InvalidModel.GuestFilesystemAccess.Enabled = true;
        CheckRejected("NativeParser serializer rejects enabled access without explicit users", [&] {
            NanaBox::FromVirtualMachineConfiguration(InvalidModel);
        });
    }

    void TestPhysicalDiskIdentityLegacyReadAndRoundTrip()
    {
        auto Input = MinimalConfiguration();
        Input["ScsiDevices"] = json::array({json{
            {"Type", "PhysicalDevice"},
            {"Path", R"(\\.\PhysicalDrive7)"}
        }});
        auto Legacy = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Legacy.ScsiDevices.size() == 1, "legacy physical disk config remains readable");
        Check(Legacy.ScsiDevices[0].PhysicalDiskIdentity.empty(), "legacy physical disk identity remains untrusted");
        auto LegacySerialized = NanaBox::FromVirtualMachineConfiguration(Legacy);
        Check(!LegacySerialized.at("ScsiDevices").at(0).contains("PhysicalDiskIdentity"),
            "legacy disk serialization does not invent a trusted identity");

        auto const Identity = "StorageDeviceGuid:v1:785634123412785690abcdef01020304";
        Input["ScsiDevices"][0]["PhysicalDiskIdentity"] = Identity;
        auto Confirmed = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Confirmed.ScsiDevices[0].PhysicalDiskIdentity == Identity, "native parser reads confirmed physical identity");
        auto Serialized = NanaBox::FromVirtualMachineConfiguration(Confirmed);
        Check(Serialized.at("ScsiDevices").at(0).at("PhysicalDiskIdentity") == Identity,
            "native parser serializes confirmed physical identity");
        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Serialized);
        Check(Reparsed.ScsiDevices[0].PhysicalDiskIdentity == Identity,
            "physical identity survives native parser round-trip");

        Input["ScsiDevices"][0]["PhysicalDiskIdentity"] = 7;
        CheckRejected("native parser rejects a nonstring physical identity", [&] {
            NanaBox::ToVirtualMachineConfiguration(Input);
        });
        Input["ScsiDevices"][0]["PhysicalDiskIdentity"] = nullptr;
        CheckRejected("native parser rejects null physical identity", [&] {
            NanaBox::ToVirtualMachineConfiguration(Input);
        });
        Input["ScsiDevices"][0]["PhysicalDiskIdentity"] = true;
        CheckRejected("native parser rejects Boolean physical identity", [&] {
            NanaBox::ToVirtualMachineConfiguration(Input);
        });
    }

    void TestCheckpointPolicyCompatibilityAndStrictTypes()
    {
        auto oldVersion = MinimalConfiguration();
        oldVersion["Version"] = json::parse("4");
        auto legacy = NanaBox::ToVirtualMachineConfiguration(oldVersion);
        Check(!legacy.HasCheckpointSettings, "version four without checkpoint policy retains legacy defaults");
        auto legacySaved = NanaBox::FromVirtualMachineConfiguration(legacy);
        Check(legacySaved.value("Version", 0u) == 4, "version four remains version four after old-field round-trip");
        Check(!legacySaved.contains("CheckpointSettings"), "legacy serialization omits default checkpoint policy");

        NanaBox::CheckpointPolicy policy;
        policy.Enabled = false; policy.Mode = NanaBox::CheckpointMode::Standard;
        policy.FallbackToStandard = false; policy.Automatic = true; policy.Location = "checkpoints";
        auto policyJson = NanaBox::SerializeCheckpointPolicy(policy);
        auto reparsedPolicy = NanaBox::ParseCheckpointPolicy(policyJson);
        Check(NanaBox::SerializeCheckpointPolicy(reparsedPolicy) == policyJson,
            "checkpoint policy round-trip is stable");
        auto currentVersion = MinimalConfiguration();
        currentVersion["Version"] = json::parse("5");
        currentVersion["CheckpointSettings"] = policyJson;
        auto currentSaved = NanaBox::FromVirtualMachineConfiguration(
            NanaBox::ToVirtualMachineConfiguration(currentVersion));
        Check(currentSaved.value("Version", 0u) == 5 && currentSaved.at("CheckpointSettings") == policyJson,
            "version five checkpoint policy survives the full native parser round-trip");
        Check(NanaBox::FromVirtualMachineConfiguration(NanaBox::ToVirtualMachineConfiguration(currentSaved)) == currentSaved,
            "version five checkpoint policy JSON round-trip remains stable");

        for (auto invalid : {
            json(nullptr), json::array(), json{{"Enabled", nullptr}}, json{{"Enabled", 1}},
            json{{"Automatic", "false"}}, json{{"Mode", nullptr}}, json{{"Mode", "Invalid"}},
            json{{"UnknownPolicy", true}}
        })
        {
            CheckRejected("checkpoint policy parser rejects malformed values", [&] {
                NanaBox::ParseCheckpointPolicy(invalid);
            });
            auto input = MinimalConfiguration(); input["CheckpointSettings"] = invalid;
            CheckRejected("NativeParser rejects malformed checkpoint policy", [&] {
                NanaBox::ToVirtualMachineConfiguration(input);
            });
        }
    }
}

int main()
{
    TestLegacyDefaultsDoNotEmitPreferences();
    TestPreferencesSurviveNativeParserRoundTrip();
    TestNativeParserRejectsInvalidPreferences();
    TestPhysicalDiskIdentityLegacyReadAndRoundTrip();
    TestCheckpointPolicyCompatibilityAndStrictTypes();
    std::cout << Cases << " NativeParser GuestFilesystemAccess/PhysicalDiskIdentity checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
