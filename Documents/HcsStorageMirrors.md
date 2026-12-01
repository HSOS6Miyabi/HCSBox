# Independent managed VHD mirror: reservation design

Status: reservation policy and consumer checks are implemented as preparatory
infrastructure. The native single-disk mirror primitive exists in
`HcsMigrationStorageMirror.h`; there is currently no standalone mirror CLI/UI.
`Reservation::Capabilities` explicitly reports ReserveSupported and
ManagementStartSupported as false: the full VMMS mutation lifecycle remains
unimplemented. Reserve rejects before storage admission or native submission.
No forward migration gate is changed.

## Implemented policy boundary

`CheckpointArtifactMaintenance.h` provides closed schema-3 record validation,
immutable ownership/identity and revision/phase transition validation,
reservation inspection, identity and lexical/volume scope admission, and typed
internal owner operations. Schema 1/2 remains readable. A schema-3 ledger cannot
be downgraded, records cannot be removed, and unknown/owner-lost evidence remains
active. There is no generic administrative release or native-success boolean.
Only a still-owned reservation with no native intent can be released.

The prepared reserve path binds catalog and global ledger revisions, independently
created Ready scratch provenance, directory/file identities, non-differencing
offline native disk information, overlay/legacy exclusion and a fresh complete
global census. Candidate scratch paths participate in directory-share census
even without an Artifacts row. A successful record transaction would release
both layer/global locks before asynchronous native work and retain specific file
pins. This admission path remains behind the VMMS capability gate; the checks
must not be described as a completed global exclusion proof.

Consumer checks cover registry references, creation/publication, disk/parent
chains, directory shares, layer/scratch/filter/overlay/legacy operations,
VM/checkpoint/UI configuration publication and VMMS exposure preflight. Empty
reservation ledgers keep the old path-resolution behavior. New UI configuration
files are enrolled under the publication guard so future census can see them;
manually deleting an enrolled configuration causes the existing census to fail
closed until its lifecycle is reconciled.

VMMS mutations reject while any active reservation exists. Their long-running
PowerShell/native operations do not retain the global policy guard. The old
if-owned ExternalConsumers registration policy is preserved; disks are not
unconditionally registered forever to simulate a VMMS operation lease. A full
VMMS operation intent/settlement protocol is required before Reserve can become
supported. Neither an empty current reservation list nor a complete HCS census
proves that boundary idle.

## Why a new reservation policy is necessary

`CheckpointArtifactRegistry.cpp::AllowReferences` currently excludes only
artifacts in PendingDelete. ReferenceLeases protect references from reclamation;
they are not exclusive maintenance leases. Adding another ReferenceLease or
CreationIntent does not prevent a subsequent VM from attaching the same disk.
`EnrollConfiguration` does not currently call AllowReferences at all.

Holding `CheckpointArtifactStore::Guard` throughout an asynchronous mirror would
freeze unrelated VM and checkpoint work for a potentially unlimited time.
Holding the global HCS layer store lock indefinitely would similarly block
unrelated layer operations. Neither is an acceptable replacement for admission.

The existing census is useful but not sufficient without additional candidate
scope: its directory-share matching iterates global Artifacts. Managed scratch
disks live in `disks.json` and are not necessarily Artifacts. Thus a complete
census cannot alone prove that a share does not expose a scratch disk.

## Narrow initial scope

Only independently created, Ready managed scratch VHD/VHDX entries are eligible.
Paths and identities come from disks.json, its directory witness and disk
metadata. No management request may enroll an arbitrary file, VM disk, physical
disk, VMGS/runtime file, shared backend or existing output. Reject differencing
sources in the initial management workflow; the underlying native primitive's
broader capabilities do not establish managed parent ownership.

The reservation protects the source backing identity, canonical lexical and
volume paths, its managed disk ID/directory witness, and the fresh target
directory namespace. It also protects source reuse through another VHD's parent
chain and through directory shares, including volume aliases. Existing directory
exposure, incomplete census, unknown owner/protocol, foreign native attachment,
pending creation/deletion or overlay/legacy references reject reservation.

## Durable reservation record and owner

A closed MaintenanceReservations record needs: schema/protocol version,
reservation ID, operation ID, kind `OfflineVhdMirror`, managed disk ID,
source identity and canonical/volume paths, directory witness, protected target
namespace, owner process ID plus creation time and random owner incarnation,
initial ledger revision, reservation revision, phase, native submission intent
and explicit native outcome receipt. Fields are produced by trusted admission,
not copied from caller claims. A process ID, owner-dead observation or reservation
record alone never proves offline state or native completion.

Reserve under short global policy lock and short layer lock in one documented
lock order. Read exact revisions; resolve/pin the managed source and directory;
build and verify the complete census including candidate scratch scopes; check
all reservations, exposures and in-flight owners; flush the new reservation
with CAS. Release both global locks before any long native operation. Retain
only specific directory/file/native handles for the operation lifetime.

