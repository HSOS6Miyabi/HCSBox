// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/base.h>
#include <set>

namespace NanaBox::HcsMigration
{
using Json=nlohmann::json;
enum class Action { Plan, Inspect, Initialize, Start, Transfer, Finalize, Recover, ResumeRecovered, CommitTarget };
struct Request
{
    Action Operation=Action::Plan;
    std::string RuntimeId,SessionId,RequestId,ExpectedPhase,TargetId;
    std::uint64_t ExpectedRevision=0;
    bool Confirmed=false;
};
inline Request Parse(Json const& value)
{
    if(!value.is_object()||value.dump().size()>16384||value.at("Version")!=1)
        throw winrt::hresult_invalid_argument(L"Invalid native HCS migration request.");
    Request result;result.RuntimeId=CanonicalNativeCheckpointId(value.at("ExpectedRuntimeId").get<std::string>());
    auto action=value.at("Action").get<std::string>();std::set<std::string> fields{"Version","Action","ExpectedRuntimeId"};
    if(action=="Plan")result.Operation=Action::Plan;
    else if(action=="Inspect")result.Operation=Action::Inspect;
    else
    {
        if(action=="Initialize")result.Operation=Action::Initialize;
        else if(action=="Start")result.Operation=Action::Start;
        else if(action=="Transfer")result.Operation=Action::Transfer;
        else if(action=="Finalize")result.Operation=Action::Finalize;
        else if(action=="Recover")result.Operation=Action::Recover;
        else if(action=="ResumeRecovered")result.Operation=Action::ResumeRecovered;
        else if(action=="CommitTarget")result.Operation=Action::CommitTarget;
        else throw winrt::hresult_invalid_argument(L"Unknown native HCS migration action.");
        fields.insert({"SessionId","RequestId","TargetId","ExpectedRevision","ExpectedPhase","RequireConfirmation"});
        result.SessionId=CanonicalNativeCheckpointId(value.at("SessionId").get<std::string>());
        result.RequestId=CanonicalNativeCheckpointId(value.at("RequestId").get<std::string>());
        result.TargetId=CanonicalNativeCheckpointId(value.at("TargetId").get<std::string>());
        auto const& revision=value.at("ExpectedRevision");
        if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))throw winrt::hresult_invalid_argument();
        result.ExpectedRevision=revision.get<std::uint64_t>();result.ExpectedPhase=value.at("ExpectedPhase").get<std::string>();
        if(result.ExpectedPhase.size()>64||!value.at("RequireConfirmation").is_boolean()||!value.at("RequireConfirmation").get<bool>())
            throw winrt::hresult_invalid_argument(L"Confirm the exact migration phase and its source-state side effect.");
        result.Confirmed=true;
    }
    for(auto const& [key,item]:value.items())if(!fields.count(key))throw winrt::hresult_invalid_argument(L"Unexpected migration field; credentials, native options, paths and handles are not accepted.");
    return result;
}
}
