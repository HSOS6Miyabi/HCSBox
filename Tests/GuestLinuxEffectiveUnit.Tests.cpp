#include "../GuestTool/GuestPackageLinux.h"
#include <cassert>
int main()
{
    std::string valid="DropInPaths=\nNeedDaemonReload=no\nLoadState=loaded\n"
        "FragmentPath=/etc/systemd/system/nanabox-guest-maintenance@.service\n";
    assert(GuestMaintenanceEffectiveProperties(valid));
    assert(!GuestMaintenanceEffectiveProperties(valid+"DropInPaths=\n"));
    assert(!GuestMaintenanceEffectiveProperties(valid.substr(1)));
    assert(!GuestMaintenanceEffectiveProperties(valid.substr(0,valid.size()-1)));
    assert(!GuestMaintenanceEffectiveProperties("DropInPaths=/etc/systemd/system/override.conf\n"+valid.substr(13)));
    auto replace=[&](std::string from,std::string to){auto data=valid; data.replace(data.find(from),from.size(),to);return data;};
    assert(!GuestMaintenanceEffectiveProperties(replace("LoadState=loaded","LoadState=masked")));
    assert(!GuestMaintenanceEffectiveProperties(replace("NeedDaemonReload=no","NeedDaemonReload=yes")));
    assert(!GuestMaintenanceEffectiveProperties(replace("/etc/systemd/system/","/run/systemd/system/")));
}
