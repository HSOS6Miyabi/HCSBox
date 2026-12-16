# Offline destination byte verification

On Linux, run the following with ordinary read permissions on a detached,
quiescent staging directory:

```sh
python3 -B Tools/VerifyMigrationStage.py /absolute/staging/root EXPECTED_MANIFEST_SHA256
```

`stage.json` in that directory is a JSON object with `Version: 1`,
canonical nonzero UUIDs under `SessionId`, `SourceRuntimeId`,
`TargetNamespaceId`, `TargetKernelId`, and an array `Members`.
Each member has `Role`, a simple leaf filename `File`, positive byte
count `Size`, and lowercase hexadecimal `Sha256`. Include exactly
one each of `Configuration`, `Vmgs`, and `RuntimeState`. Each
`Scsi` member also has a canonical `ControllerId`, integer `Lun`, and
zero-based `Depth`: 0 is the active leaf, 1 its parent, and so on.
Use version 1 for GUID-only SCSI layouts. Version 2 uses the same shape but
requires at least one SCSI member whose controller ID is exactly
`NanaBox Scsi Controller` and whose `ControllerKind` is exactly `HcsSymbolic`.
Every depth on that controller must declare this kind. GUID controller rows
keep the version 1 fields, and custom labels and aliases are refused.
The same rules apply to the source layout and extracted native expectation.
Enter the expected manifest digest obtained independently from the trusted
source; deriving it from the local manifest would not validate provenance.

The verifier requires a closed staging directory. It rejects any unlisted
entry, including case aliases, symlinks, directories and special files,
without opening that entry. It pins and hashes the listed regular files
without following symlinks or opening a device. It returns success only for the manifest it was
given and does not create a manifest or copy, mount, merge, start or
activate anything. It cannot infer that the source provided every actual
disk or parent, validate VHDX parent metadata, prove a final cut, or secure
exclusive write access. The result is not an authorization to migrate.

To compare the staged bytes against independently selected source/session and
destination identities, specify all four expected IDs:

```sh
python3 -B Tools/VerifyMigrationStage.py /absolute/staging/root EXPECTED_MANIFEST_SHA256 \
  --expected-session-id "$SESSION_ID" --expected-source-runtime-id "$SOURCE_RUNTIME_ID" \
  --expected-target-namespace-id "$TARGET_NAMESPACE_ID" --expected-target-kernel-id "$TARGET_KERNEL_ID"
```

Do not copy the IDs from the staged manifest. The receipt distinguishes this
comparison (`SelectedIdentitiesVerified`) from a byte-only check. The directory
must remain quiescent. This does not fence later writes or prove completeness
against the original HCS storage inventory.

## Reconcile with native offline source preflight

If the trusted native source preflight returned an `OfflineStageExpectation`
object, extract that object to a separate JSON file outside the stage. Obtain
its exact file SHA-256 independently over a trusted channel, in addition to
the trusted manifest digest. Verify those bytes without reformatting either
document:

```sh
python3 -B Tools/VerifyMigrationStage.py /absolute/staging/root EXPECTED_MANIFEST_SHA256 \
  --expected-source-expectation-sha256 EXPECTED_SOURCE_JSON_SHA256 < source-expectation.json
```

This compares the enrollment identities, configuration bytes, both state
roles and the exact SCSI slot/parent depth set. The config digest covers the raw
source configuration, so a reserialized or destination-rewritten config does
not match. Repeated source parent groups must resolve to equal staged byte
receipts and to the same next backing group, or all be terminal. Different
depths are allowed; two different backing groups are not interchangeable
even when their staged bytes coincide. This checks the reported history, not
physical file identity or VHDX parent metadata.
The expectation identifies the historical enrolled source runtime, not a live
runtime. The expected and staged formats must use the same version and exact
controller IDs and kinds. There is no guessed mapping for custom labels.
A passing expectation comparison still authorizes neither a migration nor a
writer or destination start.

## Generate the destination manifest from an offline source export

`Tools/GenerateMigrationStageManifest.py` accepts a canonical absolute
export directory and the independently supplied SHA-256 of its
`source-layout.json`:

```sh
python3 -B Tools/GenerateMigrationStageManifest.py /absolute/offline/export EXPECTED_LAYOUT_SHA256 > stage.json
```

Write the output **outside** the source export. The layout uses the same
identity and role keys as the destination manifest, but member records have
`SourceFile` (the local leaf) and `File` (the destination leaf), not
`Size` or `Sha256`. The generator checks pinned file identity before and
after hashing and omits all source names from the output. Transfer the
manifest digest over a trusted channel distinct from the staged files.
This step does not make an active source quiescent, prove the layout is
complete, or fence any writer.

## Check Windows destination filenames

For a Windows-bound stage, pass the same optional
`--windows-destination-names` flag to the generator, copier, and verifier.
It rejects reserved Win32 device basenames such as `CON` and `COM1`
regardless of capitalization or extension. It applies only to manifest member
destination names, not to Linux source names or the enclosing directory.
The trusted manifest bytes and hash format are unchanged. Use the flag again
when verifying; a legacy byte-only receipt does not check these names.
A positive result does not validate NTFS path lengths, filesystem support,
VHD parent locators, or destination import eligibility.

See [Windows file naming rules](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file).

## Bound verification work

For large or sparse disks, pass `--max-logical-bytes` with a positive byte
ceiling to the verifier. It refuses an over-budget manifest before opening
any staged member. The count is logical file length, not allocated space.
A successful receipt includes `LogicalBytesVerified`. Without this option
there is no additional operator-imposed byte ceiling.

## Copy into a new private local stage

A non-root operator can materialize the same manifest into a fresh sibling of
the offline export. The common parent must be caller-owned and mode `0700`.
Use trusted local Linux storage and an explicit logical-byte ceiling:

```sh
python3 -B Tools/CopyMigrationStage.py /absolute/private/export new-staging-leaf \
  EXPECTED_LAYOUT_SHA256 EXPECTED_MANIFEST_SHA256 \
  --max-logical-bytes 1073741824 < trusted-stage.json
```

Pin both digests independently. The manifest input is the generator's exact
stdout, including its newline. The command refuses existing destinations,
streams and verifies each pinned source member, and publishes `stage.json`
last without overwriting anything. A completed stage is read-only to its
ordinary operator by default. An interrupted attempt is not resumable: inspect
and discard only the newly created disposable directory, never a previously
existing path. Require a successful command and run the independent verifier
again with the original manifest digest. These are local bytes, not a remote
transfer, storage lease, disk cut or authorization to run the VM.
