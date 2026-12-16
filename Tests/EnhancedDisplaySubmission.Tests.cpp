#include "../NanaBox/EnhancedDisplaySubmission.h"

int main()
{
    using namespace NanaBox;
    EnhancedDisplaySubmission memo;
    EnhancedDisplayRequest a{4,800,600,100}, b{4,900,600,100},
        c{5,900,600,100}, scaled{5,900,600,125};
    if (!memo.Begin(a) || memo.Begin(b)) return 1;
    memo.Complete(a,a,false);
    if (!memo.Begin(a)) return 2;
    memo.Complete(a,a,true);
    if (memo.Begin(a) || !memo.Begin(b)) return 3;
    // The viewport returned to A while B was in flight; re-submit A now.
    memo.Complete(b,a,true);
    if (!memo.Begin(a)) return 4;
    if (!memo.Begin(c)) return 5;
    memo.Complete(a,c,true);
    if (memo.Begin(scaled)) return 6;
    memo.Complete(c,c,true);
    if (memo.Begin(c) || !memo.Begin(scaled)) return 7;
    memo.Complete(scaled,scaled,true);
    if (memo.Begin(scaled)) return 8;
}
