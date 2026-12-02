// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <optional>
#include <initializer_list>

namespace NanaBox::GpuDeployment
{
enum class PackageStorageCandidate { ProgramData, ProgramFiles };

// Probe performs read-only trust/conflict checks and retains successful pins.
// Creation and export happen only after selection, outside this helper: errors
// during either operation must never trigger a retry at another destination.
template<class Probe>
std::optional<PackageStorageCandidate> SelectPackageStorage(Probe &&probe)
{
    for (auto candidate : {PackageStorageCandidate::ProgramData, PackageStorageCandidate::ProgramFiles})
        if (probe(candidate)) return candidate;
    return std::nullopt;
}
}
