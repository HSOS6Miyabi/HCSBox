// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>

namespace NanaBox
{
    // A guest filesystem freeze is not a snapshot of HCS's persistent guest
    // or runtime state. The public SaveOptions expose ToFile and AsTemplate;
    // neither documents an independent, live persistent-state export.
    // https://learn.microsoft.com/virtualization/api/hcs/schemareference
    inline constexpr char NativeOnlineProductionStateLimitation[] =
        "Online production capture cannot consistently capture persistent guest/firmware or runtime state on this backend. Shut down the VM before creating a production checkpoint, or select Standard (or allow fallback to Standard).";

    template<typename Configuration>
    bool SupportsNativeOnlineProductionStateCapture(Configuration const& configuration)
    {
        return configuration.GuestStateFile.empty()&&configuration.RuntimeStateFile.empty();
    }

    template<typename Configuration>
    void RequireNativeOnlineProductionStateCapture(Configuration const& configuration)
    {
        if(!SupportsNativeOnlineProductionStateCapture(configuration))
            throw std::invalid_argument(NativeOnlineProductionStateLimitation);
    }

    template<typename Configuration>
    nlohmann::json NativeCheckpointStateCaptureWitness(Configuration const& configuration)
    {
        return {{"Version",1},
            {"GuestState",configuration.GuestStateFile.empty()?"Transient":"Captured"},
            {"RuntimeState",configuration.RuntimeStateFile.empty()?"Transient":"Captured"},
            {"MemoryState",configuration.SaveStateFile.empty()?"Absent":"Captured"}};
    }

    template<typename Configuration>
    void RequireNativeCheckpointStateCaptureWitness(nlohmann::json const& witness,Configuration const& frozen)
    {
        if(!witness.is_object()||!witness.contains("Version")||!witness.at("Version").is_number_integer()||
            witness!=NativeCheckpointStateCaptureWitness(frozen))
            throw std::invalid_argument("The checkpoint persistent-state capture witness does not match its saved configuration.");
    }

    // An older online checkpoint may have discarded its state paths. Its
    // original configuration is available only while the journal is retained.
    // Do not publish that transaction after learning its state was omitted.
    template<typename Configuration>
    void RequireNativeOnlineCheckpointRetainedState(Configuration const& original,Configuration const& frozen)
    {
        if((!original.GuestStateFile.empty()&&frozen.GuestStateFile.empty())||
            (!original.RuntimeStateFile.empty()&&frozen.RuntimeStateFile.empty()))
            throw std::invalid_argument("The online checkpoint omitted persistent guest/firmware or runtime state. Its files and pending journal must be retained; a complete checkpoint cannot be published.");
    }

    template<typename Configuration>
    void RequireNativeLegacyCheckpointStateRestore(Configuration const& frozen,Configuration const& current)
    {
        if((frozen.GuestStateFile.empty()&&!current.GuestStateFile.empty())||
            (frozen.RuntimeStateFile.empty()&&!current.RuntimeStateFile.empty()))
            throw std::invalid_argument("This older checkpoint has no persistent-state capture witness and omits state currently used by this VM. A complete firmware/runtime restore cannot be proven. Its checkpoint and files were retained; automatic restore was refused.");
    }
}
