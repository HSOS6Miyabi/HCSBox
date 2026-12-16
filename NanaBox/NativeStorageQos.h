// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace NanaBox
{
    // HCS 2.0 VirtualMachine.StorageQoS has exactly two documented uint64
    // maxima. Bandwidth is in bytes/sec, not bits/sec or a VMMS policy ID.
    // https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference#storageqos
    inline nlohmann::json BuildHcsStorageQos(std::uint64_t iopsMaximum,std::uint64_t bytesPerSecondMaximum)
    {
        auto settings=nlohmann::json::object();
        if(iopsMaximum)settings["IopsMaximum"]=iopsMaximum;
        if(bytesPerSecondMaximum)settings["BandwidthMaximum"]=bytesPerSecondMaximum;
        return settings;
    }

    inline void RejectHcsStorageQosExpertSettings(nlohmann::json const& additional)
    {
        if(!additional.is_object())throw std::invalid_argument("AdditionalHcsSettings must be a JSON object");
        for(auto const& item:additional.items())
        {
            constexpr std::string_view reserved="storageqos";
            auto const& key=item.key();
            if(key.size()!=reserved.size())continue;
            bool match=true;
            for(std::size_t i=0;i<key.size();++i)
            {
                auto ch=key[i];
                if(ch>='A'&&ch<='Z')ch=static_cast<char>(ch-'A'+'a');
                if(ch!=reserved[i]){match=false;break;}
            }
            if(match)throw std::invalid_argument(
                "VirtualMachine.StorageQoS is managed: use StorageIopsMaximum and StorageBandwidthMaximum. Native HCS does not use VMMS per-disk IOPS reservations or policy IDs here.");
        }
    }
}
