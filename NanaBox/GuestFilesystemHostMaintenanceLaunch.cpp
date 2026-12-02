// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "GuestFilesystemHostMaintenance.h"
#include "GuestFilesystemInstallRecovery.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <shellapi.h>

nlohmann::json NanaBox::LaunchGuestFilesystemHostMaintenance(GuestFilesystemHostMaintenanceAction action,HWND owner)
{
    if(static_cast<int>(action)<1||static_cast<int>(action)>5)throw winrt::hresult_invalid_argument();
    namespace Session=GuestFilesystemSession;namespace Hosted=GuestFilesystemHosted;
    if(action==GuestFilesystemHostMaintenanceAction::InspectInstall)
    {
        // Frontend inspection is read-only and advisory. Authoritative mutation
        // always revalidates in the authenticated service under its writer lock.
        auto pending=Session::PendingInstallation();
        if(!pending)return {{"Version",1},{"Success",true},{"Action","InspectInstall"},{"PendingInstall",false},{"CanAbort",false},{"Advisory",true}};
        auto result=GuestFilesystemInstallRecovery::Inspect(*pending);
        if(Session::PendingInstallation()!=pending)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        result["Advisory"]=true;return result;
    }
    auto pending=Session::PendingInstallation();bool legacyPending=pending&&pending->at("Version")==1;
    if(action==GuestFilesystemHostMaintenanceAction::AbortInstall&&!pending)
        return {{"Version",1},{"Success",true},{"Action","AbortInstall"},{"PendingInstall",false},{"CanAbort",false},{"Advisory",true}};
    if(action==GuestFilesystemHostMaintenanceAction::AbortInstall&&legacyPending)
    {
        auto result=GuestFilesystemInstallRecovery::Inspect(*pending);result["Action"]="AbortInstall";result["Success"]=false;result["Advisory"]=true;return result;
    }
    auto installation=Session::Installed(action!=GuestFilesystemHostMaintenanceAction::Uninstall,action==GuestFilesystemHostMaintenanceAction::Uninstall);
    auto executable=installation.Host;auto pin=WinFsp::GuestProfiles(nullptr,executable).PinExecutable();
    std::optional<Session::Package> package;
    if(!installation.Manifest.empty())
    {
        package.emplace(std::filesystem::path(pin.Path()).parent_path());
        if(package->ManifestDigest!=winrt::to_string(installation.Manifest))throw winrt::hresult_access_denied();
    }
    auto directory=std::filesystem::path(pin.Path()).parent_path().wstring();
    SHELLEXECUTEINFOW info{};info.cbSize=sizeof(info);info.hwnd=owner;
    info.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;info.lpVerb=L"runas";
    info.lpFile=pin.Path().c_str();info.lpDirectory=directory.c_str();info.nShow=SW_HIDE;
    info.lpParameters=action==GuestFilesystemHostMaintenanceAction::Repair?L"--guest-files-repair-support":action==GuestFilesystemHostMaintenanceAction::Uninstall?L"--guest-files-uninstall-support":action==GuestFilesystemHostMaintenanceAction::InspectInstall?L"--guest-files-inspect-install":action==GuestFilesystemHostMaintenanceAction::RecoverInstall?L"--guest-files-recover-install":L"--guest-files-abort-install";
    if(action==GuestFilesystemHostMaintenanceAction::RecoverInstall&&legacyPending)info.lpParameters=L"--guest-files-repair-support";
    if(!::ShellExecuteExW(&info))
    {
        auto code=::GetLastError();if(code==ERROR_CANCELLED)return {{"Version",1},{"Success",false},{"Cancelled",true}};
        winrt::throw_hresult(HRESULT_FROM_WIN32(code));
    }
    winrt::handle child(info.hProcess);if(!child)throw winrt::hresult_error(E_UNEXPECTED,L"Windows did not return the exact host maintenance process.");
    if(!Session::Equal(Hosted::Image(child.get()),pin.Path()))throw winrt::hresult_access_denied(L"The maintenance process did not use the protected installed image.");
    auto wait=::WaitForSingleObject(child.get(),90000);
    if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Host maintenance has not completed. Its process and protected journal were retained; no forced termination was requested.");
    if(wait!=WAIT_OBJECT_0)winrt::throw_last_error();DWORD exit=0;winrt::check_bool(::GetExitCodeProcess(child.get(),&exit));
    if(exit&&exit!=ERROR_BUSY)throw winrt::hresult_error(exit<65536?HRESULT_FROM_WIN32(exit):static_cast<HRESULT>(exit));
    return {{"Version",1},{"Success",exit==0},{"Action",GuestFilesystemHostMaintenanceActionName(action)},
        {"Pending",exit==ERROR_BUSY},{"InstalledFilesRetained",true},{"RuntimeServiceRemoved",false},{"GuestApprovalsChanged",false},
        {"Message",exit==ERROR_BUSY?(action==GuestFilesystemHostMaintenanceAction::AbortInstall?"Abort did not complete. Inspect the pending installation for baseline and ownership diagnostics; the journal was retained.":action==GuestFilesystemHostMaintenanceAction::RecoverInstall?"Recovery remains pending. Inspect fixed discovery targets and resolve proven ownership collisions; foreign entries and the journal were retained.":"Maintenance is pending. Close guest file handles and review retained policies/profiles before retrying; the protected journal was retained."):
            "Host support maintenance completed. The runtime service and installed files were retained."}};
}
