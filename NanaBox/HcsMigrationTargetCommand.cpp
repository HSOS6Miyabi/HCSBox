// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <winsock2.h>
#include "pch.h"
#include "HcsMigrationPeerCommand.h"
#include <cstdio>

namespace NanaBox
{
int RunHcsMigrationTargetCommand(std::wstring const& targetId) noexcept
{
    try{return HcsMigration::RunTargetAgentCommand(targetId);}
    catch(winrt::hresult_error const& error)
    {
        std::fprintf(stderr,"Migration target agent failed: 0x%08X %s\n",
            static_cast<unsigned>(error.code()),winrt::to_string(error.message()).c_str());
        return static_cast<int>(error.code());
    }
    catch(...)
    {
        std::fprintf(stderr,"Migration target agent failed; retained destination state requires explicit reconciliation.\n");
        return static_cast<int>(E_FAIL);
    }
}
}
