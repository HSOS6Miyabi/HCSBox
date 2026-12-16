// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    // Endpoint preparation uses the requested logical state. If it fails,
    // no attach was attempted, so do not publish intent as an observation.
    template<class Adapter, class Prepare>
    void PrepareNetworkAttachment(Adapter& adapter, bool logicalConnection, Prepare prepare)
    {
        adapter.Connected=logicalConnection;
        try { prepare(); }
        catch (...)
        {
            adapter.Connected=false;
            throw;
        }
    }
}
