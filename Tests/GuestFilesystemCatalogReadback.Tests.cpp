#include "../NanaBox/GuestFilesystemCatalogReadback.h"
#include <initializer_list>

int main()
{
    using NanaBox::GuestFilesystemCatalogActionAvailable;
    for(auto action:{"Mount","Unmount","Open"})
        if(GuestFilesystemCatalogActionAvailable(action,false,false,true,"Ready"))return 1;
    if(!GuestFilesystemCatalogActionAvailable("List",false,false,false,"")||
        GuestFilesystemCatalogActionAvailable("List",true,false,false,""))return 2;
    if(!GuestFilesystemCatalogActionAvailable("Open",false,true,true,"Ready")||
        GuestFilesystemCatalogActionAvailable("Open",false,true,true,"Busy"))return 3;
    if(GuestFilesystemCatalogActionAvailable("Unknown",false,true,true,"Ready")||
        GuestFilesystemCatalogActionAvailable("Unmount",false,true,true,"NeedsProvisioning")||
        !GuestFilesystemCatalogActionAvailable("Mount",false,true,true,"Unmounted"))return 4;
}
