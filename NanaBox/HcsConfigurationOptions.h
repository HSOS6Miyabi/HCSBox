// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsComputeOptions.h"
#include "NanaBox.Configuration.Parser.h"
#include "ScsiTopology.h"
#include "HcsGuestServicesOptions.h"
#include "HcsNetworkAdapterOptions.h"
#include "HcsNamespaceIdentity.h"
#include <algorithm>
#include <set>

namespace NanaBox
{
    template<typename Configuration>
    std::uint32_t RequiredHcsOptionsSchemaMinor(Configuration const& value)
    {
        auto required=ValidateHcsComputeOptions(value.ComputeOptions);auto minor=value.ComputeOptions.Configured?required:1u;ValidateHcsGuestServicesOptions(value.GuestServices);
        if(value.GuestServices.Configured&&minor<5)minor=5;std::set<std::string> instances;
        for(auto const& adapter:value.NetworkAdapters)
        {
            ValidateHcsNetworkAdapterOptions(adapter.HcsOptions);if(adapter.HcsOptions.Configured&&minor<4)minor=4;
            if(adapter.HcsOptions.Configured&&!adapter.HcsOptions.InstanceId.empty())
            {
                auto id=winrt::to_string(winrt::to_hstring(winrt::guid(adapter.HcsOptions.InstanceId)));
                if(!instances.emplace(id).second)throw std::invalid_argument("Network device instance IDs must be unique within the VM");
            }
        }
        if (value.HcsUseHostTimeZone.has_value()) minor = (std::max)(minor, 4u);
        // Battery is available in HCS 2.0, below the usual document baseline.
        ValidateVirtioSerialPorts(value.VirtioSerialPorts);
        if (!value.VirtioSerialPorts.empty() && minor < 2) minor = 2;
        if (value.VirtualPMem.Configured) minor = (std::max)(minor, ValidateVirtualPMem(value.VirtualPMem));
        minor = (std::max)(minor, ValidateVirtualPci(value.VirtualPci));
        return minor;
    }
    template<typename Configuration>
    bool HasHcsConfigurationOptions(Configuration const& value)
    {
        if(value.ComputeOptions.Configured||value.GuestServices.Configured||value.VirtualPMem.Configured||value.VirtualPci.Configured||!value.VirtioSerialPorts.empty())return true;
        if (value.HcsUseHostTimeZone.has_value() || value.HcsBattery) return true;
        for(auto const& adapter:value.NetworkAdapters)if(adapter.HcsOptions.Configured)return true;return false;
    }
    template<typename Configuration>
    bool SameRunningHcsCreationOptions(Configuration const& active,Configuration const& desired)
    {
        if (active.LinuxKernelDirect != desired.LinuxKernelDirect || active.UefiScsiBoot != desired.UefiScsiBoot) return false;
        if (active.HcsUseHostTimeZone != desired.HcsUseHostTimeZone ||
            active.HcsBattery != desired.HcsBattery) return false;
        if (active.VirtualPMem.Configured != desired.VirtualPMem.Configured ||
            (active.VirtualPMem.Configured && FromVirtualPMemConfiguration(active.VirtualPMem) != FromVirtualPMemConfiguration(desired.VirtualPMem))) return false;
        if (active.VirtualPci.Configured != desired.VirtualPci.Configured ||
            FromVirtualPciConfiguration(active.VirtualPci) != FromVirtualPciConfiguration(desired.VirtualPci)) return false;
        // These properties describe creation of the compute system, not a live
        // update. Compare JSON values so formatting and object key order do not
        // manufacture a pending change; an omitted expert object means {}.
        auto expert=[](std::string const& text)
        {
            if(text.empty())return nlohmann::json::object();
            auto value=nlohmann::json::parse(text);
            if(!value.is_object())throw std::invalid_argument("Additional HCS settings must be an object");
            return value;
        };
        if(active.HcsSchemaMinor!=desired.HcsSchemaMinor||
            expert(active.AdditionalHcsSettings)!=expert(desired.AdditionalHcsSettings))return false;
        auto activePolicies=active.Policies,desiredPolicies=desired.Policies;
        std::sort(activePolicies.begin(),activePolicies.end());
        std::sort(desiredPolicies.begin(),desiredPolicies.end());
        if(activePolicies!=desiredPolicies)return false;
        if(active.GuestType!=desired.GuestType||active.Name!=desired.Name||
            active.ProcessorCount!=desired.ProcessorCount||active.ProcessorLimit!=desired.ProcessorLimit||
            active.ProcessorWeight!=desired.ProcessorWeight||
            active.AllowMemoryOvercommit!=desired.AllowMemoryOvercommit||
            active.EnableDeferredCommit!=desired.EnableDeferredCommit||
            active.ExposeVirtualizationExtensions!=desired.ExposeVirtualizationExtensions||
            active.SecureBoot!=desired.SecureBoot||active.Tpm!=desired.Tpm||
            active.ComPorts.UefiConsole!=desired.ComPorts.UefiConsole||
            FromChipsetInformationConfiguration(active.ChipsetInformation)!=
                FromChipsetInformationConfiguration(desired.ChipsetInformation))return false;
        if(!SameHcsNamespaceIdentity(active.HcsIdentity,desired.HcsIdentity))return false;
        if(!SameHcsVirtioSerial(active.VirtioSerialPorts,desired.VirtioSerialPorts))return false;
        if(active.Gpu.EnableHostDriverStore!=desired.Gpu.EnableHostDriverStore||
            active.StorageIopsMaximum!=desired.StorageIopsMaximum||active.StorageBandwidthMaximum!=desired.StorageBandwidthMaximum||
            active.VideoMonitor.HorizontalResolution!=desired.VideoMonitor.HorizontalResolution||
            active.VideoMonitor.VerticalResolution!=desired.VideoMonitor.VerticalResolution||
            active.SaveStateFile!=desired.SaveStateFile)return false;
        std::set<std::string> activeControllers,desiredControllers;
        for(auto const& controller:active.ScsiControllers)activeControllers.emplace(ScsiControllerKey(controller.Id));
        for(auto const& controller:desired.ScsiControllers)desiredControllers.emplace(ScsiControllerKey(controller.Id));
        if(activeControllers!=desiredControllers)return false;
        auto sameSet=[](auto first,auto second)
        {std::sort(first.begin(),first.end());std::sort(second.begin(),second.end());return first==second;};
        if(active.MirroredNetworking!=desired.MirroredNetworking||active.MirroredAutoReservePorts!=desired.MirroredAutoReservePorts||
            active.MirroredBindCoordination!=desired.MirroredBindCoordination||active.MirroredDnsTunneling!=desired.MirroredDnsTunneling||
            active.MirroredLoopback!=desired.MirroredLoopback||active.MirroredHostAddressLoopback!=desired.MirroredHostAddressLoopback||
            active.MirroredFirewallCreatorId!=desired.MirroredFirewallCreatorId||
            !sameSet(active.MirroredTcpPorts,desired.MirroredTcpPorts)||!sameSet(active.MirroredUdpPorts,desired.MirroredUdpPorts)||
            !sameSet(active.MirroredIgnoredPorts,desired.MirroredIgnoredPorts))return false;
        auto activeCompute=active.ComputeOptions.Configured?FromHcsComputeOptions(active.ComputeOptions):FromHcsComputeOptions(HcsComputeOptions{});
        auto desiredCompute=desired.ComputeOptions.Configured?FromHcsComputeOptions(desired.ComputeOptions):FromHcsComputeOptions(HcsComputeOptions{});
        if(active.ComputeOptions.Configured!=desired.ComputeOptions.Configured||activeCompute!=desiredCompute||
            active.GuestServices.Configured!=desired.GuestServices.Configured||
            (active.GuestServices.Configured&&FromHcsGuestServicesOptions(active.GuestServices)!=FromHcsGuestServicesOptions(desired.GuestServices)))return false;
        for(auto const& adapter:desired.NetworkAdapters)
        {
            auto current=std::find_if(active.NetworkAdapters.begin(),active.NetworkAdapters.end(),
                [&](auto const& item){return item.EndpointId==adapter.EndpointId;});
            if(current==active.NetworkAdapters.end())
            {if(adapter.HcsOptions.Configured)return false;}
            else if(!SameHcsNetworkAdapterOptions(current->HcsOptions,adapter.HcsOptions))return false;
        }
        return true;
    }
}
