// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationStoragePlan.h"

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
        auto enter=[&](File const& file) {
            auto path=files.emplace(file.Path,file.Identity);
            auto id=identities.emplace(file.Identity,file.Path);
            Require(path.first->second==file.Identity&&id.first->second==file.Path);
        };
        enter(plan.Vmgs);enter(plan.RuntimeState);
        for(auto const& [slot,disk]:plan.Disks)
        {
            (void)slot;
            for(auto const& file:disk.Chain)enter(file);
        }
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
    inline Json Observation(Plan const& plan)
    {
        auto report=plan.Diagnostic();
        report["Status"]="ObservedStoppedSourceAndExactEnrolledFiles";
        report["ScopedHcsAbsenceObserved"]=true;
        report["WriteSharingDeniedDuringInspection"]=true;
        report["ExactLocalEnrollmentObserved"]=true;
        report["DurableWriterFence"]=false;
        report["PeerContacted"]=false;
        report["PeerAuthenticated"]=false;
        report["CopyAuthorized"]=false;
        report["DestinationStartAuthorized"]=false;
        return report;
    }
}
