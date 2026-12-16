"""Check that production recovery consumes evidence without a second thaw."""
from pathlib import Path
import re

here = Path(__file__).resolve().parents[1]

def read(path):
    return (here / path).read_text(encoding="utf-8-sig")

def between(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start + len(first))]

def ordered(text, *items):
    offset = -1
    for item in items:
        offset = text.index(item, offset + 1)

host = read("NanaBox/VirtualMachineRuntime.ProductionCheckpoint.cpp")
handler = between(host, "VirtualMachineRuntime::ReconcilePendingProductionSave(",
                  "void NanaBox::VirtualMachineRuntime::CleanupFailedProductionSaveTarget(")
capture = between(host, "auto thaw=[&]()", "auto finallyThaw=")
reconcile = between(host, 'if(inspection.value("LiveGuestThawWitnessAvailable",false))',
                    'if(!inspection.value("StoppedJournalReconcileAvailable",false))')
original = between(host, "if(!context->Thawed)", "auto thawEpoch=context")
for path in (capture, original):
    ordered(path, "TryRecordThawWitness", "ThawGuestCheckpoint", "AcceptThaw")
assert "sourceClosed" not in reconcile  # No original in-process save dependency.
entry = between(handler, "VirtualMachineRuntime::ReconcilePendingProductionSave(",
                'if(!inspection.value("StoppedJournalReconcileAvailable",false))')
for effect in ("DynamicMemoryTransition", "HostedSystems::ParentMutationGuard"):
    assert effect not in entry, effect
dispatch = between(read("NanaBox/VirtualMachineRuntime.Checkpoints.cpp"),
                   "VirtualMachineRuntime::ExecuteNativeCheckpointRequest(", 'if (request.Action == NativeCheckpointAction::RetryOnlineThaw)')
ordered(dispatch, "NativeCheckpointAction::InspectPendingProductionSave",
        "return ReconcilePendingProductionSave", "/*inspectOnly=*/true",
        "NativeCheckpointAction::ReconcilePendingProductionSave", "return ReconcilePendingProductionSave",
        "HostedSystems::ParentMutationGuard")
inspect = between(host, "VirtualMachineRuntime::InspectPendingProductionSave(",
                  "VirtualMachineRuntime::ReconcilePendingProductionSave(")
assert "CheckpointCatalogStore::OpenMode::Existing" in inspect and "CheckpointCatalogStore::OpenMode::Existing" in reconcile
ordered(handler, "if(inspectOnly&&retained)return inspection", "if(!retained)",
        "ObserveGuestCheckpointThaw", "if(inspectOnly)", "ProjectNativeProductionThawObservation",
        "if(inspectOnly)return inspection",
        'if(!inspection.value("StoppedJournalReconcileAvailable",false))',
        "HostedSystems::ParentMutationGuard stoppedHostedMutation",
        "DynamicMemoryTransition StoppedMemoryTransition", "HcsStoppedOwnership owner",
        "HostedSystems::ParentMutationGuard hostedMutation", "DynamicMemoryTransition MemoryTransition", "if(!exited)")
ordered(reconcile, "PinAncestors", "GENERIC_READ,FILE_SHARE_READ",
        "ReadThawWitnessConfiguration", "MatchNativeProductionThawCatalog",
        "CanonicalNativeCheckpointId(expectedEpoch)", "AuthorizedContinuationContent",
        'RequireOwnerState("Running")', "ObserveGuestCheckpointThaw",
        "ClassifyNativeProductionThawObservation", "if(observation!=ProductionThawObservation::Observed)",
        "ProjectNativeProductionThawObservation", "return inspection", "CheckpointArtifactStore::Guard",
        "store.Read().Content", 'GuestThawConfirmed', 'RequireOwnerState("Running")',
        "store.AdvanceOperation", '"Started"')
preview = between(reconcile, "if(inspectOnly)", "CheckpointArtifactStore::Guard publication")
ordered(preview, "store.Read().Content!=catalog.Content", "store.ReadOperation().Content!=pending.Content",
        "ReadAllTextFromUtf8TextFile(path)!=current", 'RequireOwnerState("Running")',
        "ProjectNativeProductionThawObservation", "return inspection")
