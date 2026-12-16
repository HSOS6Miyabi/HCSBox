// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GpuPciSelection.h"
#include <iostream>
using namespace NanaBox;
using namespace NanaBox::GpuPciSelection;
template<class F> bool Reject(F&& f){try{f();}catch(std::invalid_argument const&){return true;}return false;}
int main()
{
    int failures=0,calls=0;
    auto check=[&](bool ok,char const* label){if(!ok){std::cerr<<label<<'\n';++failures;}};
    VirtualPciConfiguration physical;
    physical.Devices["device"].Functions.push_back({"PCI\\VEN_1234&DEV_0001\\A",0,{}});
    SelectedInterfaces selected{{"InterfaceA",7}};
    std::vector<std::string> catalog{"interfacea","unselected"};
    auto other=[&](std::string const& path){++calls;check(path=="interfacea","use catalog spelling and no unrelated probe");return "PCI\\VEN_1234&DEV_0001\\B";};
    auto same=[](std::string const&){return "pci\\ven_1234&dev_0001\\a";};
    check(Observe({},physical,catalog,other).empty()&&calls==0,"do not probe implicit/empty GPU selection");
    check(Observe(selected,{},catalog,other).empty()&&calls==0,"do not probe GPU-PV alone");
    auto observed=Observe(selected,physical,catalog,other);
    check(observed.size()==1&&calls==1,"resolve unique present interface only");
    check(Reject([&]{Observe(selected,physical,catalog,same);}),"exact shared PnP node fails");
    check(Reject([&]{Observe(selected,physical,{},other);}),"missing selected interface fails");
    check(Reject([&]{Observe(selected,physical,{"InterfaceA","interfacea"},other);}),"ambiguous host matches fail");
    check(Reject([&]{Observe({{"InterfaceA",0},{"interfacea",1}},physical,catalog,other);}),"duplicate selected interface aliases fail");
    check(Reject([&]{Observe(selected,physical,catalog,[](std::string const&){return "";});}),"unresolved host identity fails");
    auto changed=Observe(selected,physical,catalog,[](std::string const&){return "PCI\\VEN_1234&DEV_0001\\C";});
    check(observed!=changed,"resolved identity changed before VM-create boundary");
    return failures?1:0;
}
