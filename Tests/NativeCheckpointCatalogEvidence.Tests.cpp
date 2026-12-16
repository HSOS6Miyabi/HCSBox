#include "../NanaBox/NativeCheckpointCatalogEvidence.h"
using namespace NanaBox;
using E=OnlineCheckpointCatalogEvidence;
int main()
{
    static_assert(ClassifyOnlineCheckpointCatalog(7,7,false,false)==E::AtBaseRevision);
    static_assert(ClassifyOnlineCheckpointCatalog(7,7,true,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,true,true)==E::PublishedEntry);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,true,false)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,8,false,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(7,9,true,true)==E::Conflict);
    static_assert(ClassifyOnlineCheckpointCatalog(UINT64_MAX,0,true,true)==E::Conflict);
}
