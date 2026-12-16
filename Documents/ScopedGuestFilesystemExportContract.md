# Scoped guest filesystem export contract (not implemented)

Source baseline: `76b0007cdf9cc408d9e729e6ce40be05163f6c72`. This contract does not change any endpoint,
grant or permission. Do not use the legacy desktop file path for a staged
share; ordinary desktop access can continue under its own existing approval.

## Existing proof and its boundary

| Source | What it proves | What it cannot prove |
| --- | --- | --- |
| `NanaBox/RuntimeService.cpp` owner adoption and final Status query; `NanaBox/GuestFilesystemRuntimeBinding.h` `BindGuestFilesystemRuntime` and `ConfirmGuestFilesystemRuntime` | Verified worker process ID and creation time; exact runtime ID and generation; caller SID checked against current legacy approval. The final policy read compares the selected registration, protected config, and that approval. | A dedicated guest exporter, opened guest folder, guest principal, stage revision, per-operation permission, or an attached mount. |
| `NanaBox/RuntimeService.cpp` `InspectScopedGuestFilesystemShare` | A protected per-VM stage matches that registration and its current approval. | No root or live runtime evidence. This action always returns `DedicatedExportVerified:false`. |
| `GuestTool/GuestFilesystemSessionAgent.cpp` refresh and mount paths | Consume the legacy approval revision and runtime instance. | Neither proves a scoped lease; polling and a Busy stop do not revoke file I/O. |
| `GuestTool/FilesystemServer/filesystem.go` `newExport` and `attacher.Attach` | `os.OpenRoot` retains the configured export directory in the guest. | The attachment carries no registered VM ID, runtime generation, local SID, stage revision, root witness, or lease. A generic writable flag does not restrict Share Mode verbs. |
| `GuestTool/InstallLinuxGuestFilesystem.sh` and `GuestTool/InstallWindowsGuestFilesystem.ps1` default provider configuration | The existing provider can serve `-all-roots`. Linux installs it under root. | A privileged daemon's ability to open a path is not the effective permission of an approved guest principal. |

Never treat an ordinary `Ready`, path string, alias, port, configurable
flag, or client-provided assertion as dedicated proof. Unknown, old, or
all-roots proof families are denials for Shared Mode.

## Required producer and consumer

1. **Administrative catalog**: load the exact registered VM and current
   protected approval and stage revisions. Validate the selected alias,
   canonical relative folder, explicit eligible local SID list and allowed
   verbs. A staged selection remains inert. Configuration or approval change
   invalidates the corresponding revision; no implicit migration from the
   legacy endpoint.
2. **Owner and local caller**: use the existing owner-pinned authenticated
   Status path to establish registered VM and worker PID/creation and
   runtime ID/generation. Obtain the selected local account from the
   interactive caller's authenticated token, not an RPC argument or
   configuration file. The final protected policy read must include the
   scoped stage as well as the legacy approval. These are prerequisites,
   not export proof.
3. **Guest exporter**: over a separately authenticated connection bound to
   that owner and runtime epoch, a dedicated exporter opens only the
   selected folder and retains its opened root. It supplies a versioned
   dedicated proof with the exact managed VM/runtime epoch, stage and legacy
   approval revisions, selected principal mapping, stable identity of the
   retained guest root object, and export lease identity. The binder must
   not accept a namestring as an object identity or trust a guest echo of
   host request fields as independent verification. Reopen/replacement
   requires a new proof and lease. No fallback to all-roots on missing proof.
4. **Guest authorization**: require an explicitly defined guest identity
   or guest-side access mechanism that can enforce that identity's actual
   ACLs on the opened object for every operation. Deny unsupported mapping
   and ACL modes. The dedicated server may allow only verified Read, Write,
   and Append verbs selected by the protected policy and guest permission
   check; other mutating verbs remain denied. Guest containment,
   non-following operations where required, and reparse/symlink policy
   must hold at the data path, not just during configuration.
5. **Windows broker/data path**: match the exporter proof to the
   owner-pinned runtime and the original authenticated caller, exact
   revisions, pinned root identity, dedicated lease and requested verb
   before forwarding each new operation. Cached or reconnected handles
   carry the same scope, never authority of their own. No DACL widening,
   public pipe, reusing legacy all-roots transport, or approving a mount
   when an endpoint can bypass the per-operation guard.

## Revocation ordering

An implementation must give a precise admission linearization point shared
by the protected revision and operation dispatch. Fence new I/O for the
old revision or lease before acknowledging revocation; coordinate an
authoritative guest-side epoch/lease fence as well if it has independently
reachable paths. If a process, guest, or connection cannot confirm its
fence, report containment unconfirmed and refuse new grants or reconnects
that could revive the old binding. Do not claim that disconnecting a UI or
receiving a Busy stop result establishes revocation. Distinguish a rejected
new operation from already-dispatched I/O whose outcome may be unknown;
do not promise to undo it. On restart, the protected revision and fresh
owner/lease evidence are mandatory, including for any surviving handle.

## Minimum acceptance before enablement

- Portable host tests: exact proof accepted structurally via a trusted
  injected producer; missing or legacy family, wrong VM/SID/PID/creation/
  epoch/revision/root/lease/verb denied, including stale policy between
  reads. A structurally valid proof does not itself permit a mount.
- Portable guest tests: opened directory identity retained, replacement
  rejected, unauthenticated attachment denied, guest ACL denial overrides
  approved host RW, and unsupported verbs remain denied. Check both host
  and guest revocation ordering for a fresh operation, cached handle and
  reconnect; verify an unknown dispatch outcome isn't reported as undone.
- Native disposable acceptance, separately approved: exact host/guest build,
  real token and service ownership, real restricted guest identity and ACL
  tests, dedicated endpoint, independent bound-root verification, restart
  and revocation with surviving/reconnected handles, denial of legacy
  substitution. No host privilege or user VM testing is covered here.
- The Go module `GuestTool/FilesystemServer/go.mod` requires Go 1.25.0 or
  later (`os.OpenRoot`). To run the isolated Go fixtures, first stage an
  approved official toolchain with verified digest and an approved cache
  of exactly the modules pinned in `go.mod`/`go.sum`. Run from that module
  with local toolchain selection, no workspace or dependency downloads,
  and `go test -mod=readonly ./...`. Do not use a placeholder test or a
  legacy exporter run as evidence for the dedicated contract.
