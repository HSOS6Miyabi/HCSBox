// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::GuestFilesystemSessionReadiness
{
    template<class Status>
    constexpr bool Candidate(Status const& status) noexcept
    {
        return status.InstancePresent&&status.Initialized&&!status.Completed;
    }

    // Directory accessibility does not replace initialized owner evidence.
    // Read both observations against the same already selected mapping.
    template<class Query,class Probe>
    char const* Observe(Query query,Probe probe,bool verifyNamespace)
    {
        auto before=query();
        if(!verifyNamespace||!Candidate(before)||!probe())return before.Phase();
        auto after=query();
        return Candidate(after)?"Ready":after.Phase();
    }

    // A read-only status request must not ask a running provider to stop.
    template<class Query>
    char const* ObserveSuppressed(Query query,bool previouslyBusy)
    {
        auto status=query();
        if(!status.InstancePresent||status.Completed)return "Unmounted";
        return previouslyBusy?"Busy":"Stopping";
    }

    constexpr bool CanOpen(bool suppressed,bool ready) noexcept
    {
        return !suppressed&&ready;
    }
}
