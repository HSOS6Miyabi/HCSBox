// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <functional>
#include <Windows.h>
#include <winrt/base.h>

namespace NanaBox
{
    enum class GuestFilesystemHostMaintenanceAction { Repair=1,Uninstall=2,InspectInstall=3,RecoverInstall=4,AbortInstall=5 };
    inline char const* GuestFilesystemHostMaintenanceActionName(GuestFilesystemHostMaintenanceAction action)
    {
        switch(action){case GuestFilesystemHostMaintenanceAction::Repair:return "Repair";
        case GuestFilesystemHostMaintenanceAction::Uninstall:return "Uninstall";
        case GuestFilesystemHostMaintenanceAction::InspectInstall:return "InspectInstall";
        case GuestFilesystemHostMaintenanceAction::RecoverInstall:return "RecoverInstall";
        case GuestFilesystemHostMaintenanceAction::AbortInstall:return "AbortInstall";
        default:throw winrt::hresult_invalid_argument();}
    }
    // Called inside the existing runtime service only after its independent
    // administrative transport authenticates the effective caller and process.
    // No user path, SID, program, profile or instance is an input argument.
    nlohmann::json MaintainGuestFilesystemHostSupport(GuestFilesystemHostMaintenanceAction action,
        std::function<void()> const& repairRegistration);
    // The frontend launches the exact protected installed image through the
    // standard Windows elevation UI. It supplies only one fixed CLI action.
    nlohmann::json LaunchGuestFilesystemHostMaintenance(GuestFilesystemHostMaintenanceAction action,HWND owner);
}
