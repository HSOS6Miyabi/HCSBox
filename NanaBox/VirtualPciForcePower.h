// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPciLiveWire.h"
namespace NanaBox::VirtualPciLive
{
    // Product caller supplies the owned runtime's Terminate action. The helper
    // retires nothing on submission acceptance and never cancels/replays PCI.
    template<typename Force>
    Json RequestEpochForcePowerOff(Json const& request,std::string const& runtime,std::string const& vm,
        std::uint64_t epoch,Json const& ownerInstance,bool ownsRuntime,bool running,bool terminationAcceptedForEpoch,bool pciFrozen,Force force)
    {
        Validate(request);
        if(request.at("Action")!="ForcePowerOff"||!ownsRuntime||!pciFrozen||
            CanonicalNativeCheckpointId(request.at("RuntimeId").get<std::string>())!=CanonicalNativeCheckpointId(runtime)||
            request.at("VmIdentity")!=vm||Unsigned(request.at("Epoch"))!=epoch||request.at("OwnerInstance")!=ownerInstance)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The confirmed PCI recovery epoch changed. Refresh and confirm it again.");
        // Graceful shutdown / save pending is deliberately NOT acceptance proof.
        if(running&&!terminationAcceptedForEpoch)force();
        return {{"Version",1},{"Success",true},{"RuntimeId",runtime},{"VmIdentity",vm},{"Epoch",epoch},
            {"OwnerInstance",ownerInstance},
            {"TerminationRequested",running},{"TerminationAlreadyAccepted",running&&terminationAcceptedForEpoch},
            {"EpochExitProven",!running},{"RetireFence",!running},{"PciSubmissionCancelled",false},
            {"GuestReadiness","NotVerified"},{"Recovery",running?"Await this exact epoch's exit notification before retiring its PCI fence":"This exact epoch already exited; retain its journal and any unresolved native handle"}};
    }
}
