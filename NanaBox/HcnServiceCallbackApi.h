// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computenetwork.h>

namespace NanaBox
{
    struct HcnServiceCallbackApi
    {
        decltype(&::HcnRegisterServiceCallback) Register = nullptr;
        decltype(&::HcnUnregisterServiceCallback) Unregister = nullptr;

        explicit operator bool() const noexcept { return Register && Unregister; }

        static HcnServiceCallbackApi Resolve() noexcept
        {
            // Other HCN APIs already import this system DLL for the life of the process.
            auto Module = ::GetModuleHandleW(L"computenetwork.dll");
            if (!Module) return {};
            return {
                reinterpret_cast<decltype(Register)>(::GetProcAddress(Module, "HcnRegisterServiceCallback")),
                reinterpret_cast<decltype(Unregister)>(::GetProcAddress(Module, "HcnUnregisterServiceCallback"))
            };
        }
    };
}
