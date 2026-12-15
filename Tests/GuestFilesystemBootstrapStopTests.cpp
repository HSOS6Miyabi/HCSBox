// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestFilesystemBootstrapStopPolicy.h"
#include <cassert>
#include <stdexcept>
#include <vector>

using namespace NanaBox::GuestFilesystemHosted;
using namespace std::chrono;

static void Check(std::vector<StopEventState> sequence, milliseconds budget,
    StopEventState result, milliseconds expectedWait)
{
    steady_clock::time_point instant{};
    const auto deadline=instant+budget;
    auto current=sequence.begin();
    const auto actual=WaitForBootstrapStopEvent([&]{return instant;},deadline,[&]
    {
        assert(current!=sequence.end());
        return *current++;
    },[&](auto delay){assert(delay<=milliseconds(50));instant+=delay;});
    assert(actual==result);
    assert(current==sequence.end());
    assert(duration_cast<milliseconds>(instant.time_since_epoch())==expectedWait);
}
int main()
{
    using S=StopEventState;
    Check({S::Ready},milliseconds(100),S::Ready,milliseconds(0));
    Check({S::Starting,S::Starting,S::Ready},milliseconds(150),S::Ready,milliseconds(100));
    Check({S::Starting,S::Retired},milliseconds(100),S::Retired,milliseconds(50));
    Check({S::Starting,S::Starting,S::Starting},milliseconds(75),S::Starting,milliseconds(75));
    const auto now=steady_clock::now();
    try
    {
        WaitForBootstrapStopEvent([&]{return now;},now+seconds(1),[]()->S
        {
            throw std::runtime_error("protected event access denied");
        },[](auto){assert(false);});
        assert(false);
    }
    catch(std::runtime_error const&) {}
}
