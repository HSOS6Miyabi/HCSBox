// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WcowGuestStoragePlan.h"
#include "HcsLayerStore.h"

namespace NanaBox::WcowGuestStorage
{
// Optional host export, exact ABI from Microsoft hcsshim pinned source:
// internal/wclayer/wclayer.go + zsyscall_windows.go. This is not a Learn
// ComputeCore stable API. A missing export is unsupported; no invented hash or
// random-GUID fallback is permitted.
class NativeLayerIds
{
    HMODULE Module=nullptr;
    using Convert=HRESULT (WINAPI*)(PCWSTR,GUID*);
    Convert Function=nullptr;
public:
    NativeLayerIds()
    {
        Module=::LoadLibraryExW(L"vmcompute.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(Module)Function=reinterpret_cast<Convert>(::GetProcAddress(Module,"NameToGuid"));
        if(!Function)
        {if(Module)::FreeLibrary(Module);Module=nullptr;throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This host does not expose Microsoft's NameToGuid layer identity provider.");}
    }
    ~NativeLayerIds(){if(Module)::FreeLibrary(Module);}
    NativeLayerIds(NativeLayerIds const&)=delete;NativeLayerIds& operator=(NativeLayerIds const&)=delete;
    std::string Get(HcsLayers::Store& store,std::string const& managedId)const
    {
        (void)Id(managedId);auto witness=store.ReadWitness(managedId);auto pin=store.PinOwnedDirectory(witness);
        auto basename=store.LayerPath(managedId).filename().wstring();GUID native{};
        winrt::check_hresult(Function(basename.c_str(),&native));
        return CanonicalNativeCheckpointId(winrt::to_string(winrt::to_hstring(winrt::guid(native))));
    }
    std::vector<Layer> Prepare(HcsLayers::Store& store,std::vector<std::string> const& ids,std::string const& receipt)const
    {
        (void)Id(receipt);auto catalog=store.Read().Snapshot();std::vector<Layer> result;
        for(auto const& id:ids)
        {
            (void)Id(id);bool found=false;
            for(auto const& row:catalog.at("Layers"))if(row.at("Id")==id)
            {if(row.at("Kind")!="ReadOnly"||row.at("Phase")!="Ready")throw winrt::hresult_access_denied();found=true;break;}
            if(!found)throw winrt::hresult_access_denied();
            result.push_back({id,Get(store,id),winrt::to_string(store.LayerPath(id).wstring()),
                "nb"+receipt+"-"+std::to_string(result.size()),store.ReadWitness(id)});
        }
        return result;
    }
    void Check(HcsLayers::Store& store,Admission const& a)const
    {for(auto const& l:a.Layers)if(l.NativeId!=Get(store,l.ManagedId))throw winrt::hresult_access_denied();}
};
}
