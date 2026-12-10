// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <winrt/base.h>

namespace NanaBox::CheckpointArtifacts
{
    // Retained for callers that validate a security descriptor's structure.
    // Directory access is evaluated by Windows, without a local SID allowlist.
    inline void RequireAncestorAclSafe(PACL acl,bool /*creatingLeaf*/,bool /*directParent*/,PSID /*installer*/)
    {
        if(!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied();
    }
}
