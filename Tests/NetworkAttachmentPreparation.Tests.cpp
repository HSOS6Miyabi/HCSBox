// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/NetworkAttachmentPreparation.h"
#include <cassert>
#include <stdexcept>

int main()
{
    struct Adapter { bool Connected=false; } adapter;
    for (auto logical : {false,true})
    {
        auto observed=false;
        NanaBox::PrepareNetworkAttachment(adapter,logical,[&]{observed=adapter.Connected;});
        assert(observed==logical && adapter.Connected==logical);
        bool caught=false;
        try
        {
            NanaBox::PrepareNetworkAttachment(adapter,logical,[&]{
                assert(adapter.Connected==logical);
                throw std::runtime_error("endpoint preparation failed");
            });
        }
        catch(std::runtime_error const&) { caught=true; }
        assert(caught && !adapter.Connected);
    }
}
