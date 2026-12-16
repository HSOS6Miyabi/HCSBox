// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/SerialRelayPowerPolicy.h"
#include <cassert>

using NanaBox::SerialRelayPowerPolicy::ShouldSuspend;

int main()
{
    for(unsigned flags=0;flags!=16;++flags)
        assert(ShouldSuspend(flags&1,flags&2,flags&4,flags&8)==(flags!=3));
    // Embedded console opened while paused, then resumed, then stopped.
    assert(ShouldSuspend(true,true,true,false));
    assert(!ShouldSuspend(true,true,false,false));
    assert(ShouldSuspend(true,true,false,true));
    assert(ShouldSuspend(true,false,false,false));
    // A stale UI observation may not restart input after worker loss.
    assert(ShouldSuspend(false,true,false,false));
}