for effect in ("AdvanceOperation", "GuestThawConfirmed", "FenceRequired"):
    assert effect not in preview, effect
view = read("NanaBox/NativeCheckpointManagerView.h")
assert 'result.value("LiveGuestThawWitnessState",std::string())=="ObservedNotRecorded"' in view
assert "Inspection did not record it or clear the recovery fence" in view
for forbidden in ("ThawGuestCheckpoint", "Start", "Save", "SetPaused", "CompleteOperation",
                  "CompleteCheckpointArtifactPublication", "Delete", "Terminate"):
    assert not re.search(r"\b"+forbidden+r"\s*\(", reconcile), forbidden

journal = read("NanaBox/NativeProductionContinuation.h")
arm = between(journal, "void TryRecordThawWitness", "void CompleteConfirmedThaw")
ordered(arm, "Store.ReadOperation", "MatchNativeProductionThawCatalog", "AuthorizedContinuationContent",
        "SaveStateFile", "SerializeConfiguration", "ReadNativeProductionThawWitness",
        "Store.AdvanceOperation")
assert "Token" not in arm and "noexcept" in arm and "catch(...){}" in arm

socket = read("NanaBox/MirroredNetworking.cpp")
observe = between(socket, "NanaBox::ObserveGuestCheckpointThaw(", "void NanaBox::ThawGuestCheckpoint(")
assert "RegisterGuestSocket(" not in observe and "RegCreate" not in observe
ordered(observe, "WSAStartup", "GuestRequest", '"ObserveThaw"')
protocol = read("GuestTool/GuestTool.cpp")
route = between(protocol, 'else if(action=="ObserveThaw")', 'else if(action=="Thaw"||action=="Status")')
assert 'Fields(settings,{"RuntimeEpoch","OperationNonce"})' in route
assert "Checkpoint.ObserveThaw(epoch,nonce)" in route
assert "Token" not in route and "Checkpoint.Thaw(" not in route
for path in ("GuestTool/GuestCheckpointQuiesce.h", "GuestTool/GuestCheckpointVssLease.h"):
    evidence = between(read(path), "bool ObserveThaw(", "nlohmann::json Thaw(")
    assert "Receipt.Observed(" in evidence
    for call in ("ReadReply(", "ReapLocked(", "ReapRetired(", "waitpid(", "::close(", "::poll("):
        assert call not in evidence, call
quiescer = read("GuestTool/GuestCheckpointQuiesce.h")
bookkeeping = between(quiescer, "void ReapLocked()", "static char ReadReply(")
assert "Retired.begin()" in bookkeeping and "::waitpid(*i,&status,WNOHANG)" in bookkeeping
for effect in ("Active", "ReadReply(", "::poll(", "::close(", "Thaw("):
    assert effect not in bookkeeping, effect
reap = between(protocol, "void Reap()\n        {\n            Package.Reap();", "void AfterReply()")
assert "#ifndef _WIN32" in reap and "Checkpoint.ReapRetired();" in reap
assert "agent.Reap();" in protocol and "ReapRetired(" not in route

storage = read("NanaBox/CheckpointCatalog.cpp")
directories = between(storage, "winrt::handle OpenProtectedDirectory(", "void ValidateMetadataFile(")
ordered(directories, "if (Create)", "::CreateDirectoryW", "::CreateFileW", "OPEN_EXISTING")
constructor = between(storage, "CheckpointCatalogStore::CheckpointCatalogStore(", "CheckpointCatalogStore::Validate(")
assert "Create = Mode == OpenMode::Create" in constructor and constructor.count("OpenProtectedDirectory(Base, Create)") == 3
commit = between(storage, "CheckpointCatalogStore::Commit(", "void RequireSnapshot(")
publish = between(storage, "CheckpointCatalogStore::PublishOperation(", "CheckpointCatalogStore::CompleteOperation(")
assert "ReadOperationLocked().Exists" in commit
assert 'Pending.Value.at("BaseRevision") != Current.Value.at("Revision")' in publish
print("Production thaw observation route and checkpoint CAS boundaries verified")
