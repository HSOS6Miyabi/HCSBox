// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsGuestCrashView.h"
#include "HcsWerReportView.h"
#include <functional>
#include <memory>
#include <mutex>

namespace NanaBox
{
    // A dialog retains one selected service registration and one worker epoch.
    // Refreshing a report never silently binds the dialog to a replacement VM.
    class HcsRuntimeDiagnosticsBinding
    {
        using Json=nlohmann::json;
        Json Scope,Instance=nullptr;
        std::string Id,Runtime;
        std::function<Json(Json const&)> Execute;
        std::mutex Gate;
        Json Request(std::string const& action)const
        {auto result=Scope;result["Action"]=action;result["Id"]=Id;return result;}
        void BindLocked()
        {
            if(!Instance.is_null())return;
            auto result=Execute(Request("GuestRuntimeStatus"));
            if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"The selected runtime status is unavailable.");
            auto instance=result.at("Instance");
            auto runtime=CanonicalNativeCheckpointId(result.at("RuntimeId").get<std::string>());
            if(!instance.is_object())throw winrt::hresult_invalid_argument();
            Instance=std::move(instance);Runtime=std::move(runtime);
        }
        Json CallLocked(std::string const& action,Json const& inner)
        {
            auto request=Request(action);request["ExpectedInstance"]=Instance;request["Request"]=inner;
            return Execute(request);
        }
    public:
        HcsRuntimeDiagnosticsBinding(Json scope,std::string id,std::function<Json(Json const&)> execute):
            Scope(std::move(scope)),Id(std::move(id)),Execute(std::move(execute))
        {
            if(!Scope.is_object()||Id.empty()||!Execute)throw winrt::hresult_invalid_argument();
            for(auto const& [key,value]:Scope.items())if(key!="Root"&&key!="ServiceName")throw winrt::hresult_invalid_argument();
        }
        Json Bind()
        {std::lock_guard lock(Gate);BindLocked();return {{"RuntimeId",Runtime}};}
        Json GuestCrash(Json const& request)
        {
            auto parsed=HcsGuestCrash::Parse(request);std::lock_guard lock(Gate);BindLocked();
            if(parsed.RuntimeId!=Runtime)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            return CallLocked("GuestCrash",request);
        }
        Json WerPlan()
        {
            std::lock_guard lock(Gate);BindLocked();
            return CallLocked("HcsWerReport",{{"Version",1},{"Action","HcsWerReportPlan"},{"RuntimeId",Runtime}});
        }
        Json WerSubmit(Json const& request)
        {
            HcsWerReports::ValidateRequest(request);std::lock_guard lock(Gate);BindLocked();
            auto action=request.at("Action").get<std::string>();
            if((action!="HcsSubmitWerReport"&&action!="HcsDismissWerReport")||CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=Runtime)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            return CallLocked("HcsWerReport",request);
        }
        static GuestCrashViewOperations GuestCrashOperations(std::shared_ptr<HcsRuntimeDiagnosticsBinding> binding)
        {return {[binding](){return binding->Bind();},[binding](Json const& request){return binding->GuestCrash(request);}};}
        static HcsWerReportViewOperations WerOperations(std::shared_ptr<HcsRuntimeDiagnosticsBinding> binding)
        {return {[binding](){return binding->WerPlan();},[binding](Json const& request){return binding->WerSubmit(request);}};}
    };
}
