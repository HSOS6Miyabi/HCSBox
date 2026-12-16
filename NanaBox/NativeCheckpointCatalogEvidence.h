// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <limits>

namespace NanaBox
{
    enum class OnlineCheckpointCatalogEvidence { NotReported, AtBaseRevision, PublishedEntry, Conflict };

    // Catalog-only evidence. This never clears a recovery fence or verifies
    // configuration bytes, HCS attachments, or guest execution.
    constexpr OnlineCheckpointCatalogEvidence ClassifyOnlineCheckpointCatalog(
        std::uint64_t base,std::uint64_t current,bool lastOperationMatches,bool entryAndDisksMatch) noexcept
    {
        using Evidence=OnlineCheckpointCatalogEvidence;
        if(base==(std::numeric_limits<std::uint64_t>::max)())return Evidence::Conflict;
        if(!lastOperationMatches&&current==base)return Evidence::AtBaseRevision;
        if(lastOperationMatches&&current==base+1&&entryAndDisksMatch)return Evidence::PublishedEntry;
        return Evidence::Conflict;
    }

    inline char const* OnlineCheckpointCatalogEvidenceName(OnlineCheckpointCatalogEvidence evidence) noexcept
    {
        switch(evidence)
        {
        case OnlineCheckpointCatalogEvidence::AtBaseRevision:return "AtBaseRevision";
        case OnlineCheckpointCatalogEvidence::PublishedEntry:return "PublishedEntry";
        case OnlineCheckpointCatalogEvidence::Conflict:return "Conflict";
        default:return "NotReported";
        }
    }
}
