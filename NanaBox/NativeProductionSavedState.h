// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeProductionContinuation.h"
#include "HcsNamespaceApi.h"
#include "PowerTransition.h"
#include "CheckpointGuestLease.h"
#include "NativeProductionSaveSettlement.h"
#include "CheckpointArtifactFile.h"
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace NanaBox
{
    // No worker or callback captures the runtime. Retained contexts own exact
    // native handles until a terminal result, independently of request lifetime.
    class NativeProductionSavedState : public std::enable_shared_from_this<NativeProductionSavedState>
    {
        HcsSystem System;
        HcsOperation Operation;
        std::string Epoch,Owner,SaveTarget,TargetIdentity;
        std::uint64_t TargetCreation=0;
        winrt::handle TargetPin;
        bool Accepted=false,Terminal=true,Verified=false,Mutating=false,CancelAttempted=false;
        HRESULT Status=HCS_E_OPERATION_NOT_STARTED,CancelStatus=HCS_E_OPERATION_NOT_STARTED;
        struct Registry{std::mutex Gate;std::vector<std::shared_ptr<NativeProductionSavedState>> Entries;};
        static Registry& Retained()
        {
            // Process lifetime, with a hard admission limit. Static destruction
            // must not close an unsettled accepted operation.
            static Registry* value=new Registry;return *value;
        }
        void Register()
        {
            auto& registry=Retained();std::lock_guard lock(registry.Gate);
            for(auto const& entry:registry.Entries)if(entry.get()==this)return;
            // Reclaim abandoned, completed read-only probes. A mutating save
            // remains retained for explicit source/journal reconciliation.
            for(auto at=registry.Entries.begin();at!=registry.Entries.end();)
            {
                if(at->use_count()==1&&!(*at)->Recovery&&!(*at)->Mutating&&!(*at)->HasPendingOperation())
                {(*at)->Operation.close();(*at)->System.close();(*at)->Accepted=false;at=registry.Entries.erase(at);}
                else ++at;
            }
            if(registry.Entries.size()>=64)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Too many production native operations are retained.");
            registry.Entries.push_back(shared_from_this());
        }
        static bool Unresolved(HRESULT value)noexcept
        {
            return value==HCS_E_OPERATION_PENDING||value==HCS_E_OPERATION_NOT_STARTED||value==E_HANDLE||
                value==E_INVALIDARG||value==HCS_E_OPERATION_RESULT_ALLOCATION_FAILED;
        }
        void Observe()noexcept
        {
            if(!Accepted||Terminal)return;
            Status=::HcsGetOperationResult(Operation.get(),nullptr);Terminal=!Unresolved(Status);
        }
        void WaitBudget(DWORD budget)noexcept
        {
            auto expires=std::chrono::steady_clock::now()+std::chrono::milliseconds(budget);Observe();
            while(!Terminal&&std::chrono::steady_clock::now()<expires)
            {
                auto left=std::chrono::duration_cast<std::chrono::milliseconds>(expires-std::chrono::steady_clock::now()).count();
                if(left<=0)break;
                (void)::HcsWaitForOperationResult(Operation.get(),static_cast<DWORD>((std::min)(left,static_cast<decltype(left)>(200))),nullptr);
                Observe();
            }
        }
        void CancelAndSettle()noexcept
        {
            // The public contract currently says E_NOTIMPL. Record the actual
            // result; even S_OK would not prove terminal completion.
            CancelAttempted=true;CancelStatus=::HcsCancelOperation(Operation.get());WaitBudget(5000);
        }
        NativeProductionSavedState(VirtualMachineConfiguration const& configuration,std::string epoch)
            :Epoch(std::move(epoch)),Owner(configuration.Name)
        {
            winrt::check_hresult(HcsNamespaceApi::Instance().Open(configuration.HcsIdentity.NamespaceId,
                configuration.HcsIdentity.KernelName(configuration.Name),System.put()));
            Operation.attach(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(Operation.get());
        }
    public:
        // Restricted process memory only. Never project these fields into JSON.
        struct RecoveryContext
        {
            std::shared_ptr<CheckpointGuestLease> Lease;
            std::shared_ptr<NativeProductionContinuationJournal> Journal;
            std::string Before,CaptureSavedContent,ContinuationContent;
            UINT_PTR Generation=0;
            std::shared_ptr<winrt::handle> Stopped;
            std::function<void()> RemoveExitObserver;
            bool StorageCaptureAttempted=false,Published=false,ResumeAttempted=false,TerminationAttempted=false,TerminationSubmitted=false,SourceReleased=false,Continued=false,Thawed=false;
            bool TargetReferenceVerified=false,TargetDeleteRequested=false,TargetDeleted=false,TargetReferenceReleased=false;
            HRESULT TargetCleanupResult=HCS_E_OPERATION_NOT_STARTED;
            ~RecoveryContext(){if(RemoveExitObserver)try{RemoveExitObserver();}catch(...){}}
        };
        std::shared_ptr<RecoveryContext> Recovery;
        std::string const& SourceEpoch()const noexcept{return Epoch;}
        std::string const& Target()const noexcept{return SaveTarget;}
        std::string const& TargetBackingIdentity()const noexcept{return TargetIdentity;}
        void DeleteFailedTarget()
        {
            if(!Recovery||SUCCEEDED(TerminalResult())||TargetIdentity.empty())throw winrt::hresult_illegal_method_call();
            if(Recovery->TargetDeleted)return;
            auto path=winrt::to_hstring(SaveTarget);
            auto missing=[&]()
            {
                auto attributes=::GetFileAttributesW(path.c_str());auto error=::GetLastError();
                return attributes==INVALID_FILE_ATTRIBUTES&&(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND);
            };
            if(Recovery->TargetDeleteRequested)
            {
                if(!missing())throw winrt::hresult_error(E_PENDING,L"The exact failed save target deletion remains unconfirmed; no other file was removed.");
                Recovery->TargetDeleted=true;return;
            }
            winrt::handle file(::CreateFileW(path.c_str(),DELETE|FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)
            {
                // A prior rollback may have unlinked this exact pinned object.
                // Missing names alone cannot prove that an object was deleted.
                FILE_STANDARD_INFO pinned{};
                if(TargetPin&&::GetFileInformationByHandleEx(TargetPin.get(),FileStandardInfo,&pinned,sizeof(pinned))&&pinned.DeletePending&&missing())
                {TargetPin.close();Recovery->TargetDeleteRequested=true;Recovery->TargetDeleted=true;return;}
                throw winrt::hresult_error(E_PENDING,L"The original failed save target cannot be proved present or deleted. Its reference and recovery fence remain retained.");
            }
            auto actual=CheckpointArtifacts::Inspect(file.get());
            if(actual.Identity!=TargetIdentity||actual.Creation!=TargetCreation)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The failed save target was replaced. The unknown file was not deleted.");
            FILE_DISPOSITION_INFO disposition{TRUE};
            winrt::check_bool(::SetFileInformationByHandle(file.get(),FileDispositionInfo,&disposition,sizeof(disposition)));
            Recovery->TargetDeleteRequested=true;file.close();TargetPin.close();
            if(!missing())throw winrt::hresult_error(E_PENDING,L"Deletion of the original failed save target remains pending; its reference and fence were retained.");
            Recovery->TargetDeleted=true;
        }
        HRESULT TerminalResult()
        {Observe();if(Recovery&&!Mutating)return HCS_E_OPERATION_NOT_STARTED;
            if(!Terminal||(!Accepted&&!Mutating))throw SaveStateNativePending();return Status;}
        void CloseExitedSourceHandles()
        {
            Observe();
            if(!Terminal||!Recovery||!Recovery->SourceReleased)
                throw winrt::hresult_illegal_method_call();
            // Release the old HCS owner before reusing its identity. The
            // process context and registry slot remain fenced until real thaw.
            Operation.close();System.close();
        }
        void ConfirmReconciled()
        {
            if(Recovery&&!Recovery->Thawed)throw winrt::hresult_illegal_method_call();
            Mutating=false;Recovery.reset();CloseIfSettled();
        }
        // A fresh read-only operation verifies the exact retained owner. Unknown
        // state leaves the fence in place; native save success alone is no exit.
        void RequireOwnerState(char const* state)
        {
            HcsOperation query;query.attach(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(query.get());
            winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(),query.get(),nullptr));
            PWSTR raw=nullptr;auto status=::HcsWaitForOperationResult(query.get(),5000,&raw);
            std::wstring content=raw?raw:L"";if(raw)::LocalFree(raw);winrt::check_hresult(status);
            auto properties=nlohmann::json::parse(winrt::to_string(content));
            if(properties.at("Owner").get<std::string>()!=Owner||
                CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(Epoch)||
                properties.at("State")!=state)
                throw winrt::hresult_error(E_PENDING,L"The exact source owner state has not been confirmed. Retain the recovery fence.");
        }
        void RequirePausedOwner(){RequireOwnerState("Paused");}
        static std::shared_ptr<NativeProductionSavedState> Create(VirtualMachineConfiguration const& configuration,std::string const& epoch)
        {return std::shared_ptr<NativeProductionSavedState>(new NativeProductionSavedState(configuration,epoch));}
        bool HasPendingOperation()noexcept{Observe();return Accepted&&!Terminal;}
        bool MutatingOperation()const noexcept{return Mutating&&Accepted;}
        nlohmann::json Inspect()
        {
            Observe();return {{"SourceRuntimeEpoch",Epoch},{"MutatingSave",Mutating},{"Accepted",Accepted},
                {"State",!Accepted?"NotSubmitted":Terminal?"Terminal":Status==HCS_E_OPERATION_PENDING?"Pending":"Unknown"},
                {"Terminal",Terminal},{"Result",static_cast<std::int32_t>(Status)},
                {"CancelAttempted",CancelAttempted},{"CancelResult",static_cast<std::int32_t>(CancelStatus)},
                {"SettlementBudgetMilliseconds",5000},
                {"NativeOperationId",Operation.get()?::HcsGetOperationId(Operation.get()):HCS_INVALID_OPERATION_ID}};
        }
        void CloseIfSettled()noexcept
        {
            Observe();if((Accepted&&!Terminal)||Recovery)return;
            Operation.close();System.close();Accepted=false;
            auto& registry=Retained();std::lock_guard lock(registry.Gate);
            registry.Entries.erase(std::remove_if(registry.Entries.begin(),registry.Entries.end(),
                [&](auto const& item){return item.get()==this;}),registry.Entries.end());
        }
        void Close(){if(HasPendingOperation())throw SaveStateNativePending();CloseIfSettled();}
        void Verify()
        {
            Register();winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(),Operation.get(),nullptr));
            Accepted=true;Terminal=false;Mutating=false;Status=HCS_E_OPERATION_PENDING;WaitBudget(5000);
            if(!Terminal)
            {
                CancelAndSettle();
                if(!Terminal)throw winrt::hresult_error(E_PENDING,L"The read-only source identity query remains pending. Its context is retained; the guest was not paused or changed.");
                throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT,L"The source identity query exceeded its deadline; no guest mutation was performed.");
            }
            winrt::check_hresult(Status);
            PWSTR raw=nullptr;auto status=::HcsGetOperationResult(Operation.get(),&raw);
            std::wstring content=raw?raw:L"";if(raw)::LocalFree(raw);winrt::check_hresult(status);
            auto properties=nlohmann::json::parse(winrt::to_string(content));
            if(properties.at("Owner").get<std::string>()!=Owner||
                CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(Epoch))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Verified=true;
        }
        void Save(winrt::hstring const& options,NativeProductionContinuationDeadline const& deadline)
        {
            if(!Verified||HasPendingOperation())throw winrt::hresult_illegal_method_call();
            SaveTarget=nlohmann::json::parse(winrt::to_string(options)).at("SaveStateFilePath").get<std::string>();
            TargetPin.attach(::CreateFileW(winrt::to_hstring(SaveTarget).c_str(),FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(TargetPin.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            auto target=CheckpointArtifacts::Inspect(TargetPin.get());TargetIdentity=target.Identity;TargetCreation=target.Creation;
            deadline.Require();Register();
            Mutating=true;
            winrt::check_hresult(SettleNativeProductionSave(Status,Accepted,Terminal,CancelAttempted,CancelStatus,
                [&]{return ::HcsSaveComputeSystem(System.get(),Operation.get(),options.c_str());},
                [&](std::uint32_t budget){WaitBudget(static_cast<DWORD>(budget));},
                // WaitBudget already observes this exact operation. Preserve
                // that confirmed native result rather than issuing a second
                // query that could replace it with a transient read failure.
                [&]{return Status;},
                [&]{return ::HcsCancelOperation(Operation.get());},
                [&]{return deadline.WaitMilliseconds();},
                [](HRESULT value){return Unresolved(value);}));
        }
    };
}
