// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationStorageReceiptStore.h"
#include "HcsMigrationStorageMirror.h"
#include "HcsMigrationPeerEnrollment.h"

namespace NanaBox::HcsMigration::StorageGroup
{
// Internal, still-blocked forward-migration prerequisite. Neither public
// requests nor an authenticated peer can instantiate this from JSON. The
// calling broker holds the exact source owner and supplies a fresh verifier.
class LocalReplication
{
    Plan Expected;
    Destination Target;
    std::function<Plan()> VerifySource;
    std::unique_ptr<Journal> Receipt;
    std::map<Plan::Slot,std::unique_ptr<StorageMirror::Session>> Mirrors;
    std::mutex Gate;

    void Verify()
    {
        if(!VerifySource||VerifySource().Describe()!=Expected.Describe())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    static void VerifyEnrollment(Plan const& plan,PeerEnrollment const& enrollment)
    {
        auto const& binding=enrollment.Binding();
        if(enrollment.Role()!="Source"||binding.SourceRuntimeId!=plan.Source.Runtime||
            binding.SourceNamespaceId!=plan.Source.Namespace||binding.SourceKernelId!=plan.Source.Kernel||
            ::_wcsicmp(enrollment.ConfigurationPath().c_str(),winrt::to_hstring(plan.Configuration.Path).c_str()))
            throw winrt::hresult_access_denied();
        std::map<std::string,std::wstring> expected;
        auto add=[&](File const& f)
        {
            auto path=CheckpointArtifacts::Canonical(f.Path);
            auto [entry,inserted]=expected.emplace(f.Identity,path);
            if(!inserted&&::_wcsicmp(entry->second.c_str(),path.c_str()))throw winrt::hresult_access_denied();
        };
        add(plan.Vmgs);add(plan.RuntimeState);
        for(auto const& [slot,disk]:plan.Disks)
        {
            (void)slot;for(auto const& file:disk.Chain)add(file);
        }
        if(expected.size()!=enrollment.DiskBindings().size())throw winrt::hresult_access_denied();
        for(auto const& disk:enrollment.DiskBindings())
        {
            auto path=CheckpointArtifacts::Canonical(disk.at("Path").get<std::string>());
            auto e=expected.find(disk.at("BackingIdentity").get<std::string>());
            if(e==expected.end()||::_wcsicmp(path.c_str(),e->second.c_str()))throw winrt::hresult_access_denied();
            expected.erase(e);
        }
        if(!expected.empty())throw winrt::hresult_access_denied();
    }
    Json Member(Plan::Slot const& slot)const
    {
        for(auto const& entry:Receipt->Snapshot().at("Members"))
            if(entry.at("ControllerId")==slot.first&&entry.at("Lun")==slot.second)return entry;
        throw winrt::hresult_invalid_argument();
    }
public:
    static std::unique_ptr<LocalReplication> Windows(Plan plan,PeerEnrollment const& enrolled,
        Journal::Operations const& operations,std::wstring const& root,std::function<Plan()> verifier)
    {
        LocalReceiptStore store(enrolled.Binding().SessionId);
        return std::make_unique<LocalReplication>(std::move(plan),enrolled,operations,root,std::move(verifier),
            [store](Json const& previous,Json const& next){store.Publish(previous,next);});
    }
    LocalReplication(Plan plan,PeerEnrollment const& enrolled,Journal::Operations const& operations,std::wstring const& root,
        std::function<Plan()> verifier,Journal::Publisher publisher,
        std::shared_ptr<StorageMirror::Backend> backend=std::make_shared<StorageMirror::WindowsBackend>()):
        Expected(std::move(plan)),VerifySource(std::move(verifier))
    {
        if(!backend)throw winrt::hresult_invalid_argument();
        Verify();VerifyEnrollment(Expected,enrolled);
        auto const& binding=enrolled.Binding();
        Target={binding.SessionId,binding.TargetId,binding.TargetNamespaceId,binding.TargetKernelId,binding.NativeSessionId};
        auto canonicalRoot=CheckpointArtifacts::Canonical(winrt::to_string(root));
        for(auto const& [slot,disk]:Expected.Disks)
        {
            (void)slot;
            // The standing single-disk primitive is not admitted for a
            // differencing chain here: inventory is not a chain transfer.
            if(disk.Chain.size()!=1)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        }
        Receipt=std::make_unique<Journal>(Expected,Target,operations,winrt::to_string(canonicalRoot),std::move(publisher));
        for(auto const& [slot,disk]:Expected.Disks)
        {
            auto owner=StorageMirror::Binding{Target.Session,Expected.Source.Runtime,operations.at(slot),
                disk.Chain.front().Identity,winrt::to_hstring(disk.Chain.front().Path).c_str(),canonicalRoot};
            Mirrors.emplace(slot,std::make_unique<StorageMirror::Session>(std::move(owner),backend,
                [this](StorageMirror::Binding const&){Verify();},
                [this,slot](Json const& receipt)
                {
                    try{Receipt->Record(slot,receipt);}
                    catch(...){Receipt->PreserveUncertain();throw;}
                }));
        }
    }
    Json Execute(StorageMirror::Action action,Plan::Slot const& slot,std::uint64_t expectedGroupRevision)
    {
        std::lock_guard lock(Gate);Verify();
        if(action!=StorageMirror::Action::Admit&&action!=StorageMirror::Action::Start&&action!=StorageMirror::Action::Cancel)
            throw winrt::hresult_access_denied(L"Local replica preparation cannot switch the source backing or authorize a handoff.");
        if(Receipt->IsUncertain()||Receipt->Snapshot().at("Revision")!=expectedGroupRevision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        if(action==StorageMirror::Action::Start)
            for(auto const& entry:Receipt->Snapshot().at("Members"))
            {
                auto phase=Phase(entry.at("Mirror"));
                if(phase!="Admitted"&&phase!="Mirroring"&&phase!="Synchronized")
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"Admit every expected mirror before starting local preparation.");
            }
        auto member=Member(slot);auto const& previous=member.at("Mirror");StorageMirror::Request request;
        request.Operation=action;request.SessionId=Target.Session;request.SourceRuntimeId=Expected.Source.Runtime;
        request.OperationId=member.at("OperationId").get<std::string>();request.ExpectedPhase=Phase(previous);
        request.ExpectedRevision=previous.is_null()?0:Unsigned(previous.at("Revision"));request.Confirmed=true;
        (void)Mirrors.at(slot)->Execute(request);return Receipt->Snapshot();
    }
    Json Observe()
    {
        std::lock_guard lock(Gate);Verify();Json result=Json::array();
        // Live observations may advance the durable per-member journal but
        // never submit a mirror, switch, cancel or grant a writer.
        for(auto& [slot,mirror]:Mirrors)
            result.push_back({{"ControllerId",slot.first},{"Lun",slot.second},{"Observation",mirror->Inspect()}});
        return {{"Receipt",Receipt->Snapshot()},{"JournalUncertain",Receipt->IsUncertain()},
            {"LiveObservation",std::move(result)},{"StorageConsistencyVerified",false},{"ForwardMigrationEligible",false}};
    }
};
}
