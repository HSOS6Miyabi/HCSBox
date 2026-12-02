// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Windows.h>
#include <Mile.Helpers.CppBase.h>
#include "GpuDriverPackageCommand.h"
#include <iostream>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0, Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Rejects(F&& f) { try { f(); return false; } catch (...) { return true; } }
    Json Adapters() { return {{"Version", 1}, {"Action", "Adapters"}}; }
    Json Inspect()
    {
        return {{"Version", 1}, {"Action", "Inspect"}, {"TargetOs", "Linux"},
                {"Selection", {{"All", true}, {"Devices", Json::array()}}}};
    }
    Json Export()
    {
        auto request = Inspect();
        request["Action"] = "Export";
        request["ExpectedInventory"] = std::string(64, 'a');
        return request;
    }
    std::string Bytes(Json const& value) { return value.dump(); }
}

int main()
{
    auto adapters = NanaBox::ParseGpuDriverPackageCommand(Bytes(Adapters()));
    Check(adapters == Json{{"Action", "GpuDriverPackageAdapters"}}, "Adapters request normalizes to fixed product action");
    auto inspect = NanaBox::ParseGpuDriverPackageCommand(Bytes(Inspect()));
    Check(inspect.at("Action") == "GpuDriverPackageInspect" && !inspect.contains("Version"),
          "Inspect schema maps to fixed product action and strips CLI version");
    Check(inspect.at("TargetOs") == "Linux" && inspect.at("Selection").at("All") == true,
          "Inspect retains validated target and explicit all-selection");
    auto exportRequest = NanaBox::ParseGpuDriverPackageCommand(Bytes(Export()));
    Check(exportRequest.at("Action") == "GpuDriverPackageExport" && exportRequest.at("ExpectedInventory").get<std::string>() == std::string(64, 'a'),
          "Export retains the validated inspection fingerprint and maps to fixed product action");

    Check(Rejects([&] { auto value = Adapters(); value["Version"] = 2; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "unsupported request version is rejected");
    Check(Rejects([&] { auto value = Adapters(); value["Version"] = 1.0; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "non-integer request version is rejected");
    for (auto action : {"StartVm", "GuestInstall", "GpuDriverPackageExport", "export"})
        Check(Rejects([&] { auto value = Adapters(); value["Action"] = action; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
              "arbitrary or internal action name is rejected");
    for (auto field : {"OutputPath", "GuestAction", "Command", "Executable"})
        Check(Rejects([&] { auto value = Adapters(); value[field] = "C:\\outside"; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
              "arbitrary guest command or output path field is rejected");
    Check(Rejects([&] { auto value = Inspect(); value.erase("Selection"); (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "Inspect requires selection");
    Check(Rejects([&] { auto value = Inspect(); value["ExpectedInventory"] = std::string(64, 'a'); (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "Inspect rejects Export-only fingerprint field");
    Check(Rejects([&] { auto value = Export(); value.erase("ExpectedInventory"); (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "Export requires inventory fingerprint");
    Check(Rejects([&] { auto value = Inspect(); value["TargetOs"] = "Other"; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "unsupported target OS is rejected");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["All"] = true; value["Selection"]["Devices"] = {"gpu0"}; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "All selection cannot also specify devices");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["All"] = false; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "explicit selection requires at least one device");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["Devices"] = Json::array(); for (int i=0;i<65;++i) value["Selection"]["Devices"].push_back("gpu"); value["Selection"]["All"] = false; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "selection is bounded to 64 device identifiers");
    Check([&] { auto value = Inspect(); value["Selection"]["All"] = false; value["Selection"]["Devices"] = Json::array(); for (int i=0;i<64;++i) value["Selection"]["Devices"].push_back("gpu"); return NanaBox::NormalizeGpuDriverPackageCommand(value).at("Selection").at("Devices").size() == 64; }(),
          "selection accepts exactly 64 device identifiers");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["All"] = false; value["Selection"]["Devices"] = {""}; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "empty device identifier is rejected");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["All"] = false; value["Selection"]["Devices"] = {std::string("gpu\0x", 5)}; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "embedded NUL in device identifier is rejected");
    Check([&] { auto value = Inspect(); value["Selection"]["All"] = false; value["Selection"]["Devices"] = {std::string(4096, 'x')}; return NanaBox::NormalizeGpuDriverPackageCommand(value).at("Selection").at("Devices").at(0).get<std::string>().size() == 4096; }(),
          "device identifier accepts exactly 4096 bytes");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["All"] = false; value["Selection"]["Devices"] = {std::string(4097, 'x')}; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "device identifier above 4096 bytes is rejected");
    Check(Rejects([&] { auto value = Inspect(); value["Selection"]["Extra"] = true; (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "unknown selection field is rejected");
    Check(Rejects([&] { auto value = Export(); value["ExpectedInventory"] = std::string(64, 'A'); (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "uppercase noncanonical inventory fingerprint is rejected");
    Check(Rejects([&] { auto value = Export(); value["ExpectedInventory"] = std::string(63, 'a'); (void)NanaBox::NormalizeGpuDriverPackageCommand(value); }),
          "wrong-length inventory fingerprint is rejected");

    auto adapterText = Bytes(Adapters());
    std::string exactlyLimit = adapterText + std::string(65536 - adapterText.size(), ' ');
    Check(exactlyLimit.size() == 65536 && NanaBox::ParseGpuDriverPackageCommand(exactlyLimit).at("Action") == "GpuDriverPackageAdapters",
          "request at exactly 64 KiB is accepted");
    Check(Rejects([&] { (void)NanaBox::ParseGpuDriverPackageCommand(exactlyLimit + " "); }),
          "request larger than 64 KiB is rejected");
    std::string nested = "{}";
    for (int i=0;i<17;++i) nested = "{\"x\":" + nested + "}";
    Check(Rejects([&] { (void)NanaBox::ParseGpuDriverPackageCommand(nested); }),
          "JSON nesting greater than 16 is rejected");
    Check(Rejects([&] { (void)NanaBox::ParseGpuDriverPackageCommand("{\"Version\":1,\"Action\":\"Adapters\",\"Action\":\"Export\"}"); }),
          "duplicate JSON keys are rejected before normalization");

    std::cout << "GPU driver package command production parser checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
