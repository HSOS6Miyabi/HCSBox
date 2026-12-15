// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HcnPortReservationOutcome.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
using namespace NanaBox::HcnPortReservation;
int main(int argc,char** argv)
{
    unsigned n=0,fail=0;
    auto check=[&](bool ok,char const* label){++n;if(!ok){++fail;std::cerr<<"FAIL: "<<label<<'\n';}};
    auto run=[](std::uint32_t status,int handle){
        return Acquire<int>([&](int* out){*out=handle;return status;},[](int h){return h>0;});
    };
    auto owned=run(0,4);
    check(owned.State==Outcome::Owned&&owned.Value==4,"exact success and usable handle establish ownership");
    for(auto h:{0,-1})
    {
        auto unproven=run(0,h);
        check(unproven.State==Outcome::Unavailable&&unproven.OwnershipUnverified&&unproven.Status==Unexpected&&
            unproven.Value==0,"success without a real handle must never be cached");
    }
    for(auto status:{PortAlreadyExists,AddressInUse})
    {
        auto conflict=run(status,0);
        check(conflict.State==Outcome::Conflict&&conflict.Status==status&&!conflict.OwnershipUnverified,
            "named conflict codes only");
    }
    auto infrastructure=run(0x80070005u,0);
    check(infrastructure.State==Outcome::Unavailable&&infrastructure.Status==0x80070005u&&!infrastructure.OwnershipUnverified,
        "access error is not a port collision");
    auto contradictory=run(PortAlreadyExists,9);
    check(contradictory.State==Outcome::Unavailable&&contradictory.Value==0&&contradictory.OwnershipUnverified,
        "conflict and a non-null opaque result quarantine the owner without releasing the value");
    auto failedWithInvalidSentinel=run(PortAlreadyExists,-1);
    check(failedWithInvalidSentinel.State==Outcome::Unavailable&&failedWithInvalidSentinel.Value==0&&
        failedWithInvalidSentinel.OwnershipUnverified,"non-null invalid sentinel on failure is also contradictory");
    auto ambiguousSuccess=run(1,9);
    check(ambiguousSuccess.State==Outcome::Unavailable&&ambiguousSuccess.Status==Unexpected&&
        ambiguousSuccess.OwnershipUnverified,"ambiguous success flag cannot confer ownership");
    if(argc!=2)return 2;
    std::ifstream worker(argv[1]);std::ostringstream text;text<<worker.rdbuf();auto source=text.str();
    auto has=[&](char const* phrase){return source.find(phrase)!=std::string::npos;};
    check(has("auto attempt=AcquireNativeReservation([&](HANDLE* handle)")&&
          has("auto attempt=AcquireExclusivePort(key)")&&has("auto attempt=AcquireExclusivePort(Key)")&&
          has("auto attempt=AcquireExclusivePort(Port)"),"range, explicit, bind and observed-listener paths use the gate");
    check(has("attempt.State!=HcnPortReservation::Outcome::Owned)return 2;")&&
          has("ReservationOwnershipUnverified.store(true)")&&has("ReservationOwnershipUnverified.load())"),
        "unknown reservation never produces a bind acknowledgement or verified synchronization");
    auto begin=source.find("auto AcquireNativeReservation(Allocate allocate)");
    auto end=source.find("auto AcquireExclusivePort",begin);
    check(begin!=std::string::npos&&end!=std::string::npos&&
        source.substr(begin,end-begin).find("Release(")==std::string::npos,
        "production wrapper cannot release an opaque unowned result");
    std::cout<<"HCN reservation outcome: "<<n<<" checks, "<<fail<<" failures\n";
    return fail?1:0;
}
