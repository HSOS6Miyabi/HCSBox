// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/SerialConsoleStatusOrder.h"
#include <cassert>

int main()
{
    NanaBox::SerialConsoleStatusOrder::Status status;
    unsigned resets=0;
    std::string pending;
    auto feed=[&](std::string_view bytes)
    {
        return status.Feed(bytes,[&]{++resets;pending.clear();},[](std::string_view){return 0u;},13u);
    };
    assert(!status.CanSend(false));
    assert(feed("connected\n")==0&&status.CanSend(false)&&resets==1);
    pending="guest before transition";
    assert(!status.CanSend(true)); // already signaled must win over pending input
    assert(feed("wait")==0&&pending.empty()&&!status.CanSend(false)&&resets==2);
    assert(feed("ing\ncon")==0&&!status.CanSend(false)&&resets==3);
    assert(feed("nected\n")==0&&status.CanSend(false)&&resets==3);
    assert(feed("paused\nconnected\nmi")==0&&!status.CanSend(false)&&resets==6);
    assert(feed("ssing\n")==0&&!status.CanSend(false)&&resets==6);
    assert(feed("connected\nunknown\n")==13&&!status.CanSend(false)&&resets==8);
    NanaBox::SerialConsoleStatusOrder::Status bad;
    assert(bad.Feed(std::string(33,'z'),[]{},[](std::string_view){return 0u;},13u)==13&&!bad.CanSend(false));
}
