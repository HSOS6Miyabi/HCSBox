# Host VM group file access

`ExecuteHcsVmGroupFileAccessManagement` manages read-only access for the entire
host's virtual machine group. Its required scope is
`HostVirtualMachineGroup`. It has no selected VM/group selector and does not
claim per-VM isolation. Only new catalog-owned copies of controlled local files
can be granted. Existing paths cannot be enrolled or adopted.

## Official API and identity

Windows SDK 10.0.26100.0 `um/computecore.h` declares:

```cpp
HRESULT WINAPI HcsGrantVmGroupAccess(PCWSTR filePath);
HRESULT WINAPI HcsRevokeVmGroupAccess(PCWSTR filePath);
```

Microsoft's [API overview](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/apioverview)
describes the grant as read-only. The
[grant reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsgrantvmgroupaccess)
and [revoke reference](https://learn.microsoft.com/en-us/virtualization/api/hcs/reference/hcsrevokevmgroupaccess)
accept only a path. Microsoft's
[well-known SID specification](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-dtyp/81d92bba-d22b-4a8c-908a-554ab29148ab)
identifies `S-1-5-83-0` as `NT VIRTUAL MACHINE\Virtual Machines`, whose membership
VMMS maintains. The scope is that global group, not an administrative UUID.

The documented API does not promise exact ACE bytes. The implementation
therefore verifies the real observed delta instead of guessing the native ACE
layout. Supported deltas contain one to four explicit allow ACEs for this SID,
without inheritance flags and with only `FILE_GENERIC_READ` rights after generic
mapping. Other observed native output leaves an `Uncertain` record and cannot
authorize a subsequent revoke. No automatic rollback is attempted.

## Request contract

All requests require `Version: 1` and `Action`. All actions require an unrestricted
administrative token. Apart from capabilities, requests also require `OwnerSid`
matching the actual current token user and `Scope: HostVirtualMachineGroup`.
Unknown fields are rejected. Requests are bounded to 8 KiB.

`HcsVmGroupFileAccessRequest.h` exposes the pure production
`HcsVmGroupFiles::Request Parse(Json const&)` seam. It uses only JSON and the
standard library. The management entry calls it before administrator/token
checks, store construction or ACL inspection. It validates the entire field
whitelist, scope, canonical SID syntax, UUIDs, confirmed boolean, bounded
integer revision, volume/file ID syntax, drive-rooted local source path syntax,
and ACL fingerprint shape and raw ACE/field consistency. Path validation here
is syntactic; the subsequent fixed-drive, file protection, identity and owner
checks remain runtime admission checks. Pure parser tests must include only
this request header and must not invoke the management entry or native backend.

| Action | Additional fields | Result |
| --- | --- | --- |
| `HcsVmGroupFileAccessCapabilities` | none | Dynamic availability of both native exports and limitations |
| `HcsVmGroupFileAccessJournal` | none | Current revision and this owner's files/journal |
| `HcsVmGroupFileAccessCreateFile` | `SourceFilePath`, mutation fields below | New private catalog-owned copy, UUID and file identity |
| `HcsVmGroupFileAccessInspect` | `Id` | Current identity, ACL fingerprint, recorded state and match status |
| `HcsGrantVmGroupAccess` | `Id`, expected identity/ACL, mutation fields | Host-wide read-only group grant on the owned file |
| `HcsRevokeVmGroupAccess` | `Id`, expected identity/ACL, mutation fields | Revoke only the exact owned grant |

Mutation fields are `RequestId` (unique nonzero UUID), `ExpectedRevision`
(nonnegative current ledger revision) and `Confirmed: true`. Grant and revoke
also require `ExpectedFileIdentity` equal to the inspected identity string and
`ExpectedAclFingerprint` equal to the complete inspected fingerprint object.
The latter is a lossless representation of owner, primary group, security
descriptor control, ACL revision and every ordered ACE byte, together with
parsed ACE type, flags, mask and SID. It is not a lossy hash.

## Creation and ownership

Creation copies at most one GiB from a canonical absolute local path on a fixed
drive. The source must already be a private protected administrative file with
one hard link and no reparse points. Source and ancestors remain pinned; the
source stamp must stay unchanged throughout the copy. The new destination is
derived from a generated UUID inside
`ProgramFiles/NanaBox.HcsVmGroupAccess`; the caller cannot select its path.
The source ACL is not copied. A protected SYSTEM/administrators ACL is supplied
at creation. The destination writer is flushed and closed before its identity
is recorded, so last-write time is finalized.

A durable `Creating` intent precedes file creation. Enrollment requires the new
file's protected private ACL to have no VM group ACEs. The new UUID, path,
owner, identity and baseline ACL enter `Private` state only after verification.
Partial creation is retained as `Uncertain`; this API does not delete it.

## Grant and revoke

Grant requires `Private` state, exact baseline ACL, the recorded file identity
and matching expected identity/ACL supplied by the confirmed caller. After
flushing a `Pending` intent, the implementation rechecks the same pinned file,
calls the native grant and records its HRESULT and observed identity/ACL. It
transitions to `Granted` only when removing the newly observed read-only global
group ACEs yields exactly the recorded baseline. Thus every remaining ACE,
owner, primary group and descriptor-control field must be unchanged.

Revoke requires `Granted` state, this caller's catalog ownership, matching file
identity and the exact ACL observed after successful grant. Removing the owned
group ACEs from that ACL must yield the private baseline. Consequently no
pre-existing group grant is adopted, and no changed or additional authorization
can be silently revoked. After the native revoke, the observed ACL must equal
the entire private baseline before the file returns to `Private`.

Identity evidence includes volume/file ID, creation time, last-write/change
times, length and allocation. The observed change time must exactly match the
prior recorded witness before each operation. Across the intentional native
ACL transition, only change time may differ; the new value becomes the next
operation's exact witness. Administrative ACL changes
outside the product's serialized workflow are outside the store's cooperative
lock; observed changes cause refusal or `Uncertain`, never repair.

## Journal, bounds and failures

The protected ledger is serialized with a non-shared lock and published with
flush plus write-through replacement. It retains at most 32 files, 256 requests
and 8 MiB. Full ledgers refuse new mutations; no records are silently pruned.
Revisions and request IDs reject stale or repeated submissions.

Each native operation has a durable intent before invocation, including
`NativeCallMayHaveRun: true`. `NativeCalled` records an observed invocation in
the terminal journal; a pending entry with `NativeCalled: false` must never be
interpreted as proof that a crashed native operation did not run. A failed
native call, unexpected ACL delta, changed identity or incomplete completion
leaves `Pending`/`Uncertain` evidence and blocks all further mutation of that
file. Inspect and journal remain available; neither authorizes recovery.
Unavailable exports produce a durable `Unsupported` request with
`VmGroupAccessExportsUnavailable` and leave the file state unchanged.

A leftover `ledger.pending` publication file blocks further writes and is
retained for investigation. Version-1 refusal ledgers are not migrated or
treated as ownership evidence. Unsupported ACE types, inherited/broader native
group grants, arbitrary-file enrollment, shared/multi-owner grant adoption,
uncertain recovery and deletion are deliberately unsupported cases.

This workflow does not access guest filesystems or modify guest approval policy.
Implementation was authored without executing the product's ACL/HCS backend.
