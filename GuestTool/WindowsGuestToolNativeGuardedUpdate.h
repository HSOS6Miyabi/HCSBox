// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include "WindowsGuestToolOwnedUpdate.h"

namespace NanaBox::GuestToolOwnedUpdate
{
    // Detached-worker-only transaction. Keep this separate from the stable
    // local OneKey transaction: its post-outcome guard intentionally retains
    // recovery evidence on an uncertain worker or failed acknowledgement.
    enum class OwnedUpdateCompletion { Applied, PriorRestored };
    namespace Detail
    {
        template<class StageVerified,class CheckOwner,class Complete>
        inline void UpgradeGuarded(StageVerified const& stageVerified,CheckOwner checkOwner,Complete complete,
            ScHandle const& tool,ScHandle const& network,
            std::wstring const& directory,std::wstring const& binary,std::wstring const& uninstaller)
        {
            auto const parent=directory.substr(0,directory.find_last_of(L'\\'));
            // Supported Program Files is a normal direct child of the drive root.
            // Decline custom indirection instead of resolving through linked ancestors.
            if(parent.size()<4||parent[1]!=L':'||parent[2]!=L'\\'||parent.find(L'\\',3)!=parent.npos)
                throw Failure{L"Use the administrator CLI for a custom Program Files path."};
            FileHandle programFiles,install;
            OpenCheckedPath(programFiles,parent,true,false);
            OpenCheckedPath(install,directory,true,true);
            FileHandle lock;
            LockNativeSetup(lock,directory);
            const auto command=L"\""+binary+L"\" --service";
            RequireExactService(tool,command);
            RequireExactService(network,command+L" --network");
            checkOwner(tool);
            {
                FileHandle executable,script;
                OpenCheckedPath(executable,binary,false,true);
                OpenCheckedPath(script,uninstaller,false,true);
                // Only a detached process may update the installed image. Compare
                // by file identity, so a different spelling cannot evade this.
                wchar_t current[32768]{};
                const auto chars=GetModuleFileNameW(nullptr,current,32768);
                if(!chars||chars>=32768)Fail(L"Could not identify the maintenance process image");
                FileHandle worker;
                worker.value=CreateFileW(current,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|
                    FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                BY_HANDLE_FILE_INFORMATION installedInfo{},workerInfo{};
                if(worker.value==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(worker.value,&workerInfo)||
                   !GetFileInformationByHandle(executable.value,&installedInfo))
                    Fail(L"Could not compare the maintenance and installed image identities");
                if(GuestToolSetup::SameFileIdentity(
                    {workerInfo.dwVolumeSerialNumber,workerInfo.nFileIndexHigh,workerInfo.nFileIndexLow},
                    {installedInfo.dwVolumeSerialNumber,installedInfo.nFileIndexHigh,installedInfo.nFileIndexLow}))
                    throw Failure{L"Run maintenance outside the installed Guest Tool process."};
            }
            ScHandle const* services[]{&network,&tool};
            std::array<bool,2> running{};
            for(unsigned i=0;i<2;++i)
            {
                const auto state=ServiceState(*services[i]);
                if(state!=SERVICE_RUNNING&&state!=SERVICE_STOPPED)
                    throw Failure{L"Wait for both Guest Tool services to settle before updating."};
                running[i]=state==SERVICE_RUNNING;
            }

            GUID stageId{};
            if(FAILED(CoCreateGuid(&stageId)))Fail(L"Could not create a protected update identity",ERROR_GEN_FAILURE);
            wchar_t identity[40]{};
            if(!StringFromGUID2(stageId,identity,40))Fail(L"Could not encode the update identity",ERROR_GEN_FAILURE);
            auto const work=directory+L"\\.update-"+identity;
            const std::array<std::wstring,2> targets{binary,uninstaller};
            const std::array<std::wstring,2> staged{work+L"\\new.exe",work+L"\\new.ps1"};
            const std::array<std::wstring,2> past{work+L"\\previous.exe",work+L"\\previous.ps1"};
            CreateInstallDirectory(work);
            bool recoveryFailed=false;
            std::array<bool,2> touched{};
            auto clean=[&]{
                if(recoveryFailed)return;
                for(unsigned i=0;i<2;++i){DeleteFileW(staged[i].c_str());DeleteFileW(past[i].c_str());}
                RemoveDirectoryW(work.c_str());
            };
            try
            {
                for(unsigned i=0;i<2;++i)
                {
                    stageVerified(i==0?PayloadSlot::Core:PayloadSlot::Uninstaller,staged[i]);
                    {
                        FileHandle verified;
                        OpenCheckedPath(verified,staged[i],false,true);
                    }
                    if(!CopyFileW(targets[i].c_str(),past[i].c_str(),TRUE))Fail(L"Could not save the prior Guest Tool file");
                }
                ValidatePayload(staged[0],work);
                // Check SCM identity again after staging and before stopping either service.
                RequireExactService(tool,command);
                RequireExactService(network,command+L" --network");
                checkOwner(tool);
                for(unsigned i=0;i<2;++i)
                {
                    const auto expectedState = static_cast<DWORD>(running[i] ? SERVICE_RUNNING : SERVICE_STOPPED);
                    if (ServiceState(*services[i]) != expectedState)
                        throw Failure{L"Guest Tool service state changed during update preparation. Retry when it is stable."};
                }
                NanaBox::GuestToolSetup::UpgradeOwnedPair(running,
                    [&](unsigned i){StopExisting(*services[i]);},
                    [&](unsigned i){
                        touched[i]=true;
                        if(!ReplaceFileW(targets[i].c_str(),staged[i].c_str(),nullptr,0,nullptr,nullptr))
                            Fail(L"Could not atomically replace the Guest Tool file");
                    },
                    [&](unsigned i){
                        if(!touched[i])return;
                        if(!MoveFileExW(past[i].c_str(),targets[i].c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                            Fail(L"Could not restore a previous Guest Tool file");
                    },
                    [&](unsigned i){if(ServiceState(*services[i])!=SERVICE_RUNNING)Start(*services[i]);},
                    [&]{recoveryFailed=true;});
            }
            catch(...)
            {
                if(recoveryFailed)throw Failure{L"Guest Tool update failed. Recovery files were retained at: "+work};
                // If no replacement was attempted, do not consume a detached
                // worker restart permit for an unused package.
                if(touched[0]||touched[1])
                    complete(OwnedUpdateCompletion::PriorRestored,tool);
                clean();
                throw;
            }
            // This continuation runs under the same protected setup lock.
            // If it fails, retain the backups for explicit recovery.
            complete(OwnedUpdateCompletion::Applied,tool);
            clean();
        }
    }

    template<class StageVerified,class CheckOwner,class Complete>
    bool TryUpgradeExistingGuarded(StageVerified const& stageVerified,CheckOwner checkOwner,Complete complete)
    {
        using namespace Detail;
        ScHandle manager,tool,network;
        manager.value=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
        if(!manager.value)Fail(L"Could not open Service Control Manager for Guest Tool maintenance");
        const auto toolExists=OpenOwnedCandidate(tool,manager.value,toolName);
        const auto networkExists=OpenOwnedCandidate(network,manager.value,networkName);
        if(toolExists!=networkExists)
            throw Failure{L"A partial Guest Tool setup is present. Use the administrator CLI to inspect it."};
        RequireMissingLegacyTask();
        if(!toolExists)return false;
        const auto directory=InstallDirectory();
        UpgradeGuarded(stageVerified,checkOwner,complete,tool,network,directory,directory+L"\\nanabox-guest-tool.exe",
            directory+L"\\UninstallWindowsGuest.ps1");
        return true;
    }

}
#endif
