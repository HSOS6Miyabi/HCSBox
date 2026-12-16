// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <type_traits>

namespace NanaBox::WinFspWriteObservation
{
    // Preserve the original callback error when authoritative metadata is
    // missing. This observer must not retry or mutate the opened file.
    template<class Count,class Refresh,class Report>
    void RefreshAfterAcknowledgement(Count bytes,Refresh refresh,Report report)
    {
        static_assert(std::is_nothrow_invocable_v<Report&,Count>);
        try {refresh();}
        catch(...)
        {
            if(bytes)report(bytes);
            throw;
        }
    }
}
