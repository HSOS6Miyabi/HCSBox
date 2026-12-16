#include "../NanaBox/CpuGroupInventoryReadback.h"
using namespace NanaBox;
int main()
{
    if(CpuGroupInventoryActionAvailable(false,false,false,false,true))return 1;
    if(!CpuGroupInventoryActionAvailable(false,false,true,false,true))return 2;
    if(CpuGroupInventoryActionAvailable(false,false,true,true,true)||
        CpuGroupInventoryActionAvailable(false,false,true,false,false))return 3;
    if(CpuGroupInventoryActionAvailable(true,false,true,false,true)||
        CpuGroupInventoryActionAvailable(false,true,true,false,true))return 4;
    if(!CpuGroupUnassignAvailable(false,false,true)||CpuGroupUnassignAvailable(true,false,true)||
        CpuGroupUnassignAvailable(false,true,true)||CpuGroupUnassignAvailable(false,false,false))return 5;
}
