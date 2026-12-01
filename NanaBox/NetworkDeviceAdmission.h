// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <winrt/base.h>
#include <cstdint>
#include <Mile.Json.h>

namespace NanaBox
{
inline bool SupportsNativeNetworkAdmission(std::uint32_t activeSchemaMinor) noexcept
{
    return activeSchemaMinor >= 4;
}

// Admission needs both the created document and an authoritative host report.
// An absent/unknown report never grants support based on the OS version or a
// configuration's requested version alone.
inline std::uint32_t NetworkAdmissionSchemaMinor(std::uint32_t activeMinor,nlohmann::json const& report) noexcept
{
    try
    {
        auto const& properties=report.at("Properties");
        if(!properties.is_array()||properties.size()>256)return 0;
        std::uint32_t maximum=0;
        for(auto const& property:properties)
        {
            if(!property.is_object()||!property.contains("SupportedSchemaVersions"))continue;
            auto const& versions=property.at("SupportedSchemaVersions");
            if(!versions.is_array()||versions.size()>256)return 0;
            for(auto const& version:versions)
            {
                auto const& major=version.at("Major");auto const& minor=version.at("Minor");
                if(!major.is_number_integer()||!minor.is_number_integer()||
                    (!major.is_number_unsigned()&&major.get<std::int64_t>()<0)||
                    (!minor.is_number_unsigned()&&minor.get<std::int64_t>()<0))return 0;
                if(major.get<std::uint64_t>()!=2)continue;
                auto value=minor.get<std::uint64_t>();if(value>65535)return 0;
                if(value>maximum)maximum=static_cast<std::uint32_t>(value);
            }
        }
        return activeMinor<maximum?activeMinor:maximum;
    }
    catch(...){return 0;}
}

inline void RequireRunningNetworkDeviceChange(bool paused)
{
    if (paused)
        throw winrt::hresult_illegal_method_call(L"Resume the virtual machine before changing network devices.");
}

inline bool RequireSafeNetworkAdmission(std::uint32_t activeSchemaMinor, bool connected, bool explicitPolicies)
{
    bool guarded = connected && explicitPolicies;
    if (guarded && !SupportsNativeNetworkAdmission(activeSchemaMinor))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
            L"Live connection with explicit port policies requires HCS schema 2.4 native connection-state control. "
            L"Apply this connection while the virtual machine is stopped, or recreate it with schema 2.4 on a supporting host.");
    return guarded;
}
}
