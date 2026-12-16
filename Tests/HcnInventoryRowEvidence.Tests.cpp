#include "../NanaBox/HcnInventoryRowEvidence.h"
using namespace std::literals;
using namespace NanaBox::HcnInventoryRowEvidence;
int main()
{
    static_assert(Failure("Network",0x803b0001u,true)=="NotFoundAtRead"sv);
    static_assert(Failure("Endpoint",0x803b0002u,true)=="NotFoundAtRead"sv);
    static_assert(Failure("Endpoint",0x803b0001u,true)=="Unverified"sv);
    static_assert(Failure("Network",0x803b0001u,false)=="Unverified"sv);
    static_assert(Failure("Route",0x803b0001u,true)=="Unverified"sv);
    static_assert(Failure("Network",0x80070005u,true)=="Unverified"sv);
    static_assert(!Selectable(true,false,false,true));
    static_assert(!Selectable(false,true,false,true));
    static_assert(!Selectable(true,true,true,true));
    static_assert(!Selectable(false,true,true,false));
    static_assert(Selectable(false,true,true,true));
    static_assert(Selectable(false,false,false,true));
}
