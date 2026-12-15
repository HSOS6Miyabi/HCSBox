// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <chrono>

namespace NanaBox::GuestFilesystemHosted
{
    enum class StopEventState { Starting, Ready, Retired };

    // Launcher can publish an instance before its protected stop event exists.
    // Failures other than absence are propagated by the probe (fail closed).
    template<class NowClock, class Probe, class Wait>
    StopEventState WaitForBootstrapStopEvent(NowClock now,
        decltype(now()) deadline, Probe probe, Wait wait)
    {
        using namespace std::chrono;
        for (;;)
        {
            const auto state=probe();
            if(state!=StopEventState::Starting)return state;
            const auto remaining=ceil<milliseconds>(deadline-now());
            if(remaining<=milliseconds::zero())return StopEventState::Starting;
            wait((std::min)(remaining,milliseconds(50)));
        }
    }
}
