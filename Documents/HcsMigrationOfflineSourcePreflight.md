# Offline migration source-only preflight

The existing administrative, non-elevating migration CLI accepts this new
read-only source action:

```json
{"Action":"HcsMigrationOfflinePreflight","Id":"<registered stopped VM GUID>","TargetId":"<locally enrolled target GUID>"}
```

Use the same `--manage-hcs-migration request.json new-report.json` entry
point from an already authorized administrative session. No writable file,
socket, arbitrary configuration path or operator-provided ownership
assertion is accepted as an argument. Optional Root and ServiceName select
the existing installed runtime service as for other management requests.
The requested output report remains the existing CLI's fresh file.

The broker resolves exactly one protected registration, refuses a running
or ambiguously owned source and pending checkpoint/migration state, and
opens the already enrolled source-role target record without creating an
enrollment store. The enrollment must bind the exact protected managed
snapshot, selected source kernel/namespace and target, not an arbitrary
guest path. The catalog and enrollment are rechecked before returning.
The enrollment's historical runtime GUID is not asserted as an active or
stopped owner epoch.

While the same source mutex is held, the exact namespace-scoped HCS
identity must independently return SystemNotFound with no handle before
and after storage inspection. An unavailable API, conflicting output,
or another HRESULT is not proof of absence. Inspection admits only
supported ordinary VM configurations: local fixed-volume typed virtual
disk chains, guest state and runtime state, without externally attached
storage, hardware assignments, saved RAM, guest file access or other
unresolved dependencies. It checks typed SCSI slots and parent IDs,
opens each actual file without write sharing, and rechecks file identity
and metadata. The independently protected enrolled file set must match
all leaf, parent and state files exactly, with no unexpected files,
missing parents, stale identities or aliases. The mounted guest or
host configuration is not modified when evidence fails.

The `OfflineStageExpectation` portion lists the enrolled session and target,
the historical enrolled runtime ID (not an active owner), the inspected
configuration digest, and the complete configured SCSI slot/depth and
separate state roles. Report-local backing groups distinguish shared parents
from distinct backing objects without publishing file IDs or filesystem
paths. A shared ancestor must have the same next backing object, or be
terminal, wherever it occurs. It may be reached at different depths, but
contradictory histories are refused. These groups are not transferable
storage identity or copy permission. A GUID-only
layout uses version 1. The exact native default controller `NanaBox Scsi
Controller` uses version 2 with `ControllerKind: HcsSymbolic`. Other symbolic
names are not interpreted or converted to GUIDs.

This report is only a point-in-time source observation. It does not
retain those holds after return, attest a storage cut, authenticate a
peer, create or transfer files, or authorize destination start or source
restart. A full offline copy still requires a durable source no-writer
fence, a verified adverse-restart recovery policy, authenticated
destination-owned storage admission, and proof that the destination
observed the complete source cut. Existing live forward gates remain
unchanged, and native HCS migration does not replace disk replication.
Unlike the separate stopped-source clone, preflight creates no local
clone files, storage intent or target registration.

The pure fixture covers exact closure and non-authorizing report shape.
Actual Windows build and one isolated acceptance test should verify scoped
HCS absence, refusal of an active or unowned source, writer/share conflicts,
and correct present/absent enrollment and unmodified source state.
