# Read-only configuration check

Run from an elevated shell:

```powershell
NanaBox.exe --check-config C:\Example\machine.7b C:\Example\new-report.json
```

This command uses the normal typed configuration parser and serializer, checks a
stable normalized round trip, and reports CPU, memory and device counts. It does
not start a VM, register a service, attach a disk or allocate network resources.
It neither rewrites the input nor emits its complete configuration in the report.

Both paths must be ordinary files on local fixed volumes with trusted ownership,
without reparse points or hard links. The input remains held read-only. The report
must be a separate new `.json` file; existing reports are never overwritten.
Input is bounded to 16 MiB and its outer JSON nesting depth to 64. Parse errors
produce a nonzero exit code and a structured error report when the report path
has been validated; earlier path errors go to standard error.

`Success: true` means typed configuration validation completed. It does not prove
host schema/device availability, disk contents, available capacity or guest
bootability. Unknown configuration properties follow the normal parser's behavior;
this is not a lossless editor or an exhaustive unknown-property lint. Inspect the
reported counts and complete the separate host-admission checks before migration.

Native158 validation passed with a representative valid configuration and an
unsupported-version negative case. An existing report was rejected without
being overwritten. A private version-7 migration draft passed the typed
round-trip check; no host-admission or storage-content check was performed.
