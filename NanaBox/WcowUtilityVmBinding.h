// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowUtilityVmConfiguration.h"
#include "RuntimeStorageTrust.h"
#include "CheckpointArtifactFile.h"
#include <shellapi.h>
#include <sddl.h>

namespace NanaBox::WcowCreator
{
// Only protected service registration can authorize this producer. An admin
// opening a hand-edited .7b through the ordinary frontend cannot publish a
// parent or assign SYSTEM as its original resource owner.
inline Json ProtectedBinding(std::wstring const& configurationPath,
    Configuration const& settings,std::string const& namespaceId,std::string const& expectedContent)
{
    std::filesystem::path snapshot(CheckpointArtifacts::Canonical(winrt::to_string(configurationPath)));
    auto ancestors=CheckpointArtifacts::PinAncestors(snapshot);
    auto snapshotPin=RuntimeStorage::RequireProtectedStorage(snapshot);
    if(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024)!=expectedContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto root=snapshot.parent_path();auto rootPin=RuntimeStorage::RequireProtectedStorage(root);
    auto catalog=Json::parse(RuntimeStorage::ReadProtectedText(root/L"catalog.json",16*1024*1024));
    auto marker=Json::parse(RuntimeStorage::ReadProtectedText(root/L"service.json",65536));
    auto service=marker.at("ServiceName").get<std::string>();
    if(marker.at("Version")!=1||(service!="NanaBox.Runtime"&&service.rfind("NanaBox.Runtime.Test-",0)!=0))
        throw winrt::hresult_access_denied();
    int count=0;auto args=::CommandLineToArgvW(::GetCommandLineW(),&count);
    if(!args)winrt::throw_last_error();struct Free{LPWSTR* P;~Free(){::LocalFree(P);}}free{args};
    if(count!=5||::_wcsicmp(args[1],L"--runtime-worker")||::_wcsicmp(args[2],snapshot.c_str()))
        throw winrt::hresult_access_denied(L"Windows utility VMs must start in their registered service worker.");
    Json binding;unsigned matches=0;
    for(auto const& profile:catalog.at("Machines"))
    {
        if(profile.at("SnapshotPath")!=winrt::to_string(snapshot.wstring()))continue;
        ++matches;
        if(profile.value("RuntimeRole",std::string())!="WcowUtilityVm"||
            profile.at("WcowConfiguration")!=settings.Describe()||profile.at("ReadyEvent")!=winrt::to_string(args[4])||
            (profile.value("ProcessId",0u)&&profile.at("ProcessId")!=::GetCurrentProcessId()))
            throw winrt::hresult_access_denied();
        auto sid=profile.at("WcowOwnerSid").get<std::string>();PSID raw=nullptr;
        winrt::check_bool(::ConvertStringSidToSidW(winrt::to_hstring(sid).c_str(),&raw));
        struct FreeSid{PSID P;~FreeSid(){::LocalFree(P);}}freeSid{raw};
        if(!::IsValidSid(raw)||::IsWellKnownSid(raw,WinLocalSystemSid))throw winrt::hresult_access_denied();
        binding={{"ManagedId",CanonicalNativeCheckpointId(profile.at("Id").get<std::string>())},{"OwnerSid",sid},
            {"CreatorRole","WcowUtilityVm"},{"NamespaceId",namespaceId},
            {"SnapshotPath",winrt::to_string(snapshot.wstring())},{"Settings",settings.Describe()}};
    }
    if(matches!=1)throw winrt::hresult_access_denied();
    return binding;
}
}
