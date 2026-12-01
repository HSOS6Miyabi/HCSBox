// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationPeerEndpoint.h"

namespace NanaBox::HcsMigration
{
// Explicit administrative foreground agent. Both identity and endpoint records
// must already be provisioned. No arbitrary config, endpoint or credentials are
// accepted on the command line. Closing the process never proves VM fencing.
inline int RunTargetAgentCommand(std::wstring const& targetId)
{
    HostCpuGroups::RequireAdministrator();
    ServeEnrolledTarget(CanonicalNativeCheckpointId(winrt::to_string(targetId)));
    return 0;
}
}
