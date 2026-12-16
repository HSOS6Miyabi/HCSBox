#include "../NanaBox/HcnLiveInventoryEvidence.h"
using namespace NanaBox::HcnLiveInventoryEvidence;
int main()
{
    constexpr Ticket request{2,10,100};
    static_assert(ReadDelayMilliseconds(0)==300);
    static_assert(ReadDelayMilliseconds(3)==2400);
    static_assert(ReadDelayMilliseconds(200)==19200);
    static_assert(Evaluate(request,{2,10,100},true,false,true)==Result::ApplyInventory);
    static_assert(Evaluate(request,{2,10,100},true,false,false)==Result::InvalidateInventory);
    static_assert(Evaluate(request,{2,10,100},true,true,true)==Result::RetryRead);
    static_assert(Evaluate(request,{2,10,101},true,false,true)==Result::RetryRead);
    static_assert(Evaluate(request,{2,11,100},true,false,true)==Result::RetryRead);
    static_assert(Evaluate(request,{2,11,101},false,true,true)==Result::InvalidateTransport);
    static_assert(Evaluate(request,{3,11,101},false,true,true)==Result::RetiredSubscription);
}
