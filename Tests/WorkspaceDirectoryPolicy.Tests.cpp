// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/WorkspaceDirectoryPolicy.h"
#include <cassert>

int main()
{
    using NanaBox::WorkspaceDirectoryPolicy::MayEnumerate;
    for(unsigned bits=0;bits<8;++bits)
        assert(MayEnumerate(bits&1,bits&2,bits&4)==(bits==3));
}
