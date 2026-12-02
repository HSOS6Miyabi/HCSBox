// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <objbase.h>
#include <winrt/base.h>
#include "HcnLoadBalancerSettings.h"

namespace NanaBox
{
    inline nlohmann::json QueryHcnLoadBalancerModificationCapability()
    {
        try
        {
            struct Module
            {
                HMODULE Value = ::LoadLibraryExW(L"vmcompute.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                ~Module() { if (Value) ::FreeLibrary(Value); }
            } Library;
            if (!Library.Value) winrt::throw_last_error();
            // Same service query and ABI as microsoft/hcsshim hcn.go/hcnglobals.go.
            // Export presence and the Windows build number do not prove support.
            using Call = HRESULT (WINAPI*)(PCWSTR, PCWSTR, PCWSTR, PWSTR*);
            auto Address = ::GetProcAddress(Library.Value, "HNSCall");
            if (!Address) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"HNS version query is unavailable.");
            struct ResponseBuffer
            {
                PWSTR Value = nullptr;
                ~ResponseBuffer() { ::CoTaskMemFree(Value); }
            } Response;
            winrt::check_hresult(reinterpret_cast<Call>(Address)(L"GET", L"/globals/version", L"", &Response.Value));
            if (!Response.Value) throw winrt::hresult_error(E_UNEXPECTED, L"HNS returned no version response.");
            return HcnLoadBalancerSettings::Capability(nlohmann::json::parse(
                winrt::to_string(winrt::hstring(Response.Value))));
        }
        catch (winrt::hresult_error const& Error)
        {
            return {{"Supported", false}, {"Error", winrt::to_string(Error.message())}};
        }
        catch (std::exception const& Error)
        {
            return {{"Supported", false}, {"Error", Error.what()}};
        }
    }
}
