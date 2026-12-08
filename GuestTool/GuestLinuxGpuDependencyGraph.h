// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <nlohmann/json.hpp>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace NanaBox::GuestLinux::GpuLibraries
{
    template<class Observer>
    inline nlohmann::json DiagnoseLiveDependencies(nlohmann::json const& libraries, Observer const& observe)
    {
        using Json = nlohmann::json;
        Json result = {{"Version",1},{"Method","Static ELF candidate availability"},
            {"SearchScope","Observed GPU ELF roots and fixed trusted guest library locations; no environment or RPATH search"},
            {"Files",Json::array()},{"Resolutions",Json::array()},{"Missing",Json::array()},{"Errors",Json::array()},
            {"LoaderResolutionVerified",false},{"GuestAbiCompatibilityVerified",false},
            {"DynamicLoadDependencyClosureVerified",false},{"GpuWorkloadTested",false},
            {"Executed",false},{"DynamicallyLoaded",false},{"DiagnosticOnly",true}};
        std::vector<Json> queue;
        std::set<std::string> seen;
        auto trusted = [](Json const& item) { return item.is_object() && item.value("LoadableElf",false) &&
            item.value("MachineMatchesGuest",false) && item.value("ObservationTrusted",false) && item.value("StableObservation",false); };
        auto add = [&](Json const& item) {
            auto path = item.at("ResolvedPath").get<std::string>();
            if (seen.count(path)) return;
            if (queue.size() >= 128)
            {
                if (!result.value("RecordLimitExceeded",false))
                    result["Errors"].push_back({{"Error","Static live dependency record bound exceeded"}});
                result["RecordLimitExceeded"]=true;
                return;
            }
            seen.insert(path); queue.push_back(item); result["Files"].push_back(item);
        };
        for (auto const& item : libraries)
        {
            if (trusted(item)) add(item);
            else result["Errors"].push_back({{"File",item.at("Path")},{"Error","GPU root ELF is unavailable, untrusted, unstable or incompatible with guest architecture"}});
        }
        std::size_t requests = 0;
        std::map<std::string,Json> cache;
        for (std::size_t index=0; index<queue.size(); ++index)
        {
            auto record = queue[index];
            for (auto const& entry : record.at("Needed"))
            {
                auto needed = entry.get<std::string>();
                if (++requests>512 || queue.size()>128)
                { result["Errors"].push_back({{"Error","Static live dependency scan bound exceeded"}}); result["StaticCandidateClosureVerified"]=false; return result; }
                auto found = cache.find(needed); Json observation;
                if (found!=cache.end()) observation=found->second;
                else
                {
                    // Never follow absolute DT_NEEDED paths or environment/RPATH directories.
                    bool component = !needed.empty() && needed!="." && needed!=".." && needed.find('/')==std::string::npos && needed.find('\\')==std::string::npos && needed.find('\0')==std::string::npos;
                    if (component)
                        for (auto directory : {"/usr/lib/wsl/lib","/lib","/lib64","/usr/lib","/usr/lib64",
                            "/lib/x86_64-linux-gnu","/usr/lib/x86_64-linux-gnu","/lib/aarch64-linux-gnu","/usr/lib/aarch64-linux-gnu"})
                        {
                            auto path=std::string(directory)+"/"+needed;
                            auto candidate=observe(path);
                            if (trusted(candidate)) { observation=std::move(candidate); break; }
                        }
                    cache.emplace(needed,observation);
                }
                if (observation.is_null())
                    result["Missing"].push_back({{"Requester",record.at("ResolvedPath")},{"Needed",needed},{"Reason","No matching trusted ELF candidate in fixed search scope"}});
                else
                {
                    result["Resolutions"].push_back({{"Requester",record.at("ResolvedPath")},{"Needed",needed},{"Candidate",observation.at("ResolvedPath")}});
                    add(observation);
                }
            }
        }
        if (queue.empty()) result["Errors"].push_back({{"Error","No trusted GPU ELF roots observed"}});
        result["StaticCandidateClosureVerified"]=result["Missing"].empty() && result["Errors"].empty();
        return result;
    }
}
