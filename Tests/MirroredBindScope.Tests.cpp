// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/MirroredBindScope.h"
#include <cassert>
using namespace NanaBox::MirroredBindScope;
using Frame=std::array<unsigned char,20>;
constexpr Frame V4(unsigned char a,unsigned char b,unsigned char c,unsigned char d)
{
    return {Tcp,4,0x12,0x34,a,b,c,d};
}
constexpr Frame Mapped(unsigned char a,unsigned char b,unsigned char c,unsigned char d)
{
    Frame result{Tcp,6,0x12,0x34};
    result[14]=255;result[15]=255;result[16]=a;result[17]=b;result[18]=c;result[19]=d;
    return result;
}
int main()
{
    static_assert(Classify({},false).Kind==Scope::NoReservation);
    for(bool loopback:{false,true})
    {
        for(auto plain:{V4(127,0,0,1),V4(127,0,0,2),V4(169,254,1,1),V4(224,0,0,1),V4(0,0,0,0),V4(192,0,2,1)})
        {
            auto mapped=Mapped(plain[4],plain[5],plain[6],plain[7]);
            auto one=Classify(plain,loopback),two=Classify(mapped,loopback);
            assert(one.Kind==two.Kind&&one.Protocol==two.Protocol&&one.Port==two.Port);
        }
    }
    static_assert(Classify(Mapped(127,0,0,1),false).Kind==Scope::NoReservation);
    static_assert(Classify(Mapped(127,0,0,1),true).Kind==Scope::SharedPort);
    static_assert(Classify(Mapped(127,0,0,2),true).Kind==Scope::NoReservation);
    static_assert(Classify(Mapped(0,0,0,0),false).Kind==Scope::SharedPort);
    Frame ipv6{Udp,6,0,53};
    assert(Classify(ipv6,false).Kind==Scope::SharedPort);
    ipv6[19]=1;
    assert(Classify(ipv6,true).Kind==Scope::NoReservation);
    ipv6[4]=0xfe;ipv6[5]=0xbf;
    assert(Classify(ipv6,true).Kind==Scope::NoReservation);
    ipv6[5]=0xc0;
    assert(Classify(ipv6,true).Kind==Scope::SharedPort);
    ipv6[4]=0xff;
    assert(Classify(ipv6,true).Kind==Scope::NoReservation);
    auto bad=V4(0,0,0,0);
    bad[19]=1;
    assert(Classify(bad,true).Kind==Scope::Invalid);
    bad=V4(0,0,0,0);bad[0]=0;
    assert(Classify(bad,true).Kind==Scope::Invalid);
    bad=V4(0,0,0,0);bad[2]=bad[3]=0;
    assert(Classify(bad,true).Kind==Scope::Invalid);
}
