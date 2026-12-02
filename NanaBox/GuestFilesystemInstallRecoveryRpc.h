// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemHostMaintenance.h"
namespace NanaBox::GuestFilesystemInstallRecoveryRpc
{
    nlohmann::json Request(GuestFilesystemHostMaintenanceAction action);
}
