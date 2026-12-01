// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/base.h>

namespace NanaBox::HcsClones
{
using Json=nlohmann::json;
enum class Action { Plan, List, SaveAsTemplate, Inspect, CloneCreate, PrepareForClone };
struct Request
{
    Action Operation=Action::Plan;
    std::string RuntimeId,RequestId,TemplateId,ExpectedState;
    std::uint64_t ExpectedRevision=0;
    bool Confirmed=false;
};
// Canonical semantic payload retained with the intent. This binds idempotency
// to the complete typed mutation rather than only to its caller-supplied ID.
inline Json MutationPayload(Request const& request)
{
    auto action=request.Operation==Action::SaveAsTemplate?"SaveAsTemplate":
        request.Operation==Action::PrepareForClone?"PrepareForClone":"CloneCreate";
    return {{"Version",1},{"Action",action},{"ExpectedRuntimeId",request.RuntimeId},{"RequestId",request.RequestId},
        {"ExpectedRevision",request.ExpectedRevision},{"ExpectedSourceState",request.ExpectedState},{"RequireConfirmation",request.Confirmed}};
}
inline Request Parse(Json const& value)
{
    if(!value.is_object()||value.dump().size()>16384||!value.at("Version").is_number_integer()||value.at("Version")!=1)
        throw winrt::hresult_invalid_argument(L"Invalid HCS clone request.");
    Request result;result.RuntimeId=CanonicalNativeCheckpointId(value.at("ExpectedRuntimeId").get<std::string>());
    auto action=value.at("Action").get<std::string>();std::set<std::string> fields{"Version","Action","ExpectedRuntimeId"};
    if(action=="Plan")result.Operation=Action::Plan;
    else if(action=="List")result.Operation=Action::List;
    else if(action=="Inspect")
    {result.Operation=Action::Inspect;fields.emplace("TemplateId");result.TemplateId=CanonicalNativeCheckpointId(value.at("TemplateId").get<std::string>());}
    else if(action=="SaveAsTemplate"||action=="CloneCreate"||action=="PrepareForClone")
    {
        result.Operation=action=="SaveAsTemplate"?Action::SaveAsTemplate:action=="PrepareForClone"?Action::PrepareForClone:Action::CloneCreate;
        fields.insert({"RequestId","ExpectedRevision","ExpectedSourceState","RequireConfirmation"});
        result.RequestId=CanonicalNativeCheckpointId(value.at("RequestId").get<std::string>());
        auto const& revision=value.at("ExpectedRevision");
        if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))throw winrt::hresult_invalid_argument();
        result.ExpectedRevision=revision.get<std::uint64_t>();result.ExpectedState=value.at("ExpectedSourceState").get<std::string>();
        if(result.ExpectedState!="Paused"&&result.ExpectedState!="SavedAsTemplate")throw winrt::hresult_invalid_argument(L"Explicitly select the source's current paused/template state.");
        if(!value.at("RequireConfirmation").is_boolean()||!value.at("RequireConfirmation").get<bool>())
            throw winrt::hresult_invalid_argument(L"Confirm the source-state side effect before saving a template.");
        result.Confirmed=true;
    }
    else throw winrt::hresult_invalid_argument(L"Unknown HCS clone action.");
    for(auto const& [key,item]:value.items())if(!fields.count(key))throw winrt::hresult_invalid_argument(L"Unexpected HCS clone argument.");
    return result;
}
}
