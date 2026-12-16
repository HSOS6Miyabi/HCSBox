// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <chrono>

namespace NanaBox::WindowsPlan9StartupPolicy
{
    enum class Child { Running, Exited, Unknown };
    enum class Decision { Awaiting, Ready, LostReadiness, RequestCooperativeStop, StopPending, Retired, Unknown };
    using Clock=std::chrono::steady_clock;
    inline constexpr auto StartupBudget=std::chrono::seconds(12);

    class Startup
    {
        Clock::time_point Deadline{};
        bool WasReady=false,StopRequested=false;
    public:
        constexpr void Begin(Clock::time_point started) noexcept { Deadline=started+StartupBudget; }
        constexpr bool CancellationPending() const noexcept { return StopRequested; }
        constexpr void StopWasRequested() noexcept { StopRequested=true; }
        constexpr void ReadyWasObserved() noexcept { WasReady=true; }

        constexpr Decision Observe(Clock::time_point now,Child child,bool ready) noexcept
        {
            if(child==Child::Exited)return Decision::Retired;
            if(child!=Child::Running)return Decision::Unknown;
            if(StopRequested)return Decision::StopPending;
            if(ready){ReadyWasObserved();return Decision::Ready;}
            if(WasReady)return Decision::LostReadiness;
            return now>=Deadline?Decision::RequestCooperativeStop:Decision::Awaiting;
        }
    };
}
