#include "../NanaBox/HcsProcessReconnectCursor.h"
#include <cassert>
int main()
{
    using NanaBox::HcsWorkflows::ExactRuntimeReply;
    using NanaBox::HcsWorkflows::PreserveSessionIndex;
    using NanaBox::HcsWorkflows::ReleasedSessionActionAvailable;
    static_assert(ExactRuntimeReply("running-owner","running-owner"));
    static_assert(!ExactRuntimeReply("running-owner","old-owner"));
    static_assert(!ExactRuntimeReply("running-owner",""));
    static_assert(!ExactRuntimeReply("",""));
    static_assert(PreserveSessionIndex(3)==3);
    static_assert(PreserveSessionIndex(-1)==-1);
    static_assert(ReleasedSessionActionAvailable(true,"Read"));
    static_assert(!ReleasedSessionActionAvailable(true,"Terminate"));
    static_assert(!ReleasedSessionActionAvailable(true,"Write"));
    static_assert(ReleasedSessionActionAvailable(false,"Write"));
    using NanaBox::HcsWorkflows::ReconnectInputCursor;
    ReconnectInputCursor first, wrongSession;
    assert(!first.Expected());
    first.Observe(false, true, 999);
    assert(!first.Expected());
    first.Observe(true, true, 128);
    assert(first.Expected() == 128 && !wrongSession.Expected());
    first.Observe(true, true, 180);
    first.Observe(true, true, 128);
    assert(first.Expected() == 180);
    first.Invalidate();
    first.Observe(true, true, 128);
    assert(!first.Expected());
    first.Observe(true, true, 180);
    assert(first.Expected() == 180);
    first.Observe(true, false, 180);
    assert(!first.Expected());
    first.Observe(true, true, 180);
    assert(!first.Expected());
    wrongSession.Observe(true, true, 0);
    assert(wrongSession.Expected() == 0);
}
