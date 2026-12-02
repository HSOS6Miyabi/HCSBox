// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Windows.h>
#include "GpuDriverDeploymentPlan.h"
#include <iostream>

namespace
{
    using NanaBox::GpuDeployment::DriverPlan;
    using NanaBox::GpuDeployment::PlanDriverExport;
    using Json = nlohmann::json;
    int Checks = 0, Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Rejects(F&& f) { try { f(); return false; } catch (...) { return true; } }
    Json Inventory()
    {
        return {{"Packages", {"nv_disp.inf_amd64_abc"}}, {"Errors", Json::array()},
                {"DriverVersions", {{{"Package", "nv_disp.inf_amd64_abc"}, {"Version", "1.2.3"}, {"Date", "2026-01-01"}}}},
                {"ExtraShares", Json::array()}};
    }
}

int main()
{
    auto inventory = Inventory();
    auto linuxPlan = PlanDriverExport(inventory, "Linux", "amd64", L"C:\\SyntheticWindows", "0123456789abcdef0123456789abcdef");
    Check(linuxPlan.Package.Target == "Linux" && linuxPlan.Package.Architecture == "amd64", "Linux target metadata is retained");
    Check(linuxPlan.Roots.size() == 2 && linuxPlan.Roots[0].Package == "nv_disp.inf_amd64_abc" &&
          linuxPlan.Roots[0].Path == std::filesystem::path(L"C:\\SyntheticWindows\\System32\\DriverStore\\FileRepository\\nv_disp.inf_amd64_abc"),
          "Linux driver package root is derived under selected Windows DriverStore");
    Check(linuxPlan.Roots[0].Recursive && linuxPlan.Roots[0].ElfOnly && linuxPlan.Roots[0].Destination == "linux/drivers/nv_disp.inf_amd64_abc",
          "Linux package root carries recursive ELF-only destination policy");
    Check(linuxPlan.Roots[1].Path == std::filesystem::path(L"C:\\SyntheticWindows\\System32\\lxss\\lib") &&
          linuxPlan.Roots[1].Destination == "linux/lib" && linuxPlan.RuntimeSource == NanaBox::GpuDeployment::LinuxRuntimeSource::Automatic,
          "Linux plan selects only the system inbox root as the runtime candidate without asserting it complete");
    Check(linuxPlan.Observations.at("GuestAbiCompatibilityVerified") == false,
          "plan does not claim guest ABI compatibility verification");

    auto winInventory = Inventory();
    winInventory["ExtraShares"] = {{{"Directory", "System32\\drivers"}, {"AllowedFiles", {"nvwgf2umx.dll"}},
                                      {"Path", "C:\\Untrusted\\Source\\nvwgf2umx.dll"}}};
    auto windows = PlanDriverExport(winInventory, "Windows", "amd64", L"D:\\Windows", "abcdef0123456789abcdef0123456789");
    Check(windows.Roots.size() == 2 && windows.Roots[1].Path == std::filesystem::path(L"D:\\Windows\\System32\\drivers\\nvwgf2umx.dll"),
          "Windows supplemental source is derived from safe relative directory and filename, ignoring inventory absolute Path");
    Check(windows.Roots[1].Role == "WindowsMapping" && windows.Roots[1].Destination == "windows/extras/System32/drivers/nvwgf2umx.dll",
          "supplemental source is restricted to WDDM mapping destination");

    auto duplicate = Inventory();
    duplicate["Packages"] = {"gpu.inf_amd64_x", "GPU.INF_AMD64_X"};
    duplicate["DriverVersions"] = {{{"Package", "gpu.inf_amd64_x"}}};
    Check(Rejects([&] { (void)PlanDriverExport(duplicate, "Linux", "amd64", L"C:\\Windows", "0123456789abcdef0123456789abcdef"); }),
          "case-insensitive duplicate package roots are rejected");
    auto incomplete = Inventory();
    incomplete["Errors"] = {"inventory refresh failed"};
    Check(Rejects([&] { (void)PlanDriverExport(incomplete, "Linux", "amd64", L"C:\\Windows", "0123456789abcdef0123456789abcdef"); }),
          "partial inventory with errors is rejected before planning");
    auto unselected = Inventory();
    unselected["DriverVersions"].push_back({{"Package", "other.inf"}});
    Check(Rejects([&] { (void)PlanDriverExport(unselected, "Linux", "amd64", L"C:\\Windows", "0123456789abcdef0123456789abcdef"); }),
          "driver version metadata for unselected package is rejected");
    auto unsafeExtra = Inventory();
    unsafeExtra["ExtraShares"] = {{{"Directory", "..\\Outside"}, {"AllowedFiles", {"payload.dll"}}}};
    Check(Rejects([&] { (void)PlanDriverExport(unsafeExtra, "Windows", "amd64", L"C:\\Windows", "0123456789abcdef0123456789abcdef"); }),
          "unsafe supplemental source directory is rejected");
    Check(Rejects([&] { (void)PlanDriverExport(Inventory(), "Linux", "x86", L"C:\\Windows", "0123456789abcdef0123456789abcdef"); }),
          "unsupported architecture is rejected");

    std::cout << "GPU driver deployment production plan checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
