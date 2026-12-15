#include "../NanaBox/ManagedColdStartRecovery.h"
#include <cassert>
#include <stdexcept>

using namespace NanaBox::ManagedColdStartRecovery;

int main()
{
    Witness durable{Stage::Prepared, "ticket", "ready", 27, 0, 0};
    auto crash = [&](Stage point, bool returnedProcess, bool publishedIdentity)
    {
        Witness trace = durable;
        trace.Phase = point;
        if (returnedProcess) trace.Pid = 45;
        if (publishedIdentity) trace.Creation = 777;
        return trace;
    };
    assert(ResolveFailure(crash(Stage::Prepared, false, false), durable) == Resolution::Stopped);
    durable.Phase = Stage::Invoking;
    assert(ResolveFailure(crash(Stage::Rejected, false, false), durable) == Resolution::Stopped);
    assert(ResolveFailure(crash(Stage::Invoking, false, false), durable) == Resolution::Reconnecting);
    assert(ResolveFailure(crash(Stage::Spawned, true, false), durable) == Resolution::Reconnecting);
    auto observed = crash(Stage::Spawned, true, true);
    assert(MatchesOwner(durable, observed));
    durable.Pid = observed.Pid;
    durable.Creation = observed.Creation;
    for (auto fault : {0, 1, 2, 3, 4, 5})
    {
        auto bad = observed;
        switch (fault)
        {
        case 0: bad.Ticket += "-foreign"; break;
        case 1: bad.Ready += "-foreign"; break;
        case 2: ++bad.Sequence; break;
        case 3: ++bad.Pid; break;
        case 4: ++bad.Creation; break;
        case 5: bad.Creation = 0; break;
        }
        assert(!MatchesOwner(durable, bad));
    }
    auto another = durable;
    another.Sequence++;
    assert(ResolveFailure(observed, another) == Resolution::Preserve);
    assert(MatchesOwner(durable, observed));
}
