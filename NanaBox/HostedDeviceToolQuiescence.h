// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerStore.h"
namespace NanaBox::HostedDeviceToolShare
{
// Independent share/package ownership outlives the forwarding consumer. Parent
// stop/save/replace/delete must not ignore failed Add/Remove or missing cleanup.
inline void RequireQuiescent(HcsLayers::Store& store,std::string const& managed)
{
    auto devices=store.RootPath()/L"wcow-device-reservations.json";
    if(::GetFileAttributesW(devices.c_str())!=INVALID_FILE_ATTRIBUTES)
    {
        auto reservations=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(devices,4*1024*1024));
        if(reservations.at("Version")!=1||!reservations.at("Rows").is_array()||reservations.at("Rows").size()>1024)
            throw winrt::hresult_access_denied();
        for(auto const& row:reservations.at("Rows"))if(row.at("Identity").at("Parent").at("ManagedId")==managed)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Hosted device forwarding reservations remain owned.");
    }
    else {auto e=::GetLastError();if(e!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
    unsigned count=0;
    for(auto const& entry:std::filesystem::directory_iterator(store.RootPath()))
    {
        auto name=entry.path().filename().wstring();
        if(name.rfind(L"wcow-tool.",0)!=0||entry.path().extension()!=L".json")continue;
        if(++count>4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_NAMES));
        auto state=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(entry.path(),1024*1024));
        if(!state.is_object()||state.at("Version")!=1)throw winrt::hresult_access_denied();
        if(state.at("Identity").at("Parent").at("ManagedId")!=managed)continue;
        if(state.at("Phase")!="Released"||state.at("Mapped")!=false||state.at("Consumer")!="Released"||!state.at("Pending").is_null())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A hosted device tool share remains owned or uncertain.");
    }
    auto path=store.RootPath()/L"wcow-tool-packages.json";
    if(::GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)
    {auto e=::GetLastError();if(e==ERROR_FILE_NOT_FOUND)return;winrt::throw_hresult(HRESULT_FROM_WIN32(e));}
    auto packages=nlohmann::json::parse(RuntimeStorage::ReadProtectedText(path,4*1024*1024));
    if(packages.at("Version")!=1||!packages.at("Rows").is_array()||packages.at("Rows").size()>4096)throw winrt::hresult_access_denied();
    for(auto const& row:packages.at("Rows"))if(row.at("Identity").at("Parent").at("ManagedId")==managed)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A hosted device tool package reference remains owned.");
}
}
