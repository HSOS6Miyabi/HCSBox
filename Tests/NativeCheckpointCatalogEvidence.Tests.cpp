#include "../NanaBox/NativeCheckpointCatalogEvidence.h"
using namespace NanaBox;
using E=OnlineCheckpointCatalogEvidence;
int main()
{
    using C=ProductionContinuationCatalogEvidence;
    using A=LostProductionContinuationAction;
    static_assert(ClassifyLostProductionContinuation(false,false,C::MatchingPublication)==A::Preserve);
    static_assert(ClassifyLostProductionContinuation(false,true,C::NotReported)==A::VerifyCatalog);
    static_assert(ClassifyLostProductionContinuation(false,true,C::Mismatch)==A::VerifyCatalog);
    static_assert(ClassifyLostProductionContinuation(true,false,C::Mismatch)==A::VerifyCatalog);
    static_assert(ClassifyLostProductionContinuation(false,true,C::MatchingPublication)==A::ObserveReceipt);
    static_assert(ClassifyLostProductionContinuation(true,false,C::MatchingPublication)==A::FinishJournal);
    static_assert(ClassifyOnlineCheckpointCatalog(7,7,false,false)==E::AtBaseRevision);
    static_assert(ClassifyOnlineCheckpointCatalog(7,7,true,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,true,true)==E::PublishedEntry);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,true,false)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,false,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,9,true,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(UINT64_MAX,0,true,true)==E::Conflict);
}
