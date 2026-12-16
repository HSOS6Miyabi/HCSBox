#include "GuestSetupPlan.h"
#include <iostream>
#include <string>

namespace
{
    using Json = nlohmann::json;
    using NanaBox::GuestSetupAction;
    using NanaBox::PlanGuestSetup;
    using NanaBox::GuestPackageAsset;
    int checks = 0, failures = 0;

    void Check(bool value, char const* name)
    {
        ++checks;
        if (!value) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
    }

    bool Rejected(Json const& probe)
    {
        try { (void)PlanGuestSetup("linux-amd64", &probe); }
        catch (std::exception const&) { return true; }
        return false;
    }
}

int main()
{
    auto fresh = PlanGuestSetup("windows-x64", nullptr);
    Check(fresh.Action == GuestSetupAction::Mount && !fresh.Installed &&
        fresh.Platform == "windows-x64", "a refused listener offers only the selected bootstrap DVD");

    auto arm = PlanGuestSetup("windows-arm64", nullptr);
    Check(arm.Action == GuestSetupAction::Mount && arm.Platform == "windows-arm64" &&
        NanaBox::GuestSetupMediaOnly(arm.Platform), "explicit ARM64 selection supports installer media only");

    Json info = {{"Installed", true}, {"Platform", "linux-arm64"}, {"CanManage", true},
                 {"LastResult", "Success"}, {"CannotManageReason", ""}};
    auto upgrade = PlanGuestSetup("windows-x64", &info);
    Check(upgrade.Action == GuestSetupAction::Upgrade && upgrade.Platform == "linux-arm64",
        "the live platform, not the fallback selection, controls an update");
    info["LastResult"] = "Pending";
    Check(PlanGuestSetup("windows-x64", &info).Action == GuestSetupAction::Pending,
        "a running maintenance job excludes duplicate upgrades");
    info["LastResult"] = "Unknown";
    Check(Rejected(info), "unknown result is not treated as safe to retry");
    info["LastResult"] = "Failed";
    info["Installed"] = false;
    Check(Rejected(info), "a non-installed guest cannot advertise maintenance");
    info["Installed"] = true;
    info["CannotManageReason"] = "StateUnavailable";
    Check(Rejected(info), "contradictory capability fails closed");
    info["CanManage"] = false;
    for (auto reason : {"StateUnavailable", "PowerShellMissing", "MaintenanceUnitMissing", "PythonMissing"})
    {
        info["CannotManageReason"] = reason;
        Check(PlanGuestSetup("linux-amd64", &info).Action == GuestSetupAction::Mount,
            "missing prerequisite cannot dispatch an upgrade");
    }
    info.erase("CannotManageReason");
    info.erase("LastResult");
    Check(PlanGuestSetup("linux-amd64", &info).Action == GuestSetupAction::Mount,
        "a legacy service retains the media workflow");
    info["MaintenanceUploadActive"] = true;
    Check(Rejected(info), "an active upload without Busy cannot select installer media");
    info["CanManage"] = true;
    Check(Rejected(info), "an active upload cannot authorize a duplicate upgrade");
    info["CanManage"] = false;
    info["CannotManageReason"] = "Busy";
    Check(PlanGuestSetup("linux-amd64", &info).Action == GuestSetupAction::Pending,
        "a coherent upload observation waits without choosing either transport");
    info["Installed"] = false;
    Check(Rejected(info), "an active upload cannot belong to an uninstalled agent");
    info["Installed"] = true;
    info["MaintenanceUploadActive"] = false;
    Check(PlanGuestSetup("linux-amd64", &info).Action == GuestSetupAction::Pending,
        "explicit inactive marker leaves an independent Busy reason intact");
    info["MaintenanceUploadActive"] = "true";
    Check(Rejected(info), "an untyped upload observation is not actionable");
    info.erase("MaintenanceUploadActive");
    Check(PlanGuestSetup("linux-amd64", &info).Action == GuestSetupAction::Pending,
        "older Busy reports still wait");
    info["Platform"] = "windows-arm64";
    Check(Rejected(info), "no Windows ARM64 VSOCK package is implied by the installer bundle");
    Check(Rejected(nullptr), "a malformed null reply is not a refused listener");
    Check(Rejected(Json::object()), "missing fields fail closed");

    Json assets = Json::array({{{"name", "WindowsGuestTool-x64.zip"}}});
    Check(GuestPackageAsset("windows-x64", true, assets) == "WindowsGuestTool-x64.zip",
        "older releases keep the script-based installer");
    assets.push_back({{"name", "WindowsGuestSetup-x64.zip"}});
    Check(GuestPackageAsset("windows-x64", true, assets) == "WindowsGuestSetup-x64.zip",
        "the new companion is selected only for media");
    Check(GuestPackageAsset("windows-x64", false, assets) == "WindowsGuestTool-x64.zip",
        "existing VSOCK agents receive the unchanged maintenance protocol");
    auto refusedAsset = [&](bool media)
    {
        try { (void)GuestPackageAsset("windows-arm64", media, assets); }
        catch (std::invalid_argument const&) { return true; }
        return false;
    };
    Check(refusedAsset(true), "ARM64 never falls back to either x64 ZIP");
    assets.push_back({{"name", "WindowsGuestSetup-arm64.zip"}});
    Check(GuestPackageAsset("windows-arm64", true, assets) == "WindowsGuestSetup-arm64.zip" &&
        refusedAsset(false), "ARM64 exact media asset is never a VSOCK asset");
    Check(GuestPackageAsset("windows-x64", false, assets) == "WindowsGuestTool-x64.zip",
        "adding ARM64 does not alter legacy Windows maintenance selection");
    Check(GuestPackageAsset("linux-amd64", true, assets) == "nanabox-linux-guest-amd64.tar.gz" &&
          GuestPackageAsset("linux-arm64", false, assets) == "nanabox-linux-guest-arm64.tar.gz",
        "Linux bundles keep architecture-specific names");
    std::cout << "Guest setup: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
