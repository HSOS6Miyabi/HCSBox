// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <string_view>

namespace NanaBox::HcsContainers::RecoveryEvidence
{
    enum class InventoryId { Invalid, Unrelated, Exact, Ambiguous };
    constexpr std::string_view WithoutGuidBraces(std::string_view id) noexcept
    {
        if(id.size()==38&&id.front()=='{'&&id.back()=='}')return id.substr(1,36);
        return id;
    }
    constexpr char LowerHex(char value) noexcept
    {return value>='A'&&value<='F'?static_cast<char>(value-'A'+'a'):value;}
    constexpr InventoryId CompareId(std::string_view expected,std::string_view observed) noexcept
    {
        if(expected.empty()||observed.empty()||expected.find('\0')!=expected.npos||observed.find('\0')!=observed.npos)
            return InventoryId::Invalid;
        if(expected==observed)return InventoryId::Exact;
        // A differently spelled generated GUID is not evidence of absence.
        // Only the runtime's existing exact identity verifier may admit it.
        auto first=WithoutGuidBraces(expected),second=WithoutGuidBraces(observed);
        if(first.size()!=36||second.size()!=36)return InventoryId::Unrelated;
        for(std::size_t index=0;index<first.size();++index)
            if(LowerHex(first[index])!=LowerHex(second[index]))return InventoryId::Unrelated;
        return InventoryId::Ambiguous;
    }

    enum class ProcessRecovery { NotApplicable, ObservationFailed, ContainerOnly, ExactRunningOwner };
    constexpr ProcessRecovery ClassifyProcessRecovery(bool recovering,std::string_view action,std::string_view phase,
        bool reconciled,bool exactRunningOwner) noexcept
    {
        using Result=ProcessRecovery;
        if(!recovering||action!="Process"||(phase!="Pending"&&phase!="Uncertain"))return Result::NotApplicable;
        if(!reconciled)return Result::ObservationFailed;
        return exactRunningOwner?Result::ExactRunningOwner:Result::ContainerOnly;
    }

    constexpr bool AbsenceLeavesCreateUncertain(bool hosted,std::string_view action,
        std::string_view phase,bool runtimePreviouslyObserved,bool observedAbsent) noexcept
    {
        return !hosted&&!runtimePreviouslyObserved&&observedAbsent&&action=="Create"&&(phase=="Pending"||phase=="Uncertain");
    }
}
