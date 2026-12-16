// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/WinFspWriteObservation.h"
#include <cassert>

int main()
{
    using NanaBox::WinFspWriteObservation::RefreshAfterAcknowledgement;
    struct File {unsigned id;unsigned mutations;} original{67,0},replacement{68,0};
    struct MetadataUnavailable {};
    unsigned refreshes=0,reports=0,confirmed=0;
    auto report=[&](unsigned bytes) noexcept{++reports;confirmed=bytes;};
    auto request=[&](unsigned acknowledged,bool unavailable)
    {
        if(acknowledged)++original.mutations;
        RefreshAfterAcknowledgement(acknowledged,[&]
        {
            ++refreshes;
            assert(original.id==67);
            if(unavailable)throw MetadataUnavailable{};
        },report);
    };
    request(12,false);
    assert(refreshes==1&&reports==0&&original.mutations==1);
    try {request(5,true);assert(false);} catch(MetadataUnavailable const&) {}
    assert(refreshes==2&&reports==1&&confirmed==5&&original.mutations==2&&replacement.mutations==0);
    try {request(0,true);assert(false);} catch(MetadataUnavailable const&) {}
    assert(refreshes==3&&reports==1&&original.mutations==2);
}
