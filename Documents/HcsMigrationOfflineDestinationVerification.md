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
Enter the expected manifest digest obtained independently from the trusted
source; deriving it from the local manifest would not validate provenance.

The verifier pins and hashes the regular files without following symlinks
or opening a device. It returns success only for the manifest it was
given and does not create a manifest or copy, mount, merge, start or
activate anything. It cannot infer that the source provided every actual
disk or parent, validate VHDX parent metadata, prove a final cut, or secure
exclusive write access. The result is not an authorization to migrate.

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
