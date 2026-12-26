// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciConfiguration.h"

namespace NanaBox::GpuPciSelection
{
    using SelectedInterfaces = std::map<std::string,std::uint16_t>;
    using Observation = std::map<std::string,std::string>;
    // Different Windows identifiers cannot be compared directly: a GPU-PV
    // interface is not the host PnP instance ID consumed by DDA.
    template<typename ResolvePnp>
    Observation Observe(SelectedInterfaces const& selected, VirtualPciConfiguration const& physical,
        std::vector<std::string> const& catalog, ResolvePnp&& resolve)
    {
        Observation result;
        if(selected.empty()||physical.Devices.empty())return result;
        std::map<std::string,std::vector<std::string const*>> indexes;
        for(auto const& item:catalog)indexes[VirtualPciFold(item)].push_back(&item);
        std::set<std::string> dda;
        for(auto const& [id,device]:physical.Devices)
            for(auto const& function:device.Functions)dda.insert(VirtualPciFold(function.DeviceInstancePath));
        for(auto const& [interfaceId,partition]:selected)
        {
            VirtualPciText(interfaceId,"GPU-PV interface");
            auto key=VirtualPciFold(interfaceId);
            auto found=indexes.find(key);
            if(found==indexes.end()||found->second.size()!=1)
                throw std::invalid_argument("A configured GPU-PV interface is not uniquely present in the host catalogue.");
            if(result.count(key))throw std::invalid_argument("GPU-PV selection repeats one host interface.");
            std::string pnp=resolve(*found->second.front());
            VirtualPciText(pnp,"GPU-PV host PnP instance");
            pnp=VirtualPciFold(std::move(pnp));
            if(dda.count(pnp))
                throw std::invalid_argument("Explicit GPU-PV and physical PCI settings select the same host PnP device.");
            result.emplace(std::move(key),std::move(pnp));
        }
        return result;
    }
}
