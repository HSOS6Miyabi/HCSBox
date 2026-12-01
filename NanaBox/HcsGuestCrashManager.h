// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsGuestCrashRequest.h"
#include "HcsNamespaceApi.h"

namespace NanaBox::HcsGuestCrash
{
    // Explicit dependency interface for isolated native-adapter fixtures. The
    // default runtime constructor always installs the real owned HCS backend.
    struct CrashOperation
    {
        virtual ~CrashOperation()=default;
        virtual HRESULT Submit()=0;
        virtual HRESULT Wait(DWORD milliseconds)=0;
        virtual HRESULT Result()=0;
    };
    struct Dependencies
    {
        virtual ~Dependencies()=default;
        virtual bool CrashExportPresent()const=0;
        virtual nlohmann::json Query()=0;
        virtual std::unique_ptr<CrashOperation> Prepare()=0;
    };
    // Owner-thread only. Each inspected revision permits at most one native submission.
    class OwnedManager
    {
        std::string Name,Epoch;std::uint64_t Revision=0;
        std::unique_ptr<Dependencies> Backend;
        std::unique_ptr<CrashOperation> Pending;bool Submitted=false;
        struct Api
        {
            HMODULE Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            decltype(&::HcsCrashComputeSystem) Crash=Module?reinterpret_cast<decltype(Crash)>(::GetProcAddress(Module,"HcsCrashComputeSystem")):nullptr;
            // Pinned for process lifetime; the capability never invokes the export.
        };
        static Api& Functions(){static auto value=new Api;return *value;}
        class NativeDependencies final:public Dependencies
        {
            HCS_SYSTEM System=nullptr;
            class NativeOperation final:public CrashOperation
            {
                HCS_SYSTEM System;HcsWorkflows::Operation Operation;
            public:
                explicit NativeOperation(HCS_SYSTEM system):System(system){}
                HRESULT Submit()override
                {
                    auto status=Functions().Crash(System,Operation.get(),nullptr);
                    if(SUCCEEDED(status))Operation.MarkSubmitted();return status;
                }
                HRESULT Wait(DWORD milliseconds)override
                {HcsWorkflows::Document document;return Operation.Wait(milliseconds,document);}
                HRESULT Result()override
                {HcsWorkflows::Document document;return Operation.Result(document);}
            };
        public:
            NativeDependencies(std::string const& name,std::string const& namespaceId)
            {winrt::check_hresult(HcsNamespaceApi::Instance().Open(namespaceId,name,&System));}
            ~NativeDependencies(){if(System)::HcsCloseComputeSystem(System);}
            bool CrashExportPresent()const override{return Functions().Crash!=nullptr;}
            nlohmann::json Query()override
            {
                HcsWorkflows::Operation operation;winrt::check_hresult(::HcsGetComputeSystemProperties(System,operation.get(),L"{}"));operation.MarkSubmitted();
                HcsWorkflows::Document document;winrt::check_hresult(operation.Wait(5000,document));return document.Parse();
            }
            std::unique_ptr<CrashOperation> Prepare()override{return std::make_unique<NativeOperation>(System);}
        };
        nlohmann::json Query()
        {
            auto value=Backend->Query();
            if(value.value("SystemType",std::string())!="VirtualMachine"||
                CanonicalNativeCheckpointId(value.at("RuntimeId").get<std::string>())!=Epoch||
                (value.contains("Id")&&value.at("Id")!=Name))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The selected guest runtime changed.");
            return value;
        }
    public:
        OwnedManager(std::string const& name,std::string const& epoch,std::string const& namespaceId)
            :OwnedManager(name,epoch,std::make_unique<NativeDependencies>(name,namespaceId)){}
        OwnedManager(std::string const& name,std::string const& epoch,std::unique_ptr<Dependencies> dependencies)
            :Name(name),Epoch(CanonicalNativeCheckpointId(epoch)),Backend(std::move(dependencies))
        {
            if(!Backend)throw winrt::hresult_invalid_argument(L"Guest crash dependencies are required.");
            (void)Query();
        }
        ~OwnedManager()=default;
        OwnedManager(OwnedManager const&)=delete;OwnedManager& operator=(OwnedManager const&)=delete;
        nlohmann::json Execute(Request const& request)
        {
            if(request.RuntimeId!=Epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            auto properties=Query();auto state=properties.value("State",std::string());auto supported=Backend->CrashExportPresent();
            nlohmann::json result={{"Version",1},{"Success",true},{"RuntimeId",Epoch},{"Revision",Revision},
                {"CrashExportPresent",supported},{"HostOperationVerified",false},{"State",state},{"Submitted",Submitted},
                {"Warning","Sends a guest NMI and may crash or restart the guest, lose unsaved data, and produce no dump. Dump creation depends on guest configuration."}};
            if(request.Operation==Action::Inspect)
            {
                if(Pending){auto status=Pending->Result();result["HResult"]=static_cast<std::uint32_t>(status);}
                return result;
            }
            if(!supported)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),L"This host does not export HcsCrashComputeSystem.");
            if(!request.Confirmed||request.ExpectedRevision!=Revision||Submitted)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"This confirmation is stale or a crash request was already submitted. Inspect the guest before any further diagnosis.");
            if(state!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),L"Guest crash diagnosis requires a running guest.");
            auto operation=Backend->Prepare();if(!operation)throw winrt::hresult_error(E_UNEXPECTED);
            // Consume before the native call: transport errors and native failures never authorize replay.
            ++Revision;Submitted=true;Pending=std::move(operation);
            auto status=Pending->Submit();
            if(SUCCEEDED(status))status=Pending->Wait(5000);
            result["Revision"]=Revision;result["Submitted"]=true;result["HResult"]=static_cast<std::uint32_t>(status);
            result["Success"]=SUCCEEDED(status);result["GuestDumpVerified"]=false;
            result["Outcome"]=SUCCEEDED(status)?"NativeOperationCompleted":"NativeFailureOrOutcomeUncertain";
            return result;
        }
    };
}
