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
