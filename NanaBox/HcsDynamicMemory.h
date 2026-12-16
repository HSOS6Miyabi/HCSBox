// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "ConfigurationManager.h"
#include "GuestMemoryTelemetryClient.h"
#include "DynamicMemoryPolicy.h"
#include "DynamicMemoryObservation.h"
#include "HcsNamespaceApi.h"
#include "WcowParentMutationGuard.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace NanaBox
{
    class HcsDynamicMemory
    {
        using Clock = std::chrono::steady_clock;
        using Json = nlohmann::json;
        static constexpr std::uint64_t MiB = 1024ull * 1024;

        DynamicMemoryConfiguration Policy;
        std::uint64_t const StartupMiB;
        GuestType const GuestKind;
        winrt::guid const RuntimeId;
        std::string const NamespaceId;
        std::string const KernelName;
        HcsSystem System;
        HcsOperation Resize;
        std::unique_ptr<WcowParentPublication::NativeMutationGate> NativeMutation;
        Json BasicIdentity;
        std::uint64_t UnitsPerMiB = 0;
        std::uint64_t CoverageMiB = 0;
        std::uint64_t LastSettledAssignmentMiB = 0;
        bool HotAddCoverageVerified = false;
        bool ReclaimConfirmed = false;
        bool ReclaimCoverageInvalidated = false;
        std::uint64_t UnreclaimedGuestTotalBytes = 0;
        DynamicMemoryDemandHistory DemandHistory;
        unsigned Failures = 0;
        std::uint64_t PendingTarget = 0;
        Clock::time_point PendingDeadline;
        Clock::time_point RetryAfter;
        bool Halted = false;

        mutable std::mutex Gate;
        std::condition_variable Wake;
        bool Suspended = true;
        std::uint64_t Revision = 0;
        std::uint64_t SpaceBudgetMiB;
        DynamicMemoryObservation AssignmentObservation;
        Json State = {{"Enabled", true}, {"State", "Starting"}};
        std::atomic<bool> Stopping{false};
        std::thread Worker;

        static bool Pending(HRESULT Result) noexcept
        {
            return Result == HCS_E_OPERATION_PENDING || Result == HCS_E_OPERATION_NOT_STARTED ||
                Result == HCS_E_OPERATION_TIMEOUT || Result == E_HANDLE ||
                Result == E_INVALIDARG || Result == HCS_E_OPERATION_RESULT_ALLOCATION_FAILED;
        }

        Json Query(wchar_t const* PropertyQuery)
        {
            HcsOperation Operation(::HcsCreateOperation(nullptr, nullptr));
            winrt::check_pointer(Operation.get());
            winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(), Operation.get(), PropertyQuery));
            HcsWorkflows::Document Result;
            winrt::check_hresult(::HcsWaitForOperationResult(Operation.get(), 1500, Result.put()));
            if (!Result.Value) throw winrt::hresult_error(E_UNEXPECTED, L"HCS returned no memory property result.");
            return Result.Parse();
        }

        void Open()
        {
            HcsSystem Candidate;
            winrt::check_hresult(HcsNamespaceApi::Instance().Open(NamespaceId, KernelName, Candidate.put()));
            System = std::move(Candidate);
            try
            {
                // Compute-system basic properties use the default query, not the service-only Basic selector.
                auto Basic = Query(nullptr);
                if (winrt::guid(Basic.at("RuntimeId").get<std::string>()) != RuntimeId)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The HCS memory handle does not match the owned runtime.");
                BasicIdentity = std::move(Basic);
            }
            catch (...)
            {
                System.close();
                throw;
            }
        }

        std::optional<std::uint64_t> ReadAssignment()
        {
            if (!System) Open();
            auto Properties = Query(L"{\"PropertyTypes\":[\"Memory\"]}");
            auto const& MemorySnapshot = Properties.at("Memory");
            auto const& Memory = MemorySnapshot.at("VirtualMachineMemory");
            if (Memory.value("DmOperationInProgress", false)) return {};
            auto const& Assignment = Memory.at("AssignedMemory");
            if (!Assignment.is_number_unsigned()) return {};
            auto Raw = Assignment.get<std::uint64_t>();

            // Prefer exact startup calibration and corroborate the observed page
            // representation only when startup does not explain the assignment.
            if (!UnitsPerMiB)
                UnitsPerMiB = CalibrateDynamicMemoryUnits(Raw, StartupMiB).value_or(0);
            if (!UnitsPerMiB && SnapshotCorroboratesPages(MemorySnapshot, Raw))
                UnitsPerMiB = DynamicMemoryPagesPerMiB;
            if (!UnitsPerMiB || !Raw || Raw % UnitsPerMiB) return {};
            auto Assigned = Raw / UnitsPerMiB;
            if (Assigned < DynamicMemoryConfiguration::MinimumSupportedMiB ||
                Assigned > DynamicMemoryConfiguration::MaximumSupportedMiB) return {};
            return Assigned;
        }

        static bool SnapshotCorroboratesPages(Json const& Memory, std::uint64_t Raw)
        {
            auto Count = Memory.find("VirtualNodeCount");
            auto Nodes = Memory.find("VirtualNodes");
            if (Count == Memory.end() || !Count->is_number_unsigned() ||
                Nodes == Memory.end() || !Nodes->is_array() || Nodes->empty() || Nodes->size() > 256)
                return false;
            std::vector<DynamicMemoryNodePages> NodePages;
            NodePages.reserve(Nodes->size());
            for (auto const& Node : *Nodes)
            {
                auto Index = Node.find("VirtualNodeIndex");
                auto Pages = Node.find("MemoryUsageInPages");
                if (Index == Node.end() || !Index->is_number_unsigned() ||
                    Pages == Node.end() || !Pages->is_number_unsigned())
                    return false;
                NodePages.push_back({Index->get<std::uint64_t>(), Pages->get<std::uint64_t>()});
            }
            return CorroborateDynamicMemoryPageAssignment(Raw, Count->get<std::uint64_t>(), NodePages);
        }

        void Reconcile()
        {
            if (Resize)
            {
                auto Result = ::HcsGetOperationResult(Resize.get(), nullptr);
                if (Pending(Result))
                {
                    if (Clock::now() >= PendingDeadline)
                    {
                        Halted = true;
                        State["State"] = "ResizeUnconfirmed";
                        State["LastError"] = "HCS has not returned a terminal resize result.";
                    }
                    return;
                }
                Resize.close();
                NativeMutation.reset();
                if (FAILED(Result))
                {
                    PendingTarget = 0;
                    HotAddCoverageVerified = false;
                    ReclaimConfirmed = false;
                    ReclaimCoverageInvalidated = true;
                    ClearAssignmentSample();
                    winrt::check_hresult(Result);
                }
            }
            // Readback is done by the next worker sample, outside the owner gate.
        }

        void Submit(std::uint64_t Desired, std::uint64_t SampleRevision)
        {
            auto Change = winrt::to_hstring(Json{{"ResourcePath", "VirtualMachine/ComputeTopology/Memory/SizeInMB"},
                {"RequestType", "Update"}, {"Settings", Desired}}.dump());
            HcsOperation Operation(::HcsCreateOperation(nullptr, nullptr));
            winrt::check_pointer(Operation.get());
            auto Mutation = std::make_unique<WcowParentPublication::NativeMutationGate>(BasicIdentity.at("RuntimeId").get<std::string>());
            WcowParentPublication::RejectPublished(BasicIdentity);
            std::lock_guard Lock(Gate);
            if (Stopping || Suspended || Revision != SampleRevision) return;
            winrt::check_hresult(::HcsModifyComputeSystem(System.get(), Operation.get(), Change.c_str(), nullptr));
            Resize = std::move(Operation);
            NativeMutation = std::move(Mutation);
            PendingTarget = Desired;
            PendingDeadline = Clock::now() + std::chrono::seconds(60);
            State["TargetMiB"] = Desired;
            State["State"] = "ResizePending";
        }

        void ClearGuestSample()
        {
            State.erase("GuestTotalBytes");
            State.erase("GuestAvailableBytes");
            State.erase("EffectiveGuestTotalBytes");
            DemandHistory.LowDemandSamples = 0;
        }

        void ClearAssignmentSample()
        {
            ClearGuestSample();
            State.erase("AssignedMiB");
            AssignmentObservation.Clear();
        }

        void RecordAssignment(std::uint64_t assigned, Clock::time_point observedAt)
        {
            State["AssignedMiB"] = assigned;
            AssignmentObservation.Record(observedAt);
        }

        void InvalidateCoverage()
        {
            HotAddCoverageVerified = false;
            ReclaimConfirmed = false;
            ReclaimCoverageInvalidated = true;
            UnreclaimedGuestTotalBytes = 0;
        }

        void Adjust()
        {
            std::uint64_t SampleRevision;
            {
                std::lock_guard Lock(Gate);
                if (Resize) Reconcile();
                if (Resize || (!PendingTarget && (Suspended || Halted || Clock::now() < RetryAfter))) return;
                SampleRevision = Revision;
            }
            auto Assigned = ReadAssignment();
            auto const ObservedAt = Clock::now();
            {
                std::lock_guard Lock(Gate);
                if (Stopping) return;
                if (PendingTarget)
                {
                    if (!Assigned || *Assigned != PendingTarget)
                    {
                        if (Clock::now() >= PendingDeadline)
                        {
                            Halted = true;
                            HotAddCoverageVerified = false;
                            ReclaimConfirmed = false;
                            ReclaimCoverageInvalidated = true;
                            State["State"] = "ResizeUnconfirmed";
                            State["LastError"] = "HCS did not report the requested assignment.";
                            if (Assigned)
                            {
                                // Native completion and a settled assignment are known.
                                // Stop adjusting this epoch, but leave other lifecycle actions available.
                                ClearGuestSample();
                                RecordAssignment(*Assigned, ObservedAt);
                                LastSettledAssignmentMiB = *Assigned;
                                PendingTarget = 0;
                            }
                        }
                        return;
                    }
                    PendingTarget = 0;
                    Halted = false;
                    ClearGuestSample();
                    if (GuestKind == GuestType::Linux && !ReclaimCoverageInvalidated && UnreclaimedGuestTotalBytes &&
                        *Assigned < LastSettledAssignmentMiB)
                        ReclaimConfirmed = true;
                    RecordAssignment(*Assigned, ObservedAt);
                    LastSettledAssignmentMiB = *Assigned;
                    // Only an exact readback of our own request extends the backed range.
                    if (*Assigned > CoverageMiB) UnreclaimedGuestTotalBytes = 0;
                    CoverageMiB = (std::max)(CoverageMiB, *Assigned);
                    State.erase("LastError");
                    State["State"] = "Active";
                    Failures = 0;
                    // Sample guest demand again after confirmed memory assignment.
                    return;
                }
                if (Revision != SampleRevision || Suspended || Halted) return;
                if (!Assigned)
                {
                    ClearAssignmentSample();
                    State["State"] = "WaitingForHcsAssignment";
                    return;
                }
                auto PreviousAssignment = LastSettledAssignmentMiB;
                if (!CoverageMiB)
                {
                    CoverageMiB = *Assigned;
                    HotAddCoverageVerified = *Assigned == StartupMiB;
                }
                else if (PreviousAssignment && PreviousAssignment != *Assigned)
                {
                    // An outside change does not prove a complete hot-add block.
                    InvalidateCoverage();
                }
                if (PreviousAssignment != *Assigned)
                    ClearGuestSample();
                RecordAssignment(*Assigned, ObservedAt);
                LastSettledAssignmentMiB = *Assigned;
            }
            auto Guest = QueryGuestMemoryTelemetry(RuntimeId, Stopping);
            std::optional<std::uint64_t> Readback;
            if (Guest && !Stopping) Readback = ReadAssignment();
            auto const ReadbackAt = Clock::now();
            std::unique_lock Lock(Gate);
            if (Stopping || Revision != SampleRevision || Suspended) return;
            if (Guest && !DynamicMemoryDemandAssignmentIsCurrent(*Assigned, Readback))
            {
                // A transient absent readback hides stale UI data but does
                // not itself prove an outside resize. Keep the last settled
                // identity for the next comparison.
                ClearAssignmentSample();
                if (Readback) InvalidateCoverage();
                State["State"] = "WaitingForHcsAssignment";
                return;
            }
            if (Readback) AssignmentObservation.Record(ReadbackAt);
            auto Usable = Guest ? DynamicMemoryUsableGuestBytes(*Assigned, Guest->TotalBytes,
                Guest->AvailableBytes, ReclaimConfirmed ? CoverageMiB : 0, UnreclaimedGuestTotalBytes) : std::nullopt;
            if (!Usable)
            {
                ClearGuestSample();
                State["State"] = "WaitingForGuestTelemetry";
                return;
            }
            State["GuestTotalBytes"] = Guest->TotalBytes;
            State["GuestAvailableBytes"] = Guest->AvailableBytes;
            State["EffectiveGuestTotalBytes"] = *Usable;
            if (GuestKind == GuestType::Linux && *Assigned == CoverageMiB)
                UnreclaimedGuestTotalBytes = Guest->TotalBytes;
            auto HotAddQuantumMiB = Guest->HotAddGranularityBytes / MiB;
            if (GuestKind == GuestType::Windows && !HotAddQuantumMiB) HotAddQuantumMiB = 128;
            if (!HotAddCoverageVerified) HotAddQuantumMiB = 0;
            bool GrowthLimited = false;
            auto Desired = SelectDynamicMemoryTarget(Policy, *Assigned, *Usable, Guest->AvailableBytes,
                Guest->BootId, DemandHistory, CoverageMiB, HotAddQuantumMiB, &GrowthLimited);
            if (Desired != *Assigned)
            {
                Lock.unlock();
                Submit(Desired, SampleRevision);
            }
            else
            {
                if (GrowthLimited)
                {
                    State["State"] = "GrowthLimited";
                    if (!HotAddCoverageVerified)
                        State["LastError"] = "The backed memory boundary is unverified. Shut down and start the VM to enable further hot-add.";
                    else if (!HotAddQuantumMiB)
                        State["LastError"] = "The guest has not reported a memory block size for hot-add.";
                    else if (CoverageMiB & 1)
                        State["LastError"] = "The backed memory boundary is not aligned to a 2 MiB HCS increment.";
                    else
                        State["LastError"] = "A complete guest memory block does not fit the growth limit.";
                }
                else if (!Failures)
                {
                    State["State"] = "Active";
                    State.erase("LastError");
                }
            }
        }

        void Run() noexcept
        {
            try
            {
                std::unique_lock Lock(Gate);
                while (!Stopping)
                {
                    auto Interval = PendingTarget ? std::chrono::seconds(1) :
                        std::chrono::seconds(Policy.AdjustmentIntervalSeconds) * (1u << (std::min)(Failures, 3u));
                    auto CurrentRevision = Revision;
                    Wake.wait_for(Lock, Interval, [&] { return Stopping || CurrentRevision != Revision; });
                    if (Stopping) break;
                    auto const AttemptRevision = Revision;
                    Lock.unlock();
                    try { Adjust(); }
                    catch (...)
                    {
                        auto Error = Mile::WinRT::ToHResultError();
                        std::lock_guard Update(Gate);
                        // An outdated sampler must not overwrite a policy
                        // change or publish a new backoff. Pending HCS
                        // operations still need error reconciliation.
                        if (!Stopping && (PendingTarget || AttemptRevision == Revision))
                        {
                            if (!PendingTarget) ClearAssignmentSample();
                            else DemandHistory.LowDemandSamples = 0;
                            Failures = (std::min)(Failures + 1, 3u);
                            RetryAfter = Clock::now() + std::chrono::seconds(Policy.AdjustmentIntervalSeconds) * (1u << Failures);
                            if (PendingTarget && Clock::now() >= PendingDeadline) Halted = true;
                            State["State"] = PendingTarget && Halted ? "ResizeUnconfirmed" : "HcsError";
                            State["LastError"] = winrt::to_string(Error.message());
                        }
                    }
                    Lock.lock();
                }
            }
            catch (...) { ::OutputDebugStringW(L"The HCS dynamic memory worker stopped unexpectedly.\n"); }
            // The native publication guard owns a Windows mutex on this thread.
            if (Resize) (void)::HcsCancelOperation(Resize.get());
            Resize.close();
            NativeMutation.reset();
            System.close();
        }

    public:
        HcsDynamicMemory(VirtualMachineConfiguration const& Configuration, winrt::guid Id)
            : Policy(Configuration.DynamicMemory), StartupMiB(Configuration.MemorySize), GuestKind(Configuration.GuestType), RuntimeId(Id),
              NamespaceId(Configuration.HcsIdentity.NamespaceId),
              KernelName(Configuration.HcsIdentity.KernelName(Configuration.Name)),
              SpaceBudgetMiB((std::max)(Configuration.MemorySize, Configuration.DynamicMemory.MaximumMiB)),
              Worker([this] { Run(); }) {}

        ~HcsDynamicMemory()
        {
            {
                std::lock_guard Lock(Gate);
                Stopping = true;
            }
            Wake.notify_all();
            Worker.join();
        }

        void SetSuspended(bool Value, bool RequireSettled = false)
        {
            std::lock_guard Lock(Gate);
            if (RequireSettled && PendingTarget)
                throw winrt::hresult_error(E_PENDING, L"Wait for HCS to confirm the in-flight memory assignment before changing this runtime.");
            if (Suspended == Value) return;
            Suspended = Value;
            ++Revision;
            DemandHistory.LowDemandSamples = 0;
            Wake.notify_all();
        }

        void UpdatePolicy(DynamicMemoryConfiguration const& Value)
        {
            std::lock_guard Lock(Gate);
            Policy = Value;
            if (Policy.Enabled) SpaceBudgetMiB = (std::max)(SpaceBudgetMiB, Policy.MaximumMiB);
            ++Revision;
            DemandHistory.LowDemandSamples = 0;
            Failures = 0;
            RetryAfter = {};
            if (!PendingTarget) Halted = false;
            if (!Policy.Enabled)
            {
                ClearGuestSample();
                State.erase("TargetMiB");
                State.erase("LastError");
            }
            Wake.notify_all();
        }

        Json Status() const
        {
            std::lock_guard Lock(Gate);
            auto Snapshot = State;
            Snapshot["Enabled"] = Policy.Enabled;
            if (!Policy.Enabled) Snapshot["State"] = "Disabled";
            else if (Suspended && !PendingTarget && !Halted) Snapshot["State"] = "Suspended";
            auto const Evidence = AssignmentObservation.Describe(Clock::now(), Policy.Enabled, Suspended,
                PendingTarget != 0, Halted);
            Snapshot["AssignmentEvidence"] = {{"Condition", Evidence.Condition}};
            if (Evidence.AgeSeconds) Snapshot["AssignmentEvidence"]["AgeSeconds"] = *Evidence.AgeSeconds;
            if (PendingTarget) Snapshot["PendingTargetMiB"] = PendingTarget;
            return Snapshot;
        }

        std::uint64_t SaveSpaceBudgetMiB() const
        {
            std::lock_guard Lock(Gate);
            auto Assigned = State.find("AssignedMiB");
            if (Assigned != State.end() && !PendingTarget) return Assigned->get<std::uint64_t>();
            return SpaceBudgetMiB;
        }
    };
}
