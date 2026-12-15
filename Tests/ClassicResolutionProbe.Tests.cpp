// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "ClassicResolutionProbe.h"

#include <cassert>
#include <iostream>

using Probe = NanaBox::ClassicResolutionProbe;
using State = Probe::State;

int main()
{
    Probe probe;
    probe.ResetConnection();
    probe.Login(true, 100);
    assert(!probe.Begin(1280, 720, 300)); // no initial guest size yet
    assert(!probe.Observe(-1, 720, 300));
    assert(!probe.Begin(1280, 720, 300)); // invalid event is not readback
    assert(!probe.Observe(1024, 768, 300));
    assert(!probe.Begin(9000, 720, 300));
    assert(probe.Begin(1280, 720, 300));
    assert(probe.Status() == State::Pending && probe.NeedsTick());
    assert(!probe.Select(true, 350)); // debounce duplicate retries
    probe.Login(true, 350); // duplicate ActiveX event must not re-arm
    assert(!probe.Begin(1366, 768, 1000));
    assert(!probe.Observe(1366, 768, 2000)); // wrong readback
    assert(!probe.Poll(3299));
    assert(!probe.Observe(1280, 720, 3300)); // late reply
    assert(probe.Poll(3300));
    assert(probe.Status() == State::Unavailable && probe.RetryRequired() && !probe.NeedsTick());

    // Saving the marker and reopening a console must not send another
    // unprompted resize, even after the new connection reports a size.
    Probe reopened;
    reopened.RestoreRetryRequired(probe.RetryRequired());
    assert(reopened.Status() == State::Unavailable);
    assert(!reopened.Observe(1024, 768, 4000)); // may precede login
    reopened.Login(true, 4050);
    assert(!reopened.Begin(1280, 720, 5000));
    assert(reopened.Select(true, 5000)); // explicit Retry
    assert(reopened.RetryRequired()); // an API request is not confirmation
    assert(!reopened.Begin(1280, 720, 5199));
    assert(reopened.Begin(1280, 720, 5200));
    assert(reopened.Observe(1280, 720, 5500));
    assert(reopened.Status() == State::Confirmed && !reopened.RetryRequired());
    assert(!reopened.Begin(1600, 900, 5699));
    assert(reopened.Begin(1600, 900, 5700));
    assert(reopened.Fail());
    assert(reopened.RetryRequired());

    // An interrupted connection or intentional switch to fit/manual is
    // unlike a failed request. There is no negative evidence to remember.
    Probe interrupted;
    interrupted.Login(true, 1);
    interrupted.Observe(1024, 768, 200);
    assert(interrupted.Begin(1280, 720, 201));
    interrupted.ResetConnection();
    assert(!interrupted.Poll(5000) && !interrupted.RetryRequired());
    interrupted.Login(true, 5000);
    assert(!interrupted.Begin(1280, 720, 5200)); // stale display size not reused
    interrupted.Observe(1024, 768, 5201);
    assert(interrupted.Begin(1280, 720, 5202));
    assert(interrupted.Select(false, 5400));
    assert(!interrupted.Observe(1280, 720, 5500));
    assert(!interrupted.Poll(9999) && !interrupted.RetryRequired());
    assert(!interrupted.Begin(1600, 900, 9999)); // manual/fit remains local

    std::cout << "Classic resolution probe scenarios passed\n";
}
