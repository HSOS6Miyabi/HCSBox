// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/HostDhcpLeaseEvidence.h"
#include <cassert>
#include <map>
#include <type_traits>

using namespace NanaBox::HostNatDhcp::LeaseEvidence;
struct Field
{
    enum Type { Signed, Unsigned, Floating, Boolean, Text } Kind=Signed;
    std::uint64_t Value=0;
    std::string TextValue{};
    bool is_number_integer()const {return Kind==Signed||Kind==Unsigned;}
    bool is_number_unsigned()const {return Kind==Unsigned;}
    template<class T> T get()const
    {
        if constexpr(std::is_same_v<T,std::string>)
        {
            if(Kind!=Text)throw std::invalid_argument("not a string");
            return TextValue;
        }
        else return static_cast<T>(Value);
    }
};
template<class Action> void Reject(Action run)
{
    try {run();}
    catch(std::invalid_argument const&){return;}
    assert(false);
}

constexpr bool Fixture()
{
    StartupSummary first{};
    if(first.Restored || first.Expired || first.Retained || first.Quarantined) return false;
    StartupSummary restored{};
    restored.Restored = true;
    restored.Observe(true, false);
    restored.Observe(false, false);
    restored.Observe(false, true);
    return restored.Restored && restored.Retained == 2 && restored.Expired == 1 && restored.Quarantined == 1;
}
static_assert(Fixture());

int main()
{
    static_assert(ValidMac("021122334455")&&ValidMac("001122334455"));
    static_assert(!ValidMac("011122334455")&&!ValidMac("000000000000")&&!ValidMac("02ABCDEF0001"));
    static_assert(ValidState("declined")&&!ValidState("unknown"));
    std::map<std::string,Field> row{
        {"Address",{Field::Unsigned,0xc0a83264u}},
        {"Expires",{Field::Signed,1600}},
        {"Mac",{Field::Text,0,"021122334455"}},
        {"State",{Field::Text,0,"bound"}}
    };
    auto lease=Decode(row);
    assert(lease.Address==0xc0a83264u&&lease.Expires==1600&&lease.State=="bound");
    auto malformed=row;
    malformed["Address"]={Field::Unsigned,UINT64_C(0x1c0a83264)};
    Reject([&]{(void)Decode(malformed);});
    malformed["Address"]={Field::Floating,0xc0a83264u};
    Reject([&]{(void)Decode(malformed);});
    malformed=row;
    malformed["Expires"]={Field::Signed,UINT64_MAX};
    Reject([&]{(void)Decode(malformed);});
    malformed["Expires"]={Field::Floating,1600};
    Reject([&]{(void)Decode(malformed);});
    malformed["Expires"]={Field::Boolean,1};
    Reject([&]{(void)Decode(malformed);});
    malformed=row;
    malformed["State"]={Field::Text,0,"declined"};
    assert(Decode(malformed).State=="declined");
}
