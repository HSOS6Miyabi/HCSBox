#include "../NanaBox/CheckpointManagerReadback.h"

int main()
{
    NanaBox::CheckpointManagerReadback list;
    if(list.Fresh() || list.Allows(false,false,true) || !list.Allows(true,false,false)) return 1;
    list.RecordFresh();
    if(!list.Fresh() || !list.Allows(false,false,true) || list.Allows(false,false,false)) return 2;
    if(list.Allows(true,true,true) || list.Allows(false,true,true)) return 3;
    list.Invalidate();
    if(list.Allows(false,false,true) || !list.Allows(true,false,true)) return 4;
    list.RecordFresh();
    if(!list.Allows(false,false,true)) return 5;
}
