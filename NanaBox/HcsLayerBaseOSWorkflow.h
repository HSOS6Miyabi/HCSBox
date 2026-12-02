// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace NanaBox::HcsLayers::BaseOS
{
// Pure orchestration boundary. No caller-supplied path, volume name, or HANDLE
// crosses this interface. The native adapter owns admission and identity pins.
enum class Operation { SetupLayer, SetupVolume, GetMountPath };
enum class Phase { Reserved, NativeIntent, NativeComplete, Ready, Uncertain };
struct Options
{
    bool VirtualMachine = false;
    bool DisableCiCacheOptimization = false;
    bool SkipUpdateBcdForBoot = false;
};
struct Request
{
    Operation Action = Operation::SetupLayer;
    std::string LayerId, DiskId, OwnerId;
    std::uint64_t ExpectedLayerRevision = 0, ExpectedDiskRevision = 0;
    // Volume/query requires a pre-existing, exclusively admitted owned mount.
    std::string MountLeaseId;
    std::uint64_t ExpectedMountRevision = 0;
    Options Settings;
};
struct Evidence
{
    std::string LayerId, DiskId, OwnerId;
    std::string LayerDirectoryIdentity, DiskDirectoryIdentity, DiskFileIdentity;
    std::uint64_t LayerRevision = 0, DiskRevision = 0;
    bool Unmounted = false;
    std::string MountLeaseId, MountIdentity;
    std::uint64_t MountRevision = 0;
};
struct Record
{
    std::string OperationId;
    Operation Action = Operation::SetupLayer;
    Options Settings;
    Evidence Resources;
    Phase State = Phase::Reserved;
    std::uint64_t Revision = 0;
    std::uint32_t HResult = 0;
};
struct RecoveryRequest
{
    std::string OperationId, OwnerId;
    std::uint64_t ExpectedRevision = 0;
    bool Confirmed = false;
};
struct NativeResult
{
    std::uint32_t HResult = 0;
    // Informational only; never accepted back as authority by admission.
    std::wstring MountPath;
};
struct Result
{
    bool Success = false, Supported = true, ResourcesRetained = true;
    Record Ledger;
    NativeResult Output;
};
inline bool Failed(std::uint32_t result) { return (result & 0x80000000U) != 0; }
inline bool Same(Options const& a, Options const& b)
{
    return a.VirtualMachine == b.VirtualMachine &&
        a.DisableCiCacheOptimization == b.DisableCiCacheOptimization &&
        a.SkipUpdateBcdForBoot == b.SkipUpdateBcdForBoot;
}
inline bool Same(Evidence const& a, Evidence const& b)
{
    return a.LayerId == b.LayerId && a.DiskId == b.DiskId && a.OwnerId == b.OwnerId &&
        a.LayerDirectoryIdentity == b.LayerDirectoryIdentity &&
        a.DiskDirectoryIdentity == b.DiskDirectoryIdentity && a.DiskFileIdentity == b.DiskFileIdentity &&
        a.LayerRevision == b.LayerRevision && a.DiskRevision == b.DiskRevision &&
        a.Unmounted == b.Unmounted && a.MountLeaseId == b.MountLeaseId &&
        a.MountIdentity == b.MountIdentity && a.MountRevision == b.MountRevision;
}
// Kept alive from preflight through final readback. Implementations must hold
// Store/admission locks, pin owned root/ancestors/file identities, deny VM and
// maintenance use, overlay/filter/legacy/baseOS references and foreign mounts.
// Destruction releases in-process pins only, never the durable references.
class Admission
{
public:
    virtual ~Admission() = default;
    virtual Evidence const& Proof() const = 0;
    virtual void Revalidate() = 0;
    // The adapter resolves layer root and disk HANDLE from pinned witnesses.
    // SetupVolume resolves volume from HcsGetLayerVhdMountPath on THAT handle,
    // then checks the active lease's mount identity before calling SetupVolume.
    virtual NativeResult Invoke(Operation, Options const&) = 0;
};
class Effects
{
public:
    virtual ~Effects() = default;
    // Export/schema availability only; not a claim of host operation success.
    virtual bool Supports(Operation, Options const&) = 0;
    // Must authenticate the caller using its token, enforce owner/admin policy,
    // verify canonical IDs and exact revisions, and return only owned objects.
    // SetupLayer: exclusively owned UNMOUNTED disk. Volume/query: exact active
    // owned mount lease, owner, revision and current VHD/volume identities.
    // No path-based enrollment, automatic attach, or host-volume fallback.
    virtual std::unique_ptr<Admission> Admit(Request const&) = 0;
    // Recovery admission must compare ALL persisted immutable evidence and
    // retain locks/pins. It must not acquire authority from a stored path.
    // Enforce administrator/owner policy from the authenticated caller token,
    // never from OwnerId alone. Require exact operation nonce and owner.
    virtual std::unique_ptr<Admission> Readmit(Record const&, RecoveryRequest const&) = 0;
    virtual std::string NewOperationId() = 0;
    // Atomic protected publish + durable flush + exact readback; CAS on prior
    // revision/operation identity. Initial publish atomically reserves both
    // layer and disk (and mounted lease where applicable) against all users.
    // Return only after durable references exist. Throw on ambiguous outcomes.
    virtual void Publish(Record const&, std::uint64_t previousRevision, bool initial) = 0;
    // Read authoritative record under the same admission lock. Strict parser
    // must reject unknown enum values, malformed IDs/evidence, extra fields,
    // revision overflow, invalid phase/result combinations and duplicate IDs.
    virtual Record Read(std::string const& operationId) = 0;
};
inline void CheckEvidence(Request const& request, Evidence const& proof)
{
    if (request.LayerId.empty() || request.DiskId.empty() || request.OwnerId.empty() ||
        request.LayerId == request.DiskId || proof.LayerId != request.LayerId ||
        proof.DiskId != request.DiskId || proof.OwnerId != request.OwnerId ||
        proof.LayerRevision != request.ExpectedLayerRevision || proof.DiskRevision != request.ExpectedDiskRevision ||
        proof.LayerDirectoryIdentity.empty() || proof.DiskDirectoryIdentity.empty() || proof.DiskFileIdentity.empty())
        throw std::invalid_argument("Exact managed layer/disk identity and revisions are required.");
    if (request.Action == Operation::SetupLayer)
    {
        if (!proof.Unmounted || !request.MountLeaseId.empty() || request.ExpectedMountRevision != 0 ||
            !proof.MountLeaseId.empty() || !proof.MountIdentity.empty() || proof.MountRevision != 0)
            throw std::invalid_argument("Base OS layer setup requires an exclusively owned unmounted VHD.");
    }
    else if (proof.Unmounted || request.MountLeaseId.empty() || request.MountLeaseId != proof.MountLeaseId ||
        request.ExpectedMountRevision != proof.MountRevision || proof.MountIdentity.empty())
        throw std::invalid_argument("Select an active owned mounted-volume lease at its exact revision.");
}
inline void ValidateRecord(Record const& record)
{
    if (record.OperationId.empty() || record.Revision == 0 ||
        (record.Action != Operation::SetupLayer && record.Action != Operation::SetupVolume &&
         record.Action != Operation::GetMountPath)) throw std::invalid_argument("Invalid Base OS record.");
    if (record.State != Phase::Reserved && record.State != Phase::NativeIntent &&
        record.State != Phase::NativeComplete && record.State != Phase::Ready && record.State != Phase::Uncertain)
        throw std::invalid_argument("Invalid Base OS phase.");
    if (record.State == Phase::Uncertain ? !Failed(record.HResult) : record.HResult != 0)
        throw std::invalid_argument("Invalid Base OS phase/result combination.");
    auto const& proof = record.Resources;
    Request request; request.Action = record.Action;
    request.LayerId = proof.LayerId; request.DiskId = proof.DiskId; request.OwnerId = proof.OwnerId;
    request.ExpectedLayerRevision = proof.LayerRevision; request.ExpectedDiskRevision = proof.DiskRevision;
    request.MountLeaseId = proof.MountLeaseId; request.ExpectedMountRevision = proof.MountRevision;
    CheckEvidence(request, proof);
}
inline void PublishNext(Effects& effects, Record& record, Phase phase, std::uint32_t result = 0)
{
    if (record.Revision == UINT64_MAX) throw std::overflow_error("Base OS ledger revision exhausted.");
    bool allowed = (record.State == Phase::Reserved && (phase == Phase::NativeIntent || phase == Phase::Uncertain)) ||
        (record.State == Phase::NativeIntent && (phase == Phase::NativeComplete || phase == Phase::Uncertain)) ||
        (record.State == Phase::NativeComplete && phase == Phase::Ready);
    if (!allowed) throw std::logic_error("Invalid Base OS phase transition.");
    auto next = record;
    next.State = phase; next.HResult = result; ++next.Revision;
    ValidateRecord(next);
    effects.Publish(next, record.Revision, false);
    record = std::move(next);
}
inline Result Execute(Effects& effects, Request const& request)
{
    if (request.Action != Operation::SetupLayer && request.Action != Operation::SetupVolume &&
        request.Action != Operation::GetMountPath) throw std::invalid_argument("Unknown Base OS operation.");
    if (!effects.Supports(request.Action, request.Settings))
    {
        Result result; result.Supported = false; result.ResourcesRetained = false;
        result.Output.HResult = 0x80070032U; // ERROR_NOT_SUPPORTED; no admission/mutation.
        return result;
    }
    auto admission = effects.Admit(request);
    if (!admission) throw std::logic_error("Missing managed Base OS admission.");
    CheckEvidence(request, admission->Proof());
    // A query takes the existing owned-mount admission only. It does not mutate
    // the VHD or create a permanent setup reservation that would block setup.
    if (request.Action == Operation::GetMountPath)
    {
        admission->Revalidate();
        auto native = admission->Invoke(request.Action, request.Settings);
        admission->Revalidate();
        if (!Failed(native.HResult) && native.MountPath.empty()) native.HResult = 0x8007000DU;
        Record observation; observation.Action = request.Action; observation.Resources = admission->Proof();
        observation.State = Failed(native.HResult) ? Phase::Uncertain : Phase::Ready;
        observation.HResult = native.HResult;
        return {!Failed(native.HResult), true, true, observation, native};
    }
    Record record; record.OperationId = effects.NewOperationId(); record.Action = request.Action;
    record.Settings = request.Settings; record.Resources = admission->Proof();
    if (record.OperationId.empty()) throw std::logic_error("Missing Base OS operation identity.");
    record.Revision = 1;
    ValidateRecord(record);
    effects.Publish(record, 0, true); // Reservation precedes every native effect.
    admission->Revalidate();
    PublishNext(effects, record, Phase::NativeIntent);
    NativeResult native;
    try
    {
        admission->Revalidate();
        native = admission->Invoke(request.Action, request.Settings);
        admission->Revalidate();
        if (request.Action == Operation::GetMountPath && !Failed(native.HResult) && native.MountPath.empty())
            native.HResult = 0x8007000DU; // ERROR_INVALID_DATA
    }
    catch (...) { native.HResult = 0x80004005U; } // Unknown native outcome retains all evidence.
    if (Failed(native.HResult))
    {
        PublishNext(effects, record, Phase::Uncertain, native.HResult);
        return {false, true, true, record, native};
    }
    PublishNext(effects, record, Phase::NativeComplete);
    // Ready is not a deletion/release authorization: setup retains the layer,
    // disk and mount lease until a separate explicit managed teardown exists.
    PublishNext(effects, record, Phase::Ready);
    return {true, true, true, record, native};
}
// Recovery is deliberately non-replaying. NativeIntent/Uncertain cannot prove
// absence or success of setup; never rerun setup or auto-detach/delete a VHD.
inline Result Recover(Effects& effects, RecoveryRequest const& request)
{
    if (!request.Confirmed || request.OperationId.empty() || request.OwnerId.empty())
        throw std::invalid_argument("Confirm recovery of the exact owned Base OS operation.");
    auto record = effects.Read(request.OperationId);
    ValidateRecord(record);
    if (record.OperationId != request.OperationId || record.Revision != request.ExpectedRevision ||
        record.Resources.OwnerId != request.OwnerId)
        throw std::invalid_argument("Stale Base OS recovery selection.");
    auto admission = effects.Readmit(record, request);
    if (!admission || !Same(admission->Proof(), record.Resources))
        throw std::invalid_argument("Base OS recovery identity changed.");
    admission->Revalidate();
    if (record.State == Phase::NativeComplete)
        PublishNext(effects, record, Phase::Ready);
    else if (record.State != Phase::Ready && record.State != Phase::Uncertain)
        PublishNext(effects, record, Phase::Uncertain, 0x80004005U);
    return {record.State == Phase::Ready, true, true, record, {record.HResult, {}}};
}
} // namespace NanaBox::HcsLayers::BaseOS
