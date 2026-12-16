// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::GuestFilesystemReconcileGeneration
{
    // Discovery may take several RPC pages. Do not commit an old result after
    // protected installation metadata changed while the reply was in flight.
    template<class Generation,class Discover,class UnderGate,class Apply>
    bool InspectThenApply(Generation generation,Discover discover,UnderGate underGate,Apply apply)
    {
        auto const before=generation();
        auto const snapshot=discover();
        return underGate([&]
        {
            if(!(before==generation()))return false;
            apply(snapshot);
            return true;
        });
    }
}
