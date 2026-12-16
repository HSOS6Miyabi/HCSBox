// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WindowsPlan9StartupPolicy.h"
#include <cassert>

using namespace NanaBox::WindowsPlan9StartupPolicy;
using namespace std::chrono_literals;
int main()
{
    auto launched=Clock::time_point{}+200s;
    Startup startup;
    startup.Begin(launched);
    assert(startup.Observe(launched+11999ms,Child::Running,false)==Decision::Awaiting);
    assert(startup.Observe(launched+12s,Child::Unknown,false)==Decision::Unknown);
    assert(startup.Observe(launched+12s,Child::Running,false)==Decision::RequestCooperativeStop);
    // Failed or deferred delivery is retryable; it does not release ownership.
    assert(startup.Observe(launched+13s,Child::Running,false)==Decision::RequestCooperativeStop);
    startup.StopWasRequested();
    assert(startup.CancellationPending());
    assert(startup.Observe(launched+13s,Child::Running,false)==Decision::StopPending);
    assert(startup.Observe(launched+14s,Child::Running,true)==Decision::StopPending);
    assert(startup.Observe(launched+15s,Child::Unknown,false)==Decision::Unknown);
    assert(startup.Observe(launched+16s,Child::Exited,false)==Decision::Retired);
    Startup serving;
    serving.Begin(launched);
    assert(serving.Observe(launched+1s,Child::Running,true)==Decision::Ready);
    assert(serving.Observe(launched+13s,Child::Running,false)==Decision::LostReadiness);
    assert(!serving.CancellationPending());
    assert(serving.Observe(launched+14s,Child::Running,true)==Decision::Ready);
}
