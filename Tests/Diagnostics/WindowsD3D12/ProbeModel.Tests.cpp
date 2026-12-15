#include "ProbeModel.h"
#include <cassert>
int main()
{
    Probe::Identity a{};
    assert(Probe::Parse("FFFFFFFF:012345ab",a));
    assert(a.hi==0xffffffffu && a.lo==0x012345abu);
    assert(!Probe::Parse("FFFFFFFF/012345ab",a));
    assert(!Probe::Parse("FFFFFFFF:012345aG",a));
    assert(!Probe::Parse(" FFFFFFFF:012345ab",a));
    assert(!Probe::Parse("FFFFFFFF:012345ab ",a));
    assert(!Probe::Verified(nullptr,37));
    std::uint32_t buf[Probe::Count]{};
    assert(!Probe::Verified(buf,37));
    for(unsigned i=0;i<Probe::Count;++i) buf[i]=Probe::Value(i,37);
    assert(Probe::Verified(buf,37));
    assert(!Probe::Verified(buf,38));
    buf[63]^=1;
    assert(!Probe::Verified(buf,37));
}
