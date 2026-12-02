// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
namespace NanaBox
{
    // Production calls these same steps. Exceptions retain the completed steps
    // and prevent source resume; no deletion or lease release is fabricated.
    template<typename State,typename Owner,typename Reference,typename Remove,typename Release>
    void CompleteFailedProductionSaveCleanup(State& state,Owner owner,Reference reference,Remove remove,Release release)
    {
        if(state.TargetReferenceReleased)return;
        owner();reference();state.TargetReferenceVerified=true;
        if(!state.TargetDeleted){remove();state.TargetDeleted=true;}
        release();state.TargetReferenceReleased=true;
    }
}
