// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GpuDeploymentManifest.h"
#include "../GuestTool/WddmMapping.h"
#include <filesystem>
#include <functional>
#include <winrt/base.h>

namespace NanaBox::GpuDeployment
{
enum class LinuxRuntimeSource { Automatic, InstalledWsl, SystemInbox };
struct SourceRoot
{
    std::filesystem::path Path;
    std::string Package, Role, Destination;
    bool Recursive = false, ElfOnly = false;
};
struct DriverPlan
{
    Manifest Package;
    std::vector<SourceRoot> Roots;
    nlohmann::json Observations = nlohmann::json::object();
    LinuxRuntimeSource RuntimeSource = LinuxRuntimeSource::Automatic;
};
// Filesystem boundary for the production selector. Pin callbacks retain read-only
// handles in the caller until export completes; no user paths enter this API.
struct LinuxRuntimeEvidence
{
    std::filesystem::path Canonical;
    std::vector<unsigned char> Header;
    bool Trusted = false;
};
struct LinuxRuntimeAccess
{
    std::function<bool(std::filesystem::path const &)> Exists;
    std::function<void(std::filesystem::path const &)> PinRoot;
    std::function<LinuxRuntimeEvidence(std::filesystem::path const &)> InspectAndPin;
};
inline void SelectLinuxRuntimeSources(DriverPlan &plan, std::filesystem::path const &installed,
                                     std::filesystem::path const &system, LinuxRuntimeAccess const &access)
{
    if (plan.Package.Target != "Linux") return;
    if (!installed.is_absolute() || !system.is_absolute() || !access.Exists || !access.PinRoot ||
        !access.InspectAndPin || plan.RuntimeSource != LinuxRuntimeSource::Automatic ||
        (plan.Package.Architecture != "amd64" && plan.Package.Architecture != "arm64"))
        throw winrt::hresult_invalid_argument();
    auto complete = [&](std::filesystem::path const &root) {
        bool found = true;
        for (auto name : {L"libd3d12.so", L"libd3d12core.so", L"libdxcore.so"})
            if (!access.Exists(root / name)) found = false;
        return found;
    };
    auto useInstalled = complete(installed);
    auto selected = useInstalled ? installed : system;
    if (!useInstalled && !complete(system))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                                  L"The host has no complete DirectX GPU-PV Linux runtime.");
    std::vector<SourceRoot> additions;
    for (auto name : {L"libd3d12.so", L"libd3d12core.so", L"libdxcore.so"})
    {
        auto destination = "linux/lib/" + winrt::to_string(name);
        for (auto const &root : plan.Roots)
            if (Fold(root.Destination) == Fold(destination))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
        for (auto const &file : plan.Package.Files)
            if (Fold(file.Name) == Fold(destination))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME));
        additions.push_back({selected / name, "", "LinuxLibrary", destination, false, true});
    }
    access.PinRoot(selected);
    for (auto const &root : additions)
    {
        auto evidence = access.InspectAndPin(root.Path);
        if (!evidence.Trusted || ::_wcsicmp(evidence.Canonical.c_str(), root.Path.lexically_normal().c_str()))
            throw winrt::hresult_access_denied(L"A selected GPU runtime resolves outside its coherent protected source.");
        auto const &header = evidence.Header;
        if (header.size() < 20 || header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' ||
            header[3] != 'F' || header[4] != 2 || header[5] != 1)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        auto machine = static_cast<unsigned>(header[18]) | (static_cast<unsigned>(header[19]) << 8);
        if (plan.Package.Architecture == "amd64" ? machine != 62 : machine != 183)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }
    plan.Roots.insert(plan.Roots.end(), additions.begin(), additions.end());
    plan.RuntimeSource = useInstalled ? LinuxRuntimeSource::InstalledWsl : LinuxRuntimeSource::SystemInbox;
    plan.Observations["LinuxRuntimeSource"] = useInstalled ? "InstalledWsl" : "SystemInbox";
    plan.Observations["LinuxRuntimeBridgeCoherent"] = true;
}
inline DriverPlan PlanDriverExport(nlohmann::json const &inventory, std::string const &target,
                                   std::string const &architecture, std::filesystem::path const &windows,
                                   std::string const &packageId)
{
    if ((target != "Windows" && target != "Linux") || (architecture != "amd64" && architecture != "arm64") ||
        !windows.is_absolute() || packageId.size() != 32 ||
        packageId.find_first_not_of("0123456789abcdef") != packageId.npos)
        throw winrt::hresult_invalid_argument();
    DriverPlan result;
    result.Package.Target = target;
    result.Package.Architecture = architecture;
    result.Package.Id = packageId;
    if (!inventory.is_object() || inventory.dump().size() > 8 * 1024 * 1024)
        throw winrt::hresult_invalid_argument();
    if (inventory.contains("InventoryTarget") && inventory.at("InventoryTarget") != target)
        throw winrt::hresult_invalid_argument();
    auto const &packages = inventory.at("Packages");
    auto const &errors = inventory.at("Errors");
    if (!packages.is_array() || packages.empty() || packages.size() > 64 || !errors.is_array() || !errors.empty())
    {
        std::wstring detail = L"Refresh a complete selected GPU driver inventory before exporting it.";
        if (!packages.is_array() || packages.empty() || packages.size() > 64)
            detail += L" The selected package list is empty or invalid.";
        if (!errors.is_array()) detail += L" Inventory diagnostics are invalid.";
        else
        {
            // Discovery supplies fixed diagnostic categories, never guest data.
            // Preserve a bounded explanation instead of hiding the failing stage.
            size_t shown = 0;
            for (auto const& error : errors)
            {
                if (shown++ == 6) { detail += L" Additional inventory errors were omitted."; break; }
                if (!error.is_string()) { detail += L" Invalid inventory diagnostic."; continue; }
                auto text = error.get<std::string>();
                if (text.size() > 512) text.resize(512);
                detail += L"\n";
                detail += winrt::to_hstring(text).c_str();
            }
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA), detail);
    }
    std::set<std::string> selected;
    for (auto const &item : packages)
    {
        auto name = item.get<std::string>();
        if (!Component(name) || !Wddm::SafeComponent(winrt::to_hstring(name).c_str()) ||
            !selected.emplace(Fold(name)).second)
            throw winrt::hresult_invalid_argument();
        auto destination = target == "Linux" ? "linux/drivers/" + name : "windows/packages/" + name;
        result.Roots.push_back(
            {windows / L"System32" / L"DriverStore" / L"FileRepository" / winrt::to_hstring(name).c_str(), name,
             target == "Linux" ? "LinuxDriver" : "WindowsDriver", destination, true, target == "Linux"});
    }
    std::set<std::string> recorded;
    for (auto const &driver : inventory.at("DriverVersions"))
    {
        auto name = driver.at("Package").get<std::string>();
        if (!selected.count(Fold(name)))
            throw winrt::hresult_invalid_argument();
        if (recorded.emplace(Fold(name)).second)
            result.Package.Drivers.push_back({{"Package", name},
                                              {"Version", driver.value("Version", std::string())},
                                              {"Date", driver.value("Date", std::string())}});
    }
    if (recorded.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
                                   L"The selected GPU has no installed version metadata.");
    auto unversioned = nlohmann::json::array();
    for (auto const &package : packages)
    {
        auto name = package.get<std::string>();
        if (recorded.count(Fold(name)))
            continue;
        result.Package.Drivers.push_back({{"Package", name}, {"Version", ""}, {"Date", ""}});
        unversioned.push_back(name);
    }
    if (target == "Linux")
    {
        result.Roots.push_back(
            {windows / L"System32" / L"lxss" / L"lib", "", "LinuxLibrary", "linux/lib", false, true});
        result.Observations = {
            {"LinuxRuntimeSelection", "Automatic complete installed WSL runtime, otherwise complete system runtime"},
            {"KernelDriverProvided", false},
            {"RequiresGuestDxgkrnl", true},
            {"GuestAbiCompatibilityVerified", false},
            {"Registration",
             "Owned guest library/tool environment; kernel modules and vendor installers are not executed"}};
    }
    else
    {
        auto const &extras = inventory.at("ExtraShares");
        if (!extras.is_array() || extras.size() > 64)
            throw winrt::hresult_invalid_argument();
        // Supplemental paths come from fixed Windows-relative WDDM rules.
        // Never trust the inventory's absolute Path as a copy authority.
        for (auto const &extra : extras)
        {
            auto directory = extra.at("Directory").get<std::string>();
            auto wide = std::wstring(winrt::to_hstring(directory).c_str());
            if (!Wddm::SafeSystemDirectory(wide))
                throw winrt::hresult_invalid_argument();
            auto files = extra.at("AllowedFiles");
            if (!files.is_array() || files.size() > 4096)
                throw winrt::hresult_invalid_argument();
            for (auto const &file : files)
            {
                auto name = file.get<std::string>();
                if (!Component(name) || !Wddm::SafeComponent(winrt::to_hstring(name).c_str()))
                    throw winrt::hresult_invalid_argument();
                std::string relative = directory;
                for (auto &ch : relative)
                    if (ch == '\\')
                        ch = '/';
                result.Roots.push_back({windows / wide / winrt::to_hstring(name).c_str(), "", "WindowsMapping",
                                        "windows/extras/" + relative + "/" + name, false, false});
            }
        }
        result.Observations = {{"KernelDriverInstallationPerformed", false},
                               {"GuestDriverActivationVerified", false},
                               {"Registration", "Existing WDDM CopyToVm mapping rules remain authoritative"}};
    }
    if (target == "Linux" && inventory.contains("LinuxInventory"))
        result.Observations["LinuxInventory"] = inventory.at("LinuxInventory");
    result.Observations["AssociatedPackagesWithoutVersionMetadata"] = unversioned;
    return result;
}
} // namespace NanaBox::GpuDeployment
