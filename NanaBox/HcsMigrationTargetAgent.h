// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationPeerEnrollment.h"
#include "HcsLayerVmStorageScope.h"
#include <mutex>

namespace NanaBox::HcsMigration
{
// A single admitted destination; serialized independently of the source owner.
// The caller is an authenticated peer dispatcher, never guest JSON.
class TargetAgent
{
    PeerEnrollment Enrollment;
    HCS_SYSTEM System=nullptr;
    std::unique_ptr<HcsWorkflows::Operation> Pending;
    std::shared_ptr<void> SocketLifetime;
    HANDLE Socket=nullptr;
    std::string Phase="Admitted",Next,RuntimeId;
    Json State;
    std::vector<winrt::handle> Pins;
    std::vector<std::wstring> GrantPaths;
    std::string ReferenceLease;
    bool Submitted=false,StartAcknowledged=false,TransferAcknowledged=false,TransferAuthorized=false,SourceStopProven=false;
    std::mutex Gate;
    static bool Unfinished(HRESULT h)
    {return h==E_PENDING||h==HRESULT_FROM_WIN32(ERROR_TIMEOUT)||h==static_cast<HRESULT>(0x80370117)||h==static_cast<HRESULT>(0x80370118);}
    static void RequireStorageConsistency()
    {
        // HCS live-migration TCP transfers memory, not a continuously updated
        // disk replica. Local file identity, pre-copy and administrator intent
        // cannot prove a common final storage cut. No provider is installed in
        // this target implementation. A future shared-backend/replication
        // implementation must independently verify the bound final cut here;
        // neither enrollment JSON nor a caller boolean can bypass this gate.
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
            L"Destination migration requires a verified shared-storage or replication final-cut provider; local disk admission is insufficient.");
    }
    std::filesystem::path JournalPath(HcsLayers::Store const& store)const
    {return store.RootPath()/(std::wstring(L"migration-target-")+winrt::to_hstring(Enrollment.Binding().SessionId).c_str()+L".json");}
    void Persist()
    {
        HcsLayers::Store store;
        State={{"Version",1},{"Binding",Enrollment.Binding().Describe()},{"Phase",Phase},{"NextPhase",Next},
            {"TargetRuntimeId",RuntimeId},{"ReferenceLease",ReferenceLease},{"StartAcknowledged",StartAcknowledged},{"TransferAcknowledged",TransferAcknowledged},
            {"TransferAuthorized",TransferAuthorized},{"SourceStopProof",SourceStopProven?Enrollment.Binding().Describe():Json(nullptr)}};
        store.WriteMetadata(JournalPath(store),State);
    }
    Json Query()
    {
        if(!System)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY));
        auto operation=std::make_unique<HcsWorkflows::Operation>();
        winrt::check_hresult(::HcsGetComputeSystemProperties(System,operation->get(),L"{}"));operation->MarkSubmitted();
        HcsWorkflows::Document document;auto status=operation->Wait(5000,document);
        // A query operation is retained too if its completion was not observed.
        if(Unfinished(status)){(void)operation.release();winrt::throw_hresult(status);}winrt::check_hresult(status);
        auto result=document.Parse();auto epoch=CanonicalNativeCheckpointId(result.at("RuntimeId").get<std::string>());
        if(result.value("SystemType",std::string())!="VirtualMachine"||
            (result.contains("Id")&&result.at("Id")!=Enrollment.Binding().TargetKernelId)||
            (!RuntimeId.empty()&&epoch!=RuntimeId)||epoch==Enrollment.Binding().SourceRuntimeId)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(RuntimeId.empty())RuntimeId=epoch;return result;
    }
    Json AdmittedDocument()
    {
        auto path=Enrollment.ConfigurationPath();Pins=CheckpointArtifacts::PinAncestors(path);
        auto protectedConfig=RuntimeStorage::RequireProtectedStorage(path);Pins.push_back(std::move(protectedConfig));
        auto c=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(path,16*1024*1024));
        auto const& b=Enrollment.Binding();
        if(c.HcsIdentity.NamespaceId!=b.TargetNamespaceId||c.HcsIdentity.KernelId!=b.TargetKernelId||
            !c.AdditionalHcsSettings.empty()||!c.SaveStateFile.empty()||c.GuestStateFile.empty()||c.RuntimeStateFile.empty()||!c.Plan9Shares.empty()||!c.VirtualSmbShares.empty()||
            !c.NetworkAdapters.empty()||c.MirroredNetworking||c.Gpu.AssignmentMode!=GpuAssignmentMode::Disabled||
            c.ComPorts.UefiConsole!=UefiConsoleMode::Disabled||!c.ComPorts.ComPort1.empty()||!c.ComPorts.ComPort2.empty()||c.GuestFilesystemAccess.Enabled)
            throw winrt::hresult_access_denied(L"Destination configuration requires independently admitted local devices and storage.");
        // Restrict the initial implementation to storage-backed VMs without
        // external network/share/GPU/console dependencies. No automatic device creation.
        std::set<std::wstring> admitted;
        for(auto const& d:Enrollment.DiskBindings())
        {
            auto p=CheckpointArtifacts::Canonical(d.at("Path").get<std::string>());auto directories=CheckpointArtifacts::PinAncestors(p);
            for(auto& pin:directories)Pins.push_back(std::move(pin));
            winrt::handle file(::CreateFileW(p.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            CheckpointArtifacts::PrivateAcl(file.get());
            if(CheckpointArtifacts::Inspect(file.get()).Identity!=d.at("BackingIdentity").get<std::string>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            admitted.emplace(p);Pins.push_back(std::move(file));
        }
        auto refs=CheckpointConfigurationReferences(c,path.parent_path().wstring());
        if(refs.size()!=admitted.size())throw winrt::hresult_access_denied();
        std::set<std::wstring> used;
        for(auto const& ref:refs)
        {
            auto p=CheckpointArtifacts::Canonical(winrt::to_string(ref.Path));
            if(!admitted.count(p)||!used.emplace(p).second)throw winrt::hresult_access_denied();
            GrantPaths.push_back(p);
        }
        for(auto& disk:c.ScsiDevices)
        {
            if(disk.Type!=ScsiDeviceType::VirtualDisk)throw winrt::hresult_access_denied();
            disk.Path=winrt::to_string(ResolveCheckpointArtifactPath(disk.Path,path.parent_path().wstring()));
        }
        if(!c.GuestStateFile.empty())c.GuestStateFile=winrt::to_string(ResolveCheckpointArtifactPath(c.GuestStateFile,path.parent_path().wstring()));
        if(!c.RuntimeStateFile.empty())c.RuntimeStateFile=winrt::to_string(ResolveCheckpointArtifactPath(c.RuntimeStateFile,path.parent_path().wstring()));
        CheckpointArtifactRegistry registry;
        ReferenceLease=registry.AcquireReferences(path.wstring(),refs,"Runtime",b.TargetKernelId,{},b.TargetNamespaceId);
        auto doc=Json::parse(MakeHcsConfiguration(c));
        doc["VirtualMachine"]["MigrationOptions"]={{"Origin","Destination"},{"MemoryTransport","TCP"}};
        HcsLayers::VmStorageScope vmStorage;
        vmStorage.Document(doc,path.parent_path().wstring());
        for(auto& pin:vmStorage.TakePins())Pins.push_back(std::move(pin));
        return doc;
    }
    void Poll()
    {
        if(!Pending)return;HcsWorkflows::Document document;auto status=Pending->Result(document);if(Unfinished(status))return;
        if(FAILED(status)){Phase="Uncertain";Persist();Pending.reset();winrt::throw_hresult(status);}
        try
        {
            if(Next=="Fenced")
            {
                // A terminated compute system need not answer properties.
                // Require exit from the exact retained destination handle.
                HcsWorkflows::Document exitDocument;winrt::check_hresult(NativeApi::Instance().WaitForExit(System,0,exitDocument.put()));
            }
            else
            {
                auto properties=Query();
                if(Next=="Running"&&properties.value("State",std::string())!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            }
            if(Next=="Created"&&!ReferenceLease.empty())
            {CheckpointArtifactRegistry registry;registry.ActivateRuntimeReferences(ReferenceLease,RuntimeId);}
            if(Next=="Transferred")TransferAcknowledged=true;
            Phase=Next;Next.clear();Persist();Pending.reset();Submitted=false;
        }
        catch(...){Phase="Uncertain";Persist();Pending.reset();throw;}
    }
public:
    explicit TargetAgent(PeerEnrollment enrollment,HANDLE socket,std::shared_ptr<void> socketLifetime):
        Enrollment(std::move(enrollment)),SocketLifetime(std::move(socketLifetime)),Socket(socket)
    {
        if(Enrollment.Role()!="Destination")throw winrt::hresult_access_denied();
        if(!Socket||Socket==INVALID_HANDLE_VALUE||!SocketLifetime)throw winrt::hresult_invalid_argument();
        HcsLayers::Store store;auto path=JournalPath(store);
        if(::GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),L"Destination journal exists; process loss requires explicit fenced reconciliation, never name-based replay.");
        auto error=::GetLastError();if(error!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    ~TargetAgent()
    {
        // A disconnected destination is never implicitly resumed or destroyed.
        // Preserve admitted references and all resources on ambiguous owner loss.
        struct Retained{HCS_SYSTEM System;std::unique_ptr<HcsWorkflows::Operation> Operation;std::shared_ptr<void> Socket;std::vector<winrt::handle> Pins;};
        if(System||Pending)(void)new Retained{System,std::move(Pending),std::move(SocketLifetime),std::move(Pins)};
    }
    PeerBinding const& Binding()const noexcept{return Enrollment.Binding();}
    Json Execute(std::string const& action)
    {
        std::lock_guard lock(Gate);Poll();
        if(action=="Inspect")
        {
            bool running=false;if(Phase=="Running")running=Query().value("State",std::string())=="Running";
            return {{"Binding",Binding().Describe()},{"TargetRuntimeId",RuntimeId},{"Phase",Phase},{"Pending",Pending!=nullptr},
                {"DestinationStarted",StartAcknowledged&&Phase!="Fenced"&&Phase!="Uncertain"},
                {"TransferCompleted",TransferAcknowledged&&Phase!="Fenced"&&Phase!="Uncertain"},
                {"DestinationRunning",running},{"DestinationFenced",Phase=="Fenced"},
                {"TransferAuthorized",TransferAuthorized},{"SourceStopProven",SourceStopProven},
                {"StorageConsistencyVerified",false}};
        }
        // Keep observation and explicit fencing available for already-started
        // sessions. Every forward entry, including the authenticated source-stop
        // receipt and the worker's final resume, independently fails closed.
        if(action=="Create"||action=="Start"||action=="AuthorizeTransfer"||action=="Transfer"||
            action=="Commit"||action=="Finalize"||action=="Resume")RequireStorageConsistency();
        if(action=="AuthorizeTransfer")
        {
            if(!StartAcknowledged||Phase=="Fenced"||Phase=="Uncertain")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            TransferAuthorized=true;Persist();return {{"Binding",Binding().Describe()},{"Accepted",true}};
        }
        if(action=="Commit")
        {
            // This authenticated service-only receipt can only be emitted by
            // the retained source owner after native stop completion AND a
            // fresh exact-handle exit check. No management boolean maps here.
            if(!TransferAcknowledged||Phase=="Fenced"||Phase=="Uncertain")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            SourceStopProven=true;Persist();return {{"Binding",Binding().Describe()},{"Accepted",true},{"Completed",Phase=="Running"}};
        }
        if(Pending)throw winrt::hresult_error(E_PENDING);
        Json options;Json configuration;HRESULT status=E_INVALIDARG;
        if(action=="Create"&&Phase=="Admitted"){configuration=AdmittedDocument();Next="Created";}
        else if(action=="Start"&&Phase=="Created"){options={{"DestinationMigrationOptions",{{"NetworkSettings",{{"SessionId",Binding().NativeSessionId}}}}}};Next="Started";}
        else if(action=="Transfer"&&Phase=="Started"&&TransferAuthorized){options={{"Origin","Destination"}};Next="Transferred";}
        else if(action=="Finalize"&&Phase=="Transferred"&&SourceStopProven){options={{"Origin","Destination"},{"FinalizedOperation","Resume"}};Next="Finalized";}
        else if(action=="Resume"&&Phase=="Finalized"&&SourceStopProven){options=Json::object();Next="Running";}
        else if(action=="Fence"&&System){options=Json::object();Next="Fenced";}
        else throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        Phase="Intent";Persist();Pending=std::make_unique<HcsWorkflows::Operation>();
        try
        {
            // Exact VM identity grants follow durable destination intent. No
            // broad VM-group access, ACL reset, or arbitrary caller path is used.
            if(action=="Create")for(auto const& path:GrantPaths)
                winrt::check_hresult(::HcsGrantVmAccess(winrt::to_hstring(Binding().TargetKernelId).c_str(),path.c_str()));
            if(action=="Start")Pending->KeepResource(HcsResourceTypeSocket,L"hcs:/VirtualMachine/LiveMigrationSocket",Socket,SocketLifetime);
            Phase="Pending";Persist();
            if(action=="Create")status=HcsNamespaceApi::Instance().Create(Binding().TargetNamespaceId,Binding().TargetKernelId,
                winrt::to_hstring(configuration.dump()).c_str(),Pending->get(),&System);
            else if(action=="Start")status=::HcsStartComputeSystem(System,Pending->get(),winrt::to_hstring(options.dump()).c_str());
            else if(action=="Transfer")status=NativeApi::Instance().Submit(Action::Transfer,System,Pending->get(),winrt::to_hstring(options.dump()).c_str());
            else if(action=="Finalize")status=NativeApi::Instance().Submit(Action::Finalize,System,Pending->get(),winrt::to_hstring(options.dump()).c_str());
            else if(action=="Resume")status=NativeApi::Instance().Submit(Action::ResumeRecovered,System,Pending->get(),L"{}");
            else if(action=="Fence")status=::HcsTerminateComputeSystem(System,Pending->get(),L"{}");
            winrt::check_hresult(status);Pending->MarkSubmitted();Submitted=true;
            if(action=="Start"){StartAcknowledged=true;Persist();}
            return {{"Accepted",true},{"Completed",false},{"Binding",Binding().Describe()}};
        }
        catch(...){Phase="Uncertain";Persist();throw;}
    }
};
}
