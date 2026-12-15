# Delegated cold Start offline evidence

Run the allowlisted portable fixtures, with the candidate source and its ordinary
fixture include directories (Mile.Json and any existing fixture dependencies):

```sh
python3 Tests/DelegatedColdStartOfflineEvidence.py --source /path/to/candidate \
  --include /path/to/fixture/deps --include /path/to/Mile.Json/Source/Native
```

The runner checks source wiring, including all unconditional OFF gates, and
builds and runs six model fixtures in a transient directory. It does not invoke
HCSBox, a service/worker or the configuration or deployment CLI. Keep this
portable JSON separate from a Windows native acceptance result; the report
explicitly does not authorize activation.

Before any separate controlled native acceptance phase, pin the source,
executables, lab identity and expected exact VM registration. Retain evidence
of identity-bound grants, file and parent handle retention, native ACL receipt
write/readback/reuse, denied inputs with no side effects, real Windows create
and boot with synthetic owned media, stop/cleanup and interrupted recovery.
The default candidate remains OFF even if every portable check passes.
