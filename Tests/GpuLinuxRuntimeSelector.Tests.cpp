// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <Windows.h>
#include "GpuDriverDeploymentPlan.h"
#include <iostream>
#include <set>

namespace
{
    using namespace NanaBox::GpuDeployment;
    using Json = nlohmann::json;
    int Checks = 0, Failures = 0;
    void Check(bool value, char const* name)
    {
        ++Checks;
        if (!value) { ++Failures; std::cerr << "FAIL: " << name << '\n'; }
    }
    template<class F> bool Rejects(F&& f) { try { f(); return false; } catch (...) { return true; } }

    constexpr wchar_t const* BridgeNames[] = {L"libd3d12.so", L"libd3d12core.so", L"libdxcore.so"};
    std::filesystem::path Installed() { return L"C:\\Fixture\\WSL\\lib"; }
    std::filesystem::path SystemInbox() { return L"D:\\Fixture\\System32\\lxss\\lib"; }
    std::filesystem::path Rooted(std::filesystem::path const& root, wchar_t const* name) { return root / name; }
    std::set<std::wstring> Complete(std::filesystem::path const& root)
    {
        std::set<std::wstring> result;
        for (auto name : BridgeNames) result.emplace(Rooted(root, name).wstring());
        return result;
    }
    std::vector<unsigned char> Elf(unsigned machine = 62)
    {
        std::vector<unsigned char> result(20);
        result[0] = 0x7f; result[1] = 'E'; result[2] = 'L'; result[3] = 'F';
        result[4] = 2; result[5] = 1; result[18] = static_cast<unsigned char>(machine & 0xff);
        result[19] = static_cast<unsigned char>((machine >> 8) & 0xff);
        return result;
    }
    DriverPlan Plan(std::string arch = "amd64")
    {
        Json inventory{{"Packages", {"nv_disp.inf_amd64_abc"}}, {"Errors", Json::array()},
                       {"DriverVersions", {{{"Package", "nv_disp.inf_amd64_abc"}}}}, {"ExtraShares", Json::array()}};
        return PlanDriverExport(inventory, "Linux", arch, L"C:\\Fixture\\Windows", "0123456789abcdef0123456789abcdef");
    }
    struct Fixture
    {
        std::set<std::wstring> Files;
        std::wstring CanonicalMismatch;
        std::wstring Untrusted;
        unsigned Machine = 62;
        bool BadElf = false;
        int ExistsCalls = 0, PinCalls = 0, InspectCalls = 0;
        LinuxRuntimeAccess Access()
        {
            return {
                [this](std::filesystem::path const& path) { ++ExistsCalls; return Files.count(path.wstring()) != 0; },
                [this](std::filesystem::path const&) { ++PinCalls; },
                [this](std::filesystem::path const& path) {
                    ++InspectCalls;
                    auto canonical = path;
                    if (path.wstring() == CanonicalMismatch) canonical = path.parent_path().parent_path() / L"Other" / path.filename();
                    auto header = Elf(Machine);
                    if (BadElf) header[0] = 0;
                    return LinuxRuntimeEvidence{canonical, std::move(header), path.wstring() != Untrusted};
                }};
        }
        void Add(std::filesystem::path const& root, std::size_t count = 3)
        {
            for (std::size_t i = 0; i < count; ++i) Files.emplace(Rooted(root, BridgeNames[i]).wstring());
        }
    };
}

int main()
{
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed()); fs.Add(SystemInbox());
        SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access());
        Check(plan.RuntimeSource == LinuxRuntimeSource::InstalledWsl, "complete installed WSL trio is preferred");
        Check(plan.Roots.size() == 5 && plan.Roots[2].Path.parent_path() == Installed() &&
              plan.Roots[3].Path.parent_path() == Installed() && plan.Roots[4].Path.parent_path() == Installed(),
              "all selected bridge roots come from the one installed WSL directory");
        Check(fs.PinCalls == 1 && fs.InspectCalls == 3, "selected root is pinned once and each bridge is inspected/pinned");
        Check(plan.Observations.at("LinuxRuntimeBridgeCoherent") == true, "coherent selection is reported only after validation");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed(), 2); fs.Add(SystemInbox());
        SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access());
        Check(plan.RuntimeSource == LinuxRuntimeSource::SystemInbox, "partial installed trio falls back to complete inbox trio");
        Check(plan.Roots[2].Path.parent_path() == SystemInbox() && plan.Roots[3].Path.parent_path() == SystemInbox() &&
              plan.Roots[4].Path.parent_path() == SystemInbox(), "fallback never mixes installed and inbox bridge files");
    }
    {
        auto plan = Plan(); auto oldRoots = plan.Roots.size(); Fixture fs; fs.Add(Installed(), 2); fs.Add(SystemInbox(), 2);
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }),
              "two partial roots are rejected instead of combined");
        Check(fs.InspectCalls == 0 && plan.Roots.size() == oldRoots && plan.RuntimeSource == LinuxRuntimeSource::Automatic,
              "incomplete source fails before evidence collection or plan publication");
    }
    {
        auto plan = Plan(); auto oldRoots = plan.Roots.size(); Fixture fs; fs.Add(SystemInbox(), 2);
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }),
              "missing core bridge library makes inbox runtime unsupported");
        Check(fs.InspectCalls == 0 && plan.Roots.size() == oldRoots, "missing core does not publish a partial plan");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed()); fs.BadElf = true;
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }), "non-ELF bridge is rejected");
        Check(plan.Roots.size() == 2 && plan.RuntimeSource == LinuxRuntimeSource::Automatic, "bad ELF leaves plan unpublished");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed()); fs.Machine = 183;
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }), "wrong ELF machine for amd64 is rejected");
        auto armPlan = Plan("arm64"); Fixture arm; arm.Add(Installed()); arm.Machine = 183;
        SelectLinuxRuntimeSources(armPlan, Installed(), SystemInbox(), arm.Access());
        Check(armPlan.RuntimeSource == LinuxRuntimeSource::InstalledWsl, "ELF machine AArch64 is accepted for arm64");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed()); fs.Untrusted = Rooted(Installed(), BridgeNames[1]).wstring();
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }), "untrusted source owner/ACL evidence is rejected");
        Check(plan.Roots.size() == 2, "trust failure leaves selected roots unpublished");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed()); fs.CanonicalMismatch = Rooted(Installed(), BridgeNames[0]).wstring();
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }), "canonical source resolving outside selected root is rejected");
    }
    {
        auto plan = Plan(); Fixture fs; fs.Add(Installed());
        plan.Roots.push_back({L"C:\\Existing", "", "LinuxLibrary", "LINUX/LIB/LIBD3D12.SO", false, true});
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }),
              "case-insensitive destination collision against existing roots is rejected");
        auto packageCollision = Plan(); packageCollision.Package.Files.push_back({"linux/lib/libdxcore.so", "LinuxLibrary", std::string(64, 'a'), 1});
        Check(Rejects([&] { SelectLinuxRuntimeSources(packageCollision, Installed(), SystemInbox(), fs.Access()); }),
              "destination collision against already planned package file is rejected");
    }
    {
        auto plan = Plan(); plan.RuntimeSource = LinuxRuntimeSource::InstalledWsl; Fixture fs; fs.Add(Installed());
        Check(Rejects([&] { SelectLinuxRuntimeSources(plan, Installed(), SystemInbox(), fs.Access()); }),
              "selector rejects non-Automatic starting state");
    }

    std::cout << "GPU Linux runtime production selector checks: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
