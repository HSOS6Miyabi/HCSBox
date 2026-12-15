# Full-plan acceptance coverage (version 1)

The six legacy domain cases are preliminary. Their commands and receipt format
are unchanged. For consolidated coverage use:

    python Tests/NativeRoadmapCoverage.py --root <lab> --source-commit <exact-full-sha>

Place `acceptance-roadmap.json` beside the verified domain receipt. Fields:
`schema` (integer 1), `source_commit`, `lab_id`, `manifest_sha256`,
`domain_receipt_sha256` (exact receipt bytes), `recorded_at` (UTC seconds,
YYYY-MM-DDTHH:MM:SSZ), and `cases`. The required case and checkpoint names are
the `CHECKPOINTS` registry in the command. A measured case has `context`
(UUIDv4 `run_id`, UTC `measured_at`, and for Windows exact `architecture`)
and `checkpoints` (exact names, each with boolean `observed` and short printable
operator `readback`). Windows x64 and ARM64 require distinct matching runs.

A case that could not be attempted uses only `reason`:
`lab-unavailable`, `approval-missing`, `unsafe-to-proceed`, or `not-supported`.
Offline migration planning is separate from live cutover; the latter may be
explicitly recorded BLOCKED_NO_ATTEMPT and remains incomplete. Do not attempt
unsupported cutover to populate a record. VMMS and LCOW are not requirements.

Exit 1 is incomplete, exit 2 is structurally invalid, and exit 0 only means
the unauthenticated full-plan record is complete. The command does not run any
tests or grant authority; inspect original native readback independently.
