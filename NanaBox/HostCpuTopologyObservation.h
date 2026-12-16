// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <optional>

namespace NanaBox::HostCpuTopologyObservation
{
    // HCS LogicalProcessor ordinals are unsigned. Missing or malformed
    // evidence is not interchangeable with the valid ordinal zero.
    template<class Json>
    std::optional<std::uint32_t> ReadOrdinal(Json const& source,char const* key,std::uint32_t maximum)
    {
        if(!source.is_object())return {};
        auto field=source.find(key);
        if(field==source.end()||!field->is_number_integer())return {};
        if(!field->is_number_unsigned()&&field->template get<std::int64_t>()<0)return {};
        auto value=field->template get<std::uint64_t>();
        if(value>maximum)return {};
        return static_cast<std::uint32_t>(value);
    }
}
