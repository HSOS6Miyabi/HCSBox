#include "ConsoleReconnectPolicy.h"
#include <iostream>

namespace
{
    struct Case
    {
        char const* Name;
        long Reason;
        long ExtendedReason;
        bool Running;
        bool PowerTransitionPending;
        bool ExplicitModeChange;
        bool Expected;
    };
}

int main()
{
    Case const Cases[] = {
        {"post-login socket close retries", 2308, 0, true, false, false, true},
        {"post-login timeout retries", 264, 0, true, false, false, true},
        {"no-info transport loss retries", 0, 0, true, false, false, true},
        {"server out-of-memory retries", 1032, 6, true, false, false, true},
        {"replacement by another console never steals", 3, 5, true, false, false, false},
        {"replacement remains no-steal during mode change", 1, 5, true, false, true, false},
        {"local user disconnect does not loop", 1, 1, true, false, false, false},
        {"remote user disconnect does not loop", 2, 12, true, false, false, false},
        {"server initiated disconnect does not loop", 3, 1, true, false, false, false},
        {"normal server shutdown does not retry", 3, 25, true, false, false, false},
        {"normal server reboot does not retry", 3, 26, true, false, false, false},
        {"explicit mode change retries local disconnect", 1, 1, true, false, true, true},
        {"stopped runtime blocks retry", 2308, 0, false, false, false, false},
        {"pending power transition blocks retry", 2308, 0, true, true, false, false},
        {"unknown extended reason fails closed", 2308, -1, true, false, false, false},
        {"server denied connection does not retry", 7, 7, true, false, false, false},
    };

    unsigned Failures = 0;
    for (auto const& Test : Cases)
    {
        bool const Actual = NanaBox::ShouldRetryConsoleDisconnect(Test.Reason,
            Test.ExtendedReason, Test.Running, Test.PowerTransitionPending,
            Test.ExplicitModeChange);
        if (Actual == Test.Expected) continue;
        ++Failures;
        std::cerr << "FAIL: " << Test.Name << "; expected " << Test.Expected
            << ", got " << Actual << '\n';
    }

    std::cout << "Console reconnect policy checks: "
        << (sizeof(Cases) / sizeof(Cases[0])) << " cases, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
