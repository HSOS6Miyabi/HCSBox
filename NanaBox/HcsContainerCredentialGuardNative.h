// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerCredentialGuard.h"
#include <Windows.h>
#include <computecore.h>
#include <objbase.h>
#include <cwchar>
#include <winrt/base.h>

namespace NanaBox::ContainerCCG
{
// Instantiated only by an explicit service command, never startup/UI probing.
// Export presence is separate from confirmed property support.
class NativeApi
{
    HMODULE Module=nullptr;
    decltype(&::HcsGetServiceProperties) Get=nullptr;
    decltype(&::HcsModifyServiceSettings) Modify=nullptr;
    Support State=Support::Unknown;
    struct NativeText
    {
        PWSTR Value=nullptr;
        // ComputeCore service samples use unique_hlocal_string (LocalFree).
        // Legacy vmcompute.dll's CoTaskMem ownership is a different ABI.
        ~NativeText(){if(Value){::SecureZeroMemory(Value,std::wcslen(Value)*sizeof(wchar_t));::LocalFree(Value);}}
    };
    struct WireText
    {
        std::wstring Value;
        ~WireText(){if(!Value.empty())::SecureZeroMemory(&Value[0],Value.size()*sizeof(wchar_t));}
    };
    void Failure(HRESULT hr)
    {
        if(hr==E_ACCESSDENIED||hr==HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED))State=Support::AccessDenied;
        else if(hr==E_NOTIMPL||hr==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)||hr==HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND))State=Support::UnsupportedProperty;
        else State=Support::Unknown;
    }
public:
    NativeApi()
    {
        Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(Module)
        {
            Get=reinterpret_cast<decltype(Get)>(::GetProcAddress(Module,"HcsGetServiceProperties"));
            Modify=reinterpret_cast<decltype(Modify)>(::GetProcAddress(Module,"HcsModifyServiceSettings"));
        }
        if(!Get||!Modify)State=Support::MissingApi;
    }
    ~NativeApi(){if(Module)::FreeLibrary(Module);}
    NativeApi(NativeApi const&)=delete;NativeApi& operator=(NativeApi const&)=delete;
    Support Capability()const noexcept{return State;}
    bool QueryExportPresent()const noexcept{return Get!=nullptr;}
    bool ModifyExportPresent()const noexcept{return Modify!=nullptr;}
    std::vector<Instance> QueryPrivate()
    {
        if(!Get||!Modify)throw std::runtime_error("CCG API unavailable");
        NativeText raw;
        HRESULT hr=Get(L"{\"PropertyTypes\":[\"ContainerCredentialGuard\"]}",&raw.Value);
        if(FAILED(hr)){Failure(hr);throw std::runtime_error("CCG inventory unavailable");}
        if(!raw.Value)throw std::runtime_error("CCG inventory missing");
        // Native JSON and conversion buffers stay inside the private boundary.
        Secret utf8(winrt::to_string(raw.Value));
        PrivateJson document(Json::parse(utf8.PrivateValue(),nullptr,false));
        if(document.Value.is_discarded())throw std::runtime_error("Invalid private CCG inventory");
        auto result=ParsePrivateInventory(document.Value);State=Support::Available;return result;
    }
    std::uint32_t ModifyPrivate(Json const& document)
    {
        if(!Modify||!Get)return static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        // Caller only supplies documents from the fixed typed builders.
        Secret utf8(document.dump());WireText text;NativeText error;
        auto const& source=utf8.PrivateValue();
        int count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),nullptr,0);
        winrt::check_bool(count>0);text.Value.resize(count);
        winrt::check_bool(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,source.data(),static_cast<int>(source.size()),text.Value.data(),count)==count);
        auto hr=Modify(text.Value.c_str(),&error.Value);
        if(FAILED(hr))Failure(hr);
        return static_cast<std::uint32_t>(hr); // never forward native error JSON
    }
};
}
