// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "PowerTransition.h"
#include <cstdint>

namespace NanaBox
{
    // The production native-save decision loop. Effects own the exact native
    // handles and bounded waiting; this helper never closes them or claims that
    // cancellation succeeded. Native errors return to the caller's HRESULT
    // check; an unresolved accepted operation throws the retained-state fence.
    template<typename Status,typename Submit,typename Wait,typename Result,
        typename Cancel,typename NextBudget,typename Unknown>
    Status SettleNativeProductionSave(Status& outcome,bool& accepted,bool& terminal,
        bool& cancelAttempted,Status& cancelOutcome,Submit submit,Wait wait,
        Result result,Cancel cancel,NextBudget nextBudget,Unknown unknown)
    {
        outcome=submit();
        if(static_cast<std::int32_t>(outcome)<0)
        {
            accepted=false;terminal=true;return outcome;
        }
        accepted=true;terminal=false;
        for(;;)
        {
            std::uint32_t budget=0;
            try {budget=nextBudget();}
            catch(...)
            {
                cancelAttempted=true;cancelOutcome=cancel();
                wait(5000);
                outcome=result();terminal=!unknown(outcome);
                if(!terminal)throw SaveStateNativePending();
                // A late native S_OK is still a successful save. The owner must
                // publish/stop that saved state before deadline recovery.
                return outcome;
            }
            wait(budget);
            outcome=result();terminal=!unknown(outcome);
            if(terminal)return outcome;
        }
    }
}
