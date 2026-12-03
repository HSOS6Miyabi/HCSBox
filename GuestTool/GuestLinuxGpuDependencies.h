// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GpuDeploymentManifest.h"
#include "GpuLinuxElfMetadata.h"
#include "GuestLinuxGpuLibraries.h"
#include <functional>
#include <map>

namespace NanaBox::GpuDeployment
{
// Candidate availability only: this deliberately does not emulate ld.so, honor
// untrusted RPATH/environment paths, load vendor code, or verify symbol ABI.
inline nlohmann::json DiagnoseLinuxDependencies(Manifest const &manifest,
    std::function<LinuxElfMetadata(File const &)> const &inspectPackage)
{
    using Json = nlohmann::json;
    struct Record { std::string Name; LinuxElfMetadata Elf; };
    std::vector<Record> records;
    std::map<std::string, std::vector<std::size_t>> providers;
    Json result = {{"Version", 1}, {"Method", "Static ELF candidate availability"},
        {"SearchScope", "Package filenames/SONAMEs and fixed protected guest library locations; no environment or RPATH search"},
        {"Files", Json::array()}, {"Resolutions", Json::array()}, {"Missing", Json::array()},
        {"Errors", Json::array()}, {"LoaderResolutionVerified", false}, {"GuestAbiCompatibilityVerified", false},
        {"DynamicLoadDependencyClosureVerified", false}, {"GpuWorkloadTested", false},
        {"Executed", false}, {"DynamicallyLoaded", false}};
    auto add = [&](std::string const &name, LinuxElfMetadata elf, bool package) {
        auto index = records.size();
        records.push_back({name, std::move(elf)});
        auto const &record = records.back();
        result["Files"].push_back({{"Name", name}, {"Source", package ? "Package" : "ProtectedGuestLibrary"},
            {"Soname", record.Elf.Soname}, {"Needed", record.Elf.Needed}, {"SearchPaths", record.Elf.SearchPaths}});
        if (package)
        {
            providers[std::filesystem::path(name).filename().string()].push_back(index);
            if (Component(record.Elf.Soname) && record.Elf.Soname != std::filesystem::path(name).filename().string())
                providers[record.Elf.Soname].push_back(index);
            if (name.rfind("linux/drivers/", 0) == 0)
                providers["/usr/lib/wsl/drivers/" + name.substr(14)].push_back(index);
        }
        return index;
    };
    std::map<std::string, Json> declaredFiles;
    if (!manifest.LinuxDependencies.is_null())
        for (auto const &entry : manifest.LinuxDependencies.at("ElfFiles"))
            declaredFiles.emplace(entry.at("Name").get<std::string>(), entry);
    for (auto const &file : manifest.Files)
    {
        try
        {
            auto elf = inspectPackage(file);
            if (!elf.Elf) throw std::runtime_error("Not a loadable guest ELF");
            if (!manifest.LinuxDependencies.is_null())
            {
                auto declared = declaredFiles.find(file.Name);
                if (declared == declaredFiles.end() || declared->second.at("Soname") != elf.Soname ||
                    declared->second.at("Needed") != elf.Needed || declared->second.at("SearchPaths") != elf.SearchPaths)
                    throw std::runtime_error("Declared ELF dependency metadata differs from package bytes");
            }
            add(file.Name, std::move(elf), true);
        }
        catch (std::exception const &error)
        { result["Errors"].push_back({{"File", file.Name}, {"Error", error.what()}}); }
    }
    std::map<std::string, std::size_t> guestFiles;
    std::map<std::string, Json> cached;
    std::size_t requests = 0;
    for (std::size_t index = 0; index < records.size(); ++index)
    {
        // Copy: discovering transitive guest records can reallocate the vector.
        auto record = records[index];
        for (auto const &needed : record.Elf.Needed)
        {
            if (++requests > 16384 || records.size() > manifest.Files.size() + 2048)
            {
                result["Errors"].push_back({{"File", record.Name}, {"Error", "Static dependency scan bound exceeded"}});
                result["StaticCandidateClosureVerified"] = false;
                return result;
            }
            auto found = providers.find(needed);
            if (found != providers.end())
            {
                if (found->second.size() == 1)
                    result["Resolutions"].push_back({{"Requester", record.Name}, {"Needed", needed},
                        {"Candidate", records[found->second.front()].Name}, {"Source", "Package"}});
                else result["Errors"].push_back({{"File", record.Name}, {"Needed", needed},
                    {"Error", "Ambiguous package ELF providers"}});
                continue;
            }
            auto previous = cached.find(needed);
            Json observation;
            if (previous != cached.end()) observation = previous->second;
            else
            {
                // DT_NEEDED pathnames outside the known package projection are
                // reported unresolved rather than read from arbitrary paths.
                if (Component(needed))
                    for (auto directory : {"/lib", "/lib64", "/usr/lib", "/usr/lib64",
                        "/lib/x86_64-linux-gnu", "/usr/lib/x86_64-linux-gnu",
                        "/lib/aarch64-linux-gnu", "/usr/lib/aarch64-linux-gnu"})
                    {
                        auto path = std::string(directory) + "/" + needed;
                        auto candidate = GuestLinux::GpuLibraries::Observe(path.c_str(), false);
                        if (candidate.value("LoadableElf", false) && candidate.value("MachineMatchesGuest", false) &&
                            candidate.value("RootProtectedAncestors", false) && candidate.value("RootOwned", false) &&
                            !candidate.value("OtherUsersCanWrite", true) && candidate.value("StableObservation", false))
                        { observation = std::move(candidate); break; }
                    }
                cached.emplace(needed, observation);
            }
            if (observation.is_null())
            {
                result["Missing"].push_back({{"Requester", record.Name}, {"Needed", needed},
                    {"Reason", Component(needed) ? "No matching protected guest ELF in fixed search scope" :
                        "Dependency pathname is outside supported package projections"}});
                continue;
            }
            auto path = observation.at("ResolvedPath").get<std::string>();
            result["Resolutions"].push_back({{"Requester", record.Name}, {"Needed", needed},
                {"Candidate", path}, {"Source", "ProtectedGuestLibrary"}});
            if (!guestFiles.count(path))
            {
                LinuxElfMetadata elf;
                elf.Elf = true; elf.Soname = observation.at("Soname").get<std::string>();
                elf.Needed = observation.at("Needed").get<std::vector<std::string>>();
                elf.SearchPaths = observation.at("SearchPaths").get<std::vector<std::string>>();
                guestFiles.emplace(path, add(path, std::move(elf), false));
            }
        }
    }
    result["StaticCandidateClosureVerified"] = result["Missing"].empty() && result["Errors"].empty();
    return result;
}
}
#endif
