// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointCatalog.h"
#include "CheckpointPolicy.h"
#include "NanaBox.Configuration.Specification.h"
#include <string>
#include <optional>
#include <functional>

namespace NanaBox
{
    // Offline is not a claim that a live guest was quiesced. A runtime owner
    // must provide the corresponding evidence before requesting either live
    // capture consistency level; a missing guest capability is never success.
    enum class NativeCheckpointConsistency { Offline, SavedExecutionState, GuestQuiesced };
    struct NativeCheckpointResult
    {
        std::string Id;
        nlohmann::json Catalog;
        VirtualMachineConfiguration Configuration;
    };
    // Stopped transactions reacquire VM ownership and reject any live HCS
    // instance. Online production capture runs only through the current live
    // runtime owner, which retains ownership and supplies quiesce/pivot proof.
    class NativeCheckpointCoordinator
    {
        std::wstring ConfigurationPath;
        CheckpointCatalogStore Store;
    public:
        explicit NativeCheckpointCoordinator(std::wstring const& ConfigurationFile);
        nlohmann::json List() const;
        NativeCheckpointResult CaptureStopped(std::string const& Name,
            CheckpointPolicy const& Policy,NativeCheckpointConsistency Consistency,
            std::optional<std::uint64_t> ExpectedRevision = {},
            std::optional<std::string> ExpectedConfigurationContent = {},
            std::string const& ContinuationOperationId = {},std::function<void()> const& CheckDeadline = {});
        // Called only by the live runtime owner, which retains its VM mutex.
        // BeginCut freezes the guest without pausing CPUs; Pivot runs HCS Update
        // synchronously and ConfirmCut validates the original freeze deadline.
        NativeCheckpointResult CaptureRunningProduction(std::string const& Name,
            CheckpointPolicy const& Policy, std::string const& ExpectedConfigurationContent,
            std::string const& RuntimeEpoch, std::uint64_t RuntimeGeneration,
            std::function<void()> const& BeginCut,
            std::function<void(ScsiDeviceConfiguration const&)> const& Pivot,
            std::function<void()> const& ConfirmCut,
            std::function<void()> const& FinishCut,
            std::optional<std::uint64_t> ExpectedRevision = {});
        NativeCheckpointResult RestoreStopped(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        NativeCheckpointResult RecoverStopped(std::optional<std::uint64_t> ExpectedRevision = {},
            std::optional<std::string> ExpectedCaptureConfigurationContent = {});
        // Copies active contents into new standalone disks, retaining the
        // original parent and external children. Legacy in-place merge recovery
        // stays refused. Old files are retained for dependency-aware cleanup.
        NativeCheckpointResult RemoveCurrentLeafStopped(std::string const& Id,
            std::optional<std::uint64_t> ExpectedRevision = {});
    };
}
