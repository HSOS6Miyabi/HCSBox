# Scoped guest file sharing preview

This is an administrator-only **preview**, not a shared mount. It does not
apply or save a grant, open a guest directory, start a provider, or authorize
a writer. Existing guest file approvals and their defaults are unchanged.

Use the existing native runtime service action from an elevated shell. Pick
one already registered VM and use that registration's exact ID, existing
guest-files alias, and current protected approval revision. Choose only
enabled local Windows users who already belong to that approval. For example,
save a request with these fields as `share-preview.json`:

```json
{
  "Action": "PreviewScopedGuestFilesystemShare",
  "ServiceName": "NanaBox.Runtime",
  "Share": {
    "Version": 1,
    "Enabled": true,
    "VmId": "<registered VM GUID>",
    "Alias": "<existing approved alias>",
    "ExpectedRevision": 1,
    "Folder": ["team", "documents"],
    "Users": ["<approved local user SID>"]
  }
}
```

If registration uses a nondefault service root, also provide its exact
`Root` beside `ServiceName`. The folder is an explicit relative list of
components under the future guest export root, not a path on the Windows host.
No part of that root is resolved or verified by preview.

```powershell
.\NanaBox.exe --runtime-service-action .\share-preview.json .\share-preview-result.json
```

For explicitly enabled previews, omitting `ReadOnly` requests Read, Write
and Append. Use `"ReadOnly": true` to opt out. If the existing approval is
read-only, the preview refuses a write request, including an omitted
`ReadOnly`. Optionally set `Operations` to an explicit subset of Read,
Write and Append that includes Read and matches the requested mode. No Delete,
other endpoint, group expansion or administrative operations are exposed.
If `Enabled` is absent or false, the result is a disabled preview.

`Enabled:false`, `Applied:false`, and `WriterAuthorized:false` remain
denials even when the preview accepts a request. Actual sharing
requires a protected scope-bound grant and revocation/audit record, an exact
guest-side pinned directory, and per-request authenticated enforcement for
the same VM, root, account, revision and operation, intersected with platform
ACLs. Do not substitute the current all-roots guest service for these checks.

## Record and revoke an inert selection

Use the same administrator-only executable and request/result files. These
operations store or inspect **intent**, not a filesystem permission. The
VM's existing guest-files approval and ACLs do not change.

- Inspect with `Action: "InspectScopedGuestFilesystemShare"`,
  `ServiceName`, and `Id` (the registered VM ID). Revision zero means
  there has been no staged selection in this registration.
- Stage with `Action: "StageScopedGuestFilesystemShare"`, the same
  `ServiceName` and `Id`, `ExpectedStageRevision` from Inspect, and
  the reviewed `Share` object shown above with
  `"AcknowledgeGuestDataChanges": true`. Shared writes can modify
  existing guest data. Opt out with `"ReadOnly": true`. The nested
  `ExpectedRevision` is still the existing guest-files approval revision,
  not the stage revision.
- Revoke with `Action: "RevokeScopedGuestFilesystemShare"`, the same
  `ServiceName` and `Id`, and exact `ExpectedStageRevision`. Omit
  `Share`. A revoked selection cannot be restaged with the old revision.

The protected per-registration record retains the most recent 16 successful
Stage/Revoke actions (revision, originating SID, and UTC Windows FILETIME
timestamp). It is not a tamper-evident log or a log of denied requests, and
does not outlive unregistration. A legacy approval change makes a staged
selection stale; it does not automatically update it. Inspect reports the
stale stage but omits its requested policy. Revoke still works without the
legacy approval. Every result remains `Enabled:false`, `Applied:false`,
`WriterAuthorized:false` and `GuestRootPinned:false`: there is no shared
mount, guest export root binding, or request enforcement in this slice.

## Windows Settings

For a registered VM, use **Settings → Guest Files → Manage authorization →
Configure scoped sharing**. The dialog checks the protected stage, lets
you select up to 64 approved local accounts (none selected by default) and enter a relative guest subfolder,
and defaults to read and write only when the existing approval allows it.
Select **Read-only** to opt out. Review the exact accounts, folder and mode,
then separately confirm saving the configuration. To revoke the staging
record, choose **Remove configuration** and confirm. Cancel leaves the
record unchanged. If a result cannot be confirmed, reopen this dialog to
inspect it instead of repeating the change. The CLI also supports
multiple approved accounts. Neither entry point enables mounting or access.

## Why a staged selection cannot be mounted

Admin Inspect reports `DedicatedExportVerified: false` and one
`HostExportBlocker`:

| Blocker | Next step |
| --- | --- |
| `NoStage` | Review and stage an explicit selection if desired. |
| `ApprovalChanged` | Inspect the current host approval and restage only after review. |
| `InvalidStage` | Review the selected VM, alias, accounts and requested mode; remove the staged selection or replace it with a newly reviewed one. |
| `DedicatedExportEvidenceMissing` | The selection matches protected catalog data, but the product has no dedicated export proof. This is not operator-fixable by retrying or by mounting the legacy endpoint. |

This is catalog-only readback, not confirmation of individual account
liveness, a running VM, a guest path, or effective permissions. The existing
`BindGuestFilesystemRuntime` and `ConfirmGuestFilesystemRuntime` check
owner process identity, runtime instance and legacy approval for desktop
file access, not a staged folder or operation. The existing session agent
uses that legacy binding. Neither it nor an `-all-roots` endpoint can supply
the missing proof.

A future dedicated guest exporter must open and retain only the approved
directory and provide authenticated root object identity and lease evidence
on the exact registered runtime instance. A separate protected host binding
must match that evidence to the stage revision, current approval revision,
authenticated local caller and requested verb. The data path must verify
these bindings on each new operation, including reconnects and existing
handles, intersecting verbs with actual guest ACLs. Revocation must fence
new operations on the revoked generation; it cannot promise to undo a
completed or already-dispatched write. Missing, stale, or mismatched
evidence must remain a denial. No new dispatch or export selection exists
in this version.
