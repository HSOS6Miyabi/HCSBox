#pragma once
#include <cstdint>
#include <string_view>
namespace Probe
{
struct Identity { std::uint32_t hi, lo; };
inline bool Parse(std::string_view s, Identity& result)
{
    if(s.size()!=17 || s[8]!=':') return false;
    Identity id{};
    for(unsigned i=0;i<17;++i)
    {
        if(i==8) continue;
        char c=s[i];
        unsigned n=c>='0'&&c<='9'?unsigned(c-'0'):
                   c>='a'&&c<='f'?unsigned(c-'a'+10):
                   c>='A'&&c<='F'?unsigned(c-'A'+10):16;
        if(n==16) return false;
        auto& v=i<8?id.hi:id.lo;
        v=(v<<4)|n;
    }
    result=id; return true;
}
constexpr unsigned Count=64;
constexpr std::uint32_t Value(std::uint32_t i, std::uint32_t nonce)
{ return ((i+37u)*1664525u)^nonce; }
inline bool Verified(std::uint32_t const* p, std::uint32_t nonce)
{
    if(!p) return false;
    for(unsigned i=0;i<Count;++i) if(p[i]!=Value(i,nonce)) return false;
    return true;
}
}
