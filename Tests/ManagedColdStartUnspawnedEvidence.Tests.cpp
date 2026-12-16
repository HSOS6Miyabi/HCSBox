#include "../NanaBox/ManagedColdStartRecovery.h"

int main()
{
    using namespace NanaBox::ManagedColdStartRecovery;
    Witness prepared{Stage::Prepared,"ticket","ready",1,0,0};
    if(!SameUnspawnedEvidence(prepared,prepared))return 1;
    auto fresh=prepared;fresh.Phase=Stage::Invoking;
    if(SameUnspawnedEvidence(prepared,fresh))return 2;
    fresh.Phase=Stage::Spawned;fresh.Pid=9;fresh.Creation=10;
    if(SameUnspawnedEvidence(prepared,fresh)||SameUnspawnedEvidence(fresh,fresh))return 3;
    fresh=prepared;fresh.Pid=9;
    if(SameUnspawnedEvidence(prepared,fresh))return 4;
    fresh=prepared;fresh.Creation=10;
    if(SameUnspawnedEvidence(prepared,fresh))return 5;
    fresh=prepared;fresh.Phase=Stage::Rejected;
    if(SameUnspawnedEvidence(prepared,fresh)||!SameUnspawnedEvidence(fresh,fresh))return 6;
    auto invoking=prepared;invoking.Phase=Stage::Invoking;
    if(ResolveFailure(fresh,invoking)!=Resolution::Stopped)return 7;
}
