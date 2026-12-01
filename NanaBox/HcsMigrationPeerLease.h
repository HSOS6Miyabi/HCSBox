// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationTransport.h"
#include "HcsMigrationTargetAgent.h"
#include <thread>
#include <condition_variable>

namespace NanaBox::HcsMigration
{
class EnrolledTargetLease final:public TargetLease
{
    std::shared_ptr<AuthenticatedPeerChannel> Control,Memory;
    LocalHcsSocket Data;
    PeerBinding Scope;
    std::mutex Gate;
    Json Call(std::string const& action)
    {
        auto result=Control->RoundTrip({{"Version",1},{"Binding",Scope.Describe()},{"Action",action}});
        if(!result.is_object()||result.at("Binding")!=Scope.Describe())throw winrt::hresult_access_denied();
        if(result.contains("HResult"))winrt::throw_hresult(static_cast<HRESULT>(result.at("HResult").get<std::uint32_t>()));
        return result;
    }
public:
    EnrolledTargetLease(PeerEnrollment const& enrollment,std::shared_ptr<AuthenticatedPeerChannel> control,
        std::shared_ptr<AuthenticatedPeerChannel> memory):Control(std::move(control)),Memory(std::move(memory)),Scope(enrollment.Binding())
    {
        if(enrollment.Role()!="Source"||!Control||!Memory||Control->Binding().Describe()!=Scope.Describe()||
            Memory->Binding().Describe()!=Scope.Describe())throw winrt::hresult_access_denied();
        Data=Memory->OpenHcsDataBridge();
    }
    PeerBinding const& Binding()const noexcept{return Scope;}
    void Prepare(Action action)override
    {
        std::lock_guard lock(Gate);auto v=Call("Inspect");auto phase=v.at("Phase").get<std::string>();
        if(action==Action::Initialize&&phase=="Admitted")(void)Call("Create");
        else if(action==Action::Start&&phase=="Created")(void)Call("Start");
        else if(action==Action::Transfer)(void)Call("AuthorizeTransfer");
        else if((action==Action::Recover||action==Action::ResumeRecovered)&&phase!="Fenced")
        {if(v.at("Pending").get<bool>())throw winrt::hresult_error(E_PENDING);(void)Call("Fence");}
    }
    void SourceStopped(std::string const& session,std::string const& sourceRuntime)override
    {
        std::lock_guard lock(Gate);if(session!=Scope.SessionId||sourceRuntime!=Scope.SourceRuntimeId)throw winrt::hresult_access_denied();
        (void)Call("Commit");
    }
    PeerState Inspect(std::string const& session,std::string const& sourceRuntime)override
    {
        std::lock_guard lock(Gate);
        if(session!=Scope.SessionId||sourceRuntime!=Scope.SourceRuntimeId)throw winrt::hresult_access_denied();
        auto v=Call("Inspect");
        PeerState result;result.TargetId=Scope.TargetId;result.SessionId=Scope.SessionId;result.SourceRuntimeId=Scope.SourceRuntimeId;
        result.TargetRuntimeId=v.at("TargetRuntimeId").get<std::string>();result.NativeSessionId=Scope.NativeSessionId;
        result.Authenticated=true;result.AdmissionVerified=!result.TargetRuntimeId.empty();
        result.DestinationStarted=v.at("DestinationStarted").get<bool>();result.TransferCompleted=v.at("TransferCompleted").get<bool>();
        result.DestinationRunning=v.at("DestinationRunning").get<bool>();result.DestinationFenced=v.at("DestinationFenced").get<bool>();
        result.Socket=Data.Socket;result.SocketLifetime=Data.Lifetime;return result;
    }
    Json Fence()
    {std::lock_guard lock(Gate);return Call("Fence");}
};

// Run on the enrolled target service worker, retaining both TLS channels for
// the entire agent lifetime. Disconnect preserves uncertain native resources.
class TargetPeerSession
{
    std::shared_ptr<AuthenticatedPeerChannel> Control,Memory;
    LocalHcsSocket Data;
    std::unique_ptr<TargetAgent> Agent;
    std::mutex WorkerGate;
    std::condition_variable Wake;
    bool Stopping=false;
    std::thread Worker;
public:
    TargetPeerSession(PeerEnrollment enrollment,std::shared_ptr<AuthenticatedPeerChannel> control,
        std::shared_ptr<AuthenticatedPeerChannel> memory):Control(std::move(control)),Memory(std::move(memory))
    {
        if(enrollment.Role()!="Destination"||!Control||!Memory||Control->Binding().Describe()!=enrollment.Binding().Describe()||
            Memory->Binding().Describe()!=enrollment.Binding().Describe())throw winrt::hresult_access_denied();
        Data=Memory->OpenHcsDataBridge();Agent=std::make_unique<TargetAgent>(std::move(enrollment),Data.Socket,Data.Lifetime);
        // Destination operations must progress while the source is blocked in
        // its own transfer. Control RPC polling alone would deadlock both sides.
        Worker=std::thread([this]
        {
            for(;;)
            {
                {std::unique_lock lock(WorkerGate);if(Wake.wait_for(lock,std::chrono::milliseconds(100),[this]{return Stopping;}))return;}
                try
                {
                    auto state=Agent->Execute("Inspect");auto phase=state.at("Phase").get<std::string>();std::string action;
                    if(phase=="Started"&&state.at("TransferAuthorized").get<bool>())action="Transfer";
                    else if(phase=="Transferred"&&state.at("SourceStopProven").get<bool>())action="Finalize";
                    else if(phase=="Finalized"&&state.at("SourceStopProven").get<bool>())action="Resume";
                    if(!action.empty())(void)Agent->Execute(action);
                }
                catch(...){/* Uncertain remains durable; no native replay or recovery. */}
            }
        });
    }
    ~TargetPeerSession()
    {{std::lock_guard lock(WorkerGate);Stopping=true;}Wake.notify_all();if(Worker.joinable())Worker.join();}
    void ServeOne()
    {
        auto request=Control->ReceiveControl();Json response;
        try
        {
            if(!request.is_object()||request.size()!=3||request.at("Version")!=1||request.at("Binding")!=Agent->Binding().Describe())throw winrt::hresult_access_denied();
            response=Agent->Execute(request.at("Action").get<std::string>());
        }
        catch(...){response={{"Binding",Agent->Binding().Describe()},{"HResult",static_cast<std::uint32_t>(winrt::to_hresult())}};}
        Control->SendControl(response);
    }
};
}