Every subsequent admission must consume the reservation while holding the same
short policy lock, before publishing a lease, exposing a directory, or submitting
native work. A one-time census followed by an unguarded Start is insufficient.

## Admission coverage required before Start

| Boundary | Required check |
| --- | --- |
| EnrollConfiguration | Resolve actual configured SCSI chains, state files and directory shares with its working directory; reject reserved identities/scopes before enrollment/publication. |
| BeginCreation | Check source-reference closure and target namespace, including resolved volume path, before creation intent. |
| AcknowledgeCreation | Recheck output identity/path against reservations before creating ownership evidence. |
| TransferCreationOperationOwner | Check all files and destination configuration before owner transfer. |
| AcquireReferences / ExtendReferences | Reject any reserved identity in full parent closure; no caller-provided owner bypass. |
| ActivateRuntimeReferences | Recheck the lease's protected references and owner; activation cannot convert a conflicting historical lease into authority. |
| RegisterExternalDisk | Reject any reserved leaf/ancestor before external registration. |
| RegisterDirectoryExposure | Compare canonical lexical and volume scopes against reservations, even when source is absent from Artifacts. |
| VMMS exposure inventory | Include reserved scratch identities; current if-owned optimization considers only Artifacts and can skip scratch. |
| HCS scratch format/delete/discard | Consume the reservation before disk modification; share-delete pins alone do not block formatting. |
| HCS overlay/legacy disk attach and filter/lease acquisition | Consume reservations before attachment; these workflows currently use a separate layer ledger. |
| Reclaim / recovery / retirement / consolidation | Preserve reserved identities and parent dependencies; native cleanup cannot bypass maintenance ownership. |
| VM/checkpoint configuration publication | Guarded writes must validate newly introduced references against reservations before publication. The global mutex alone provides serialization, not policy. |

All error/retry paths must preserve these checks. Reservation ownership does
not grant a general exception: the mirror's internal target-creation path needs
a narrow exact-operation capability, unavailable to generic reference callers.

## Schema and older owners

Making reservations an optional field on schema 1/2 would let old binaries
ignore them. A reservation-capable schema must force old readers to reject.
New readers may retain support for old ledgers without reservations; first
reservation upgrades explicitly and cannot silently downgrade. Two current
writers assign schema 2 directly (`Enroll` and
`HcsNamespaceReferenceTarget::Publish`); both must preserve the newer version.

Old direct HCS layer consumers do not read the global ledger, so changing its
version alone does not fence them. The rollout must cover these boundaries and
reject unknown old active owners; it cannot advertise mixed-version safety.
Malformed or unsupported records fail closed and remain retained. Existing
legacy state must not be reinterpreted as an exclusive reservation.

## Native lifecycle and destructive recovery

Management actions should be a closed typed vocabulary: Plan, Inspect, Start,
Progress, Cancel and Break. Mutations require reservation/operation/owner
binding, expected reservation and ledger revisions, expected phase, and explicit
confirmation. Plan is evidence gathering, not a reservation. Start atomically
reserves before using the existing native Session. Progress proves only the
native single-disk operation state.

Cancel and Break remain explicit native operations. Break requires fresh
fully-mirrored pending progress and durable intent. Cancel success can race
native normal completion; settlement alone does not prove which backing is
active. No whole-VM consistency statement follows from either outcome.

Owner loss leaves an uncertain durable reservation that continues to block new
references and cleanup. No timeout, missing process, reconnect, empty socket or
path-name match releases it. A new process cannot reconstruct the old native
operation or claim to resume it. A same-process orphan may be observed by the
existing read-only reaper, but that observation must not invent a durable
receipt. Releasing a reservation after uncertain owner loss needs a separately
reviewed reconciliation procedure with exact file identities, native
attachment/operation absence evidence, explicit operator-selected outcome and
revision/confirmation checks. Until that procedure exists, retain and reject;
never delete partial mirrors, roll back a completed Break, or rewrite source
ownership automatically.

## Implementation window required

Core: a new `CheckpointArtifactMaintenance.h` policy and typed reservation API,
`CheckpointArtifactRegistry.h/.cpp`, `CheckpointArtifactStore.cpp`,
`CheckpointArtifactCensus.h/.cpp`, and `HcsNamespaceReference.h`.

Admission consumers: `CheckpointVmmsExposure.h`,
`HcsLayerVirtualDisk.h`, `HcsLayerOverlayDisk.h` and their layer/filter/legacy
management callers; `CheckpointArtifactTransactions.cpp` and configuration
publication sites identified above. The exact call graph must be reviewed as
one change; a partial patch cannot enable Start.

After policy coverage and recovery semantics are implemented and validated,
add the independent request/management/command headers. A foreground owner can
consume JSON lines and keep a session across Start/Progress/Cancel/Break. A
one-shot CLI must not pretend later invocations can reopen its asynchronous
operation. Existing migration target/source gates remain independent.
