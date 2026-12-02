// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciConfiguration.h"
#include <Windows.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <winrt/base.h>
#include <functional>
#pragma comment(lib, "Cfgmgr32.lib")

namespace NanaBox
{
    struct VirtualPciDeviceIdentity
    {
        std::string RequestedPath;
        std::string PnpInstanceId;
        std::uint32_t DevnodeStatus = 0;
        std::uint32_t ProblemCode = 0;
    };
    // This identifies a present devnode. It does not attest DDA readiness, ACS,
    // IOMMU isolation, detach state, host ownership or assignability.
    inline VirtualPciDeviceIdentity CaptureVirtualPciIdentity(std::string const& path)
    {
        VirtualPciText(path, "DeviceInstancePath");
        auto wide = winrt::to_hstring(path);
        std::wstring instance(wide.c_str());
        if (instance.compare(0, 4, L"\\\\?\\") == 0)
        {
            DEVPROPTYPE type = 0; ULONG bytes = 0;
            auto status = ::CM_Get_Device_Interface_PropertyW(wide.c_str(), &DEVPKEY_Device_InstanceId, &type, nullptr, &bytes, 0);
            if (status != CR_BUFFER_SMALL || type != DEVPROP_TYPE_STRING || bytes < sizeof(wchar_t) || bytes > 65536 || bytes % sizeof(wchar_t))
                throw std::invalid_argument("VirtualPci interface has no readable PnP instance identity");
            std::vector<wchar_t> buffer(bytes / sizeof(wchar_t), L'\0');
            status = ::CM_Get_Device_Interface_PropertyW(wide.c_str(), &DEVPKEY_Device_InstanceId, &type,
                reinterpret_cast<PBYTE>(buffer.data()), &bytes, 0);
            if (status != CR_SUCCESS || type != DEVPROP_TYPE_STRING || buffer.back() != L'\0')
                throw std::invalid_argument("VirtualPci interface identity changed during read-only capture");
            instance.assign(buffer.data());
        }
        DEVINST node = 0;
        if (::CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
            throw std::invalid_argument("VirtualPci device identity does not resolve to a present local devnode");
        ULONG count = 0;
        if (::CM_Get_Device_ID_Size(&count, node, 0) != CR_SUCCESS || !count || count > 32767)
            throw std::invalid_argument("VirtualPci devnode identity cannot be read");
        std::vector<wchar_t> canonical(count + 1, L'\0');
        if (::CM_Get_Device_IDW(node, canonical.data(), static_cast<ULONG>(canonical.size()), 0) != CR_SUCCESS)
            throw std::invalid_argument("VirtualPci devnode identity changed during capture");
        VirtualPciDeviceIdentity result; result.RequestedPath = path;
        result.PnpInstanceId = winrt::to_string(winrt::hstring(canonical.data()));
        ULONG status = 0, problem = 0;
        if (::CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS)
            throw std::invalid_argument("VirtualPci devnode status cannot be read");
        result.DevnodeStatus = status; result.ProblemCode = problem;
        return result;
    }
    inline void VerifyVirtualPciIdentity(VirtualPciDeviceIdentity const& expected)
    {
        auto current = CaptureVirtualPciIdentity(expected.RequestedPath);
        if (VirtualPciFold(current.PnpInstanceId) != VirtualPciFold(expected.PnpInstanceId) ||
            current.DevnodeStatus != expected.DevnodeStatus || current.ProblemCode != expected.ProblemCode)
            throw std::invalid_argument("VirtualPci device identity or status changed after read-only capture");
    }
    struct VirtualPciIdentityOperations
    {
        std::function<VirtualPciDeviceIdentity(std::string const&)> Capture;
        std::function<void(VirtualPciDeviceIdentity const&)> Verify;
    };
    inline VirtualPciIdentityOperations NativeVirtualPciIdentityOperations()
    { return {CaptureVirtualPciIdentity, VerifyVirtualPciIdentity}; }
    class VirtualPciReadOnlyAdmission
    {
        VirtualPciConfiguration Original;
        VirtualPciIdentityOperations Operations;
        std::vector<VirtualPciDeviceIdentity> Identities;
    public:
        explicit VirtualPciReadOnlyAdmission(VirtualPciConfiguration const& value,
            VirtualPciIdentityOperations operations = NativeVirtualPciIdentityOperations())
            : Original(value), Operations(std::move(operations))
        {
            (void)ValidateVirtualPci(value);
            if (!Operations.Capture || !Operations.Verify) throw std::invalid_argument("VirtualPci identity provider is incomplete");
            std::set<std::string> paths;
            for (auto const& [id, device] : value.Devices)
            {
                (void)id;
                for (auto const& function : device.Functions)
                    if (paths.insert(VirtualPciFold(function.DeviceInstancePath)).second)
                    {
                        auto identity = Operations.Capture(function.DeviceInstancePath);
                        if (identity.RequestedPath != function.DeviceInstancePath || identity.PnpInstanceId.empty())
                            throw std::invalid_argument("VirtualPci identity provider returned an unbound identity");
                        Operations.Verify(identity); Identities.push_back(std::move(identity));
                    }
            }
        }
        void Verify(VirtualPciConfiguration const& current) const
        {
            if (Original.Configured != current.Configured || FromVirtualPciConfiguration(Original) != FromVirtualPciConfiguration(current))
                throw std::invalid_argument("VirtualPci configuration changed after read-only capture");
            for (auto const& identity : Identities) Operations.Verify(identity);
        }
        nlohmann::json Ledger() const
        {
            auto result = nlohmann::json{{"Operation", "ReadOnlyIdentity"},
                {"Disposition", "IdentityOnlyReadinessNotAssessed"}, {"HostDeviceMutated", false}, {"Devices", nlohmann::json::array()}};
            for (auto const& identity : Identities)
                result["Devices"].push_back({{"RequestedPath", identity.RequestedPath}, {"PnpInstanceId", identity.PnpInstanceId},
                    {"DevnodeStatus", identity.DevnodeStatus}, {"ProblemCode", identity.ProblemCode}});
            return result;
        }
    };
}
