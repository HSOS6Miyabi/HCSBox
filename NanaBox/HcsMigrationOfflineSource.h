// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationStoragePlan.h"
#include <string_view>

namespace NanaBox::HcsMigration::OfflineSource
{
    using StorageGroup::File;
    using StorageGroup::Json;
    using StorageGroup::Plan;
    using StorageGroup::Require;

    // Every source leaf, parent and configured VM state file must be in the
    // independently protected enrolled local inventory. The configuration
    // path is bound separately by the protected source peer enrollment.
    inline void RequireExactEnrolledFiles(Plan const& plan,Json const& enrolled)
    {
        (void)plan.Describe();
        Require(enrolled.is_array()&&!enrolled.empty()&&enrolled.size()<=64);
        std::map<std::string,std::string> files, identities;
        std::map<std::string,std::uint64_t> creation;
        auto enter=[&](File const& file) {
            auto path=files.emplace(file.Path,file.Identity);
            auto id=identities.emplace(file.Identity,file.Path);
            auto stamp=creation.emplace(file.Identity,file.Created);
            Require(path.first->second==file.Identity&&id.first->second==file.Path&&stamp.first->second==file.Created);
        };
        enter(plan.Configuration);enter(plan.Vmgs);enter(plan.RuntimeState);
        for(auto const& [slot,disk]:plan.Disks)
        {
            (void)slot;
            for(auto const& file:disk.Chain)enter(file);
        }
        // The configuration is bound by the protected enrollment's separate path.
        // Keep it in the bijection above so no data/state role can alias that path.
        files.erase(plan.Configuration.Path);
        Require(files.size()==enrolled.size());
        for(auto const& item:enrolled)
        {
            Require(item.is_object()&&item.size()==2&&item.contains("Path")&&item.contains("BackingIdentity"));
            auto const& path=item.at("Path").get_ref<std::string const&>();
            auto const& id=item.at("BackingIdentity").get_ref<std::string const&>();
            auto found=files.find(path);
            Require(found!=files.end()&&found->second==id);
            files.erase(found);
        }
        Require(files.empty());
    }
    struct StageScope
    {
        std::string Session, TargetNamespace, TargetKernel;
    };

    // This is the actual native key after normalizing an ordinary legacy VM.
    // It is not a GUID alias, and its spelling must match the staged role.
    inline constexpr std::string_view DefaultStageSymbolicController = "NanaBox Scsi Controller";
    // A read-only, path-free expectation of the shape seen during this probe.
    // BackingGroup identifies equal backing objects only within this report.
    // The source runtime ID belongs to the enrollment, not a running VM.
    inline Json StageExpectation(Plan const& plan, StageScope const& scope)
    {
        (void)plan.Describe();
        using StorageGroup::Guid;
        Require(Guid(scope.Session)&&Guid(scope.TargetNamespace)&&Guid(scope.TargetKernel)&&
            scope.TargetKernel!=plan.Source.Kernel);
        std::map<std::string,std::size_t> groups;
        auto group=[&](File const& f) {return groups.emplace(f.Identity,groups.size()).first->second;};
        Json members=Json::array({
            Json{{"Role","Configuration"},{"BackingGroup",group(plan.Configuration)}},
            Json{{"Role","Vmgs"},{"BackingGroup",group(plan.Vmgs)}},
            Json{{"Role","RuntimeState"},{"BackingGroup",group(plan.RuntimeState)}}});
        bool hasSymbolic=false;
        for(auto const& [slot,disk]:plan.Disks)
        {
            auto const symbolic=slot.first==DefaultStageSymbolicController;
            Require(symbolic||Guid(slot.first));
            hasSymbolic=hasSymbolic||symbolic;
            for(std::size_t depth=0;depth<disk.Chain.size();++depth)
            {
                Json member={{"Role","Scsi"},{"ControllerId",slot.first},{"Lun",slot.second},
                    {"Depth",depth},{"BackingGroup",group(disk.Chain.at(depth))}};
                if(symbolic)member["ControllerKind"]="HcsSymbolic";
                members.push_back(std::move(member));
            }
        }
        return {{"Version",hasSymbolic?2:1},{"SessionId",scope.Session},{"SourceRuntimeId",plan.Source.Runtime},
            {"SourceRuntimeScope","EnrolledHistorical"},{"TargetNamespaceId",scope.TargetNamespace},
            {"TargetKernelId",scope.TargetKernel},{"ConfigurationSha256",plan.ConfigurationDigest},
            {"Members",std::move(members)}};
    }
    inline Json Observation(Plan const& plan, StageScope const& scope)
    {
        auto report=plan.Diagnostic();
        report["Status"]="ObservedStoppedSourceAndExactEnrolledFiles";
        report["ScopedHcsAbsenceObserved"]=true;
        report["WriteSharingDeniedDuringInspection"]=true;
        report["ExactLocalEnrollmentObserved"]=true;
        report["DurableWriterFence"]=false;
        report["PeerContacted"]=false;
        report["PeerAuthenticated"]=false;
        report["OfflineStageExpectation"]=StageExpectation(plan,scope);
        report["CopyAuthorized"]=false;
        report["DestinationStartAuthorized"]=false;
        return report;
    }
}
