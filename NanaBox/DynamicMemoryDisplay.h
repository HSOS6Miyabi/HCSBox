// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace NanaBox
{
    enum class DynamicMemoryDisplayedEvidence { Legacy, LastObserved, Pending, Unconfirmed, Suspended, Halted, Disabled, Unavailable };
    struct DynamicMemoryDisplay
    {
        DynamicMemoryDisplayedEvidence Evidence=DynamicMemoryDisplayedEvidence::Unavailable;
        std::optional<std::uint64_t> AssignedMiB, AgeSeconds, PendingTargetMiB, RequestedTargetMiB;
    };

    template<class Json>
    DynamicMemoryDisplay ReadDynamicMemoryDisplay(Json const& snapshot)
    {
        using E=DynamicMemoryDisplayedEvidence;
        auto number=[](Json const& object,char const* name,bool nonzero)->std::optional<std::uint64_t>
        {
            auto value=object.find(name);
            if(value==object.end()||!value->is_number_integer()||
                (!value->is_number_unsigned()&&value->template get<std::int64_t>()<0))return {};
            auto found=value->template get<std::uint64_t>();
            if(nonzero&&!found)return {};
            return found;
        };
        DynamicMemoryDisplay result;
        auto evidence=snapshot.find("AssignmentEvidence");
        if(evidence==snapshot.end())result.Evidence=E::Legacy;
        else if(evidence->is_object())
        {
            auto condition=evidence->find("Condition");
            if(condition!=evidence->end()&&condition->is_string())
            {
                auto const what=condition->template get<std::string_view>();
                if(what=="LastObserved")result.Evidence=E::LastObserved;
                else if(what=="ResizePending")result.Evidence=E::Pending;
                else if(what=="ResizeUnconfirmed")result.Evidence=E::Unconfirmed;
                else if(what=="Suspended")result.Evidence=E::Suspended;
                else if(what=="AdjustmentHalted")result.Evidence=E::Halted;
                else if(what=="Disabled")result.Evidence=E::Disabled;
                if(result.Evidence!=E::Unavailable)result.AgeSeconds=number(*evidence,"AgeSeconds",false);
            }
        }
        if(result.Evidence==E::Legacy||result.AgeSeconds)result.AssignedMiB=number(snapshot,"AssignedMiB",true);
        if(result.Evidence==E::Legacy||result.Evidence==E::Pending||result.Evidence==E::Unconfirmed)
            result.PendingTargetMiB=number(snapshot,"PendingTargetMiB",true);
        result.RequestedTargetMiB=number(snapshot,"TargetMiB",true);
        return result;
    }
}
