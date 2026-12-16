// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::GuestFilesystemReadyWitness
{
    template<class Binding>
    bool Matches(Binding const& observed,Binding const* current,bool sameMapping,bool suppressed)
    {
        return current&&observed==*current&&sameMapping&&!suppressed;
    }

    template<class ReadyRows,class Confirm,class MatchesSnapshot>
    bool Revalidate(ReadyRows const& ready,Confirm confirm,MatchesSnapshot matches)
    {
        if(ready.empty())return true;
        auto const fresh=confirm();
        return matches(fresh,ready);
    }
}
