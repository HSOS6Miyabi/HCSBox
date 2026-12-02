// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciLiveRequest.h"
#include "HcsNamespaceIdentity.h"
#include <Windows.h>
#include <computecore.h>
namespace NanaBox::VirtualPciLive
{
    using Json=nlohmann::json;
    inline std::uint64_t Unsigned(Json const& value)
    {
        if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0))
            throw std::invalid_argument("Virtual PCI live counters must be unsigned integers");
        return value.get<std::uint64_t>();
    }
    inline void Validate(Json const& value)
    {
        if(value.dump().size()>48*1024)throw std::invalid_argument("Virtual PCI live request exceeds its 48 KiB wire budget");
        VirtualPciKnownFields(value,{"Version","Action","RequestId","RuntimeId","Epoch","VmIdentity","ExpectedRevision","InstanceId","Device","ExpectedActiveDevice","Confirmed","OwnerInstance"});
        if(Unsigned(value.at("Version"))!=1)throw std::invalid_argument("Unsupported Virtual PCI live protocol");
        auto action=value.at("Action").get<std::string>();
        if(action=="Inspect")
        {
            if(value.size()==3&&value.contains("InstanceId"))ValidateVirtualPciId(value.at("InstanceId").get<std::string>());
            else if(value.size()!=2)throw std::invalid_argument("Virtual PCI Inspect has no mutation payload");
            return;
        }
        if(action!="Add"&&action!="Remove"&&action!="Settle"&&action!="ForcePowerOff")throw std::invalid_argument("Unsupported Virtual PCI live action");
        (void)CanonicalNativeCheckpointId(value.at("RuntimeId").get<std::string>());
        VirtualPciText(value.at("VmIdentity").get<std::string>(),"VM identity");
        if(!Unsigned(value.at("Epoch")))throw std::invalid_argument("A live runtime epoch is required");
        if(action=="ForcePowerOff")
        {
            if(value.size()!=7||!value.at("Confirmed").is_boolean()||!value.at("Confirmed").get<bool>())
                throw std::invalid_argument("Force power off requires explicit confirmation of this exact inspected epoch");
            auto const& owner=value.at("OwnerInstance");
            VirtualPciKnownFields(owner,{"RuntimeId","ProcessId","ProcessCreationTime","Generation"});
            if(owner.size()!=4||CanonicalNativeCheckpointId(owner.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(value.at("RuntimeId").get<std::string>())||
                !Unsigned(owner.at("ProcessId"))||Unsigned(owner.at("ProcessId"))>UINT32_MAX||!Unsigned(owner.at("ProcessCreationTime"))||
                Unsigned(owner.at("Generation"))!=Unsigned(value.at("Epoch")))
                throw std::invalid_argument("Force power off needs the captured process, creation time and runtime generation proof");
            return;
        }
        (void)CanonicalNativeCheckpointId(value.at("RequestId").get<std::string>());
        if(action=="Settle")
        {if(value.size()!=6)throw std::invalid_argument("Settle cannot supply a new device or native request");return;}
        (void)Unsigned(value.at("ExpectedRevision"));ValidateVirtualPciId(value.at("InstanceId").get<std::string>());
        auto field=action=="Add"?"Device":"ExpectedActiveDevice";
        if(value.size()!=9||!value.contains(field))throw std::invalid_argument("Invalid typed Virtual PCI mutation payload");
        auto parsed=ToVirtualPciConfiguration(Json{{value.at("InstanceId").get<std::string>(),value.at(field)}});
        (void)ValidateVirtualPci(parsed);
    }
    inline VirtualPciLiveRequest Typed(Json const& value)
    {
        Validate(value);auto action=value.at("Action").get<std::string>();
        if(action!="Add"&&action!="Remove")throw std::invalid_argument("No native request for this action");
        VirtualPciLiveRequest result;result.Operation=action=="Add"?VirtualPciLiveOperation::Add:VirtualPciLiveOperation::Remove;
        result.InstanceId=value.at("InstanceId").get<std::string>();result.ExpectedVmIdentity=value.at("VmIdentity").get<std::string>();
        result.ExpectedRuntimeEpoch=Unsigned(value.at("Epoch"));
        auto device=ToVirtualPciConfiguration(Json{{result.InstanceId,value.at(action=="Add"?"Device":"ExpectedActiveDevice")}}).Devices.at(result.InstanceId);
        if(action=="Add")result.Device=device;else result.ExpectedActiveDevice=device;
        return result;
    }
    inline bool Unknown(HRESULT result)noexcept
    {return result==HCS_E_OPERATION_PENDING||result==HCS_E_OPERATION_NOT_STARTED||result==E_PENDING||result==HRESULT_FROM_WIN32(ERROR_TIMEOUT);}
}
