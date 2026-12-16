// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../GuestTool/GuestFilesystemReconcileGeneration.h"
#include <cassert>
#include <stdexcept>
#include <vector>

using NanaBox::GuestFilesystemReconcileGeneration::InspectThenApply;

int main()
{
    auto check=[](int changeAt,bool fail)
    {
        int generation=1,applied=0;
        bool gated=false,threw=false,ok=false;
        std::vector<int> trace;
        try
        {
            ok=InspectThenApply(
                [&]{trace.push_back(gated?4:1);if(gated&&fail)throw std::runtime_error("inactive agent");return generation;},
                [&]{assert(!gated);trace.push_back(2);if(changeAt==2)++generation;return 73;},
                [&](auto operation){trace.push_back(3);gated=true;if(changeAt==3)++generation;return operation();},
                [&](int inventory){assert(gated);trace.push_back(5);applied=inventory;});
        }
        catch(std::runtime_error const&){threw=true;}
        bool const expect=changeAt==0&&!fail;
        assert(ok==expect&&threw==fail&&applied==(expect?73:0));
        assert((trace==(expect?std::vector<int>{1,2,3,4,5}:std::vector<int>{1,2,3,4})));
    };
    check(0,false);
    check(2,false); // replacement while inventory was being read
    check(3,false); // replacement while waiting to acquire reconciliation gate
    check(0,true);  // current installation is unavailable or application image is inactive
}
