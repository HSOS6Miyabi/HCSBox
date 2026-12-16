// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestLinuxCpuTopology.h"
#include <cassert>
#include <map>

using namespace NanaBox::GuestLinuxCpuTopology;
int main()
{
    auto invalid=[](std::string text){return Parse({State::Observed,std::move(text)}).Status==State::Invalid;};
    auto cpus=Parse({State::Observed,"0-3,7,64-66\n"});
    assert(cpus.Status==State::Observed&&cpus.Count==8&&cpus.Text=="0-3,7,64-66");
    assert(cpus.Ranges.size()==3&&cpus.Ranges.back().Last==66);
    for(auto text:{"3-1\n","3,1\n","0-2,2\n","0,\n","0 1\n","1\n2\n","1-2","-1\n","+1\n","1048576\n","\n","",",1\n","1-2-3\n"})
        assert(invalid(text));
    assert(Parse({State::Observed,std::string(MaximumListBytes+1,'1')}).Status==State::LimitExceeded);
    assert(Parse({State::Observed,"\n"},true).Status==State::Observed);
    assert(Parse({State::NotReported,{}}).Status==State::NotReported);
    assert(Parse({State::Unreadable,{}}).Status==State::Unreadable);
    assert(Parse({State::LimitExceeded,{}}).Status==State::LimitExceeded);

    std::map<std::string,Input> sysfs={
        {"/sys/devices/system/cpu/online",{State::Observed,"0-3,7,64-66\n"}},
        {"/sys/devices/system/node/online",{State::Observed,"0,2,9\n"}},
        {"/sys/devices/system/node/node0/cpulist",{State::Observed,"0-3,7\n"}},
        {"/sys/devices/system/node/node2/cpulist",{State::Observed,"\n"}}
    };
    unsigned reads=0;
    auto reader=[&](std::string const& path)
    {
        ++reads;
        if(auto item=sysfs.find(path);item!=sysfs.end())return item->second;
        return Input{State::NotReported,{}};
    };
    auto result=Inspect(reader);
    assert(reads==5&&result.OnlineCpus.Count==8&&result.Numa==State::Partial);
    assert(result.Nodes.size()==3&&result.Nodes[0].Cpus.Count==5);
    assert(result.Nodes[1].Id==2&&result.Nodes[1].Cpus.Status==State::Observed&&result.Nodes[1].Cpus.Count==0);
    assert(result.Nodes[2].Id==9&&result.Nodes[2].Cpus.Status==State::NotReported);
    sysfs["/sys/devices/system/node/node9/cpulist"]={State::Observed,"64-66\n"};
    result=Inspect(reader);
    assert(result.Numa==State::Observed&&result.Nodes[2].Cpus.Count==3);
    sysfs["/sys/devices/system/node/online"]={State::Observed,"0-1048575\n"};
    reads=0;
    result=Inspect(reader);
    assert(reads==2&&result.Numa==State::LimitExceeded&&result.Nodes.empty());
    sysfs.erase("/sys/devices/system/node/online");
    result=Inspect(reader);
    assert(result.Numa==State::NotReported&&result.Nodes.empty()&&result.OnlineCpus.Count==8);
}
