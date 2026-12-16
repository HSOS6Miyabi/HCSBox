// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox::WorkspaceDirectoryPolicy
{
    constexpr bool MayEnumerate(bool valid,bool directory,bool reparse) noexcept
    {
        return valid&&directory&&!reparse;
    }
}
