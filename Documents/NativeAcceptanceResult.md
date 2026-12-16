# Offline native acceptance result verification

After the separately approved, supervised lab session, this ordinary Python tool
can check an operator record against the same scratch preflight used for the
session. It never starts HCS, tests a VM, checks devices, contacts a network,
requests authority, writes evidence, or makes a release decision.

```sh
python Tests/NativeAcceptanceResult.py --root <absolute-lab-root> --source-commit <independently-pinned-full-commit>
python Tests/NativeAcceptanceResult.Tests.py
```

Use the lab root described in [NativeAcceptancePreflight.md](NativeAcceptancePreflight.md).
Record the precise 40-character source commit from outside the receipt. The
verifier independently preflights all listed artifacts again, checks that commit,
and hashes the exact bytes of `acceptance.json` as the prerequisite binding.
Do not rewrite or reformat that file after the run.

Place `acceptance-result.json` in the root. Exact top-level schema fields:
`schema` (integer 1), `source_commit`, `lab_id`, `manifest_sha256`, `operator`
(an ASCII label, not an authenticated identity), `recorded_at` (UTC format
`2026-12-15T16:00:00Z`), and `cases` (object with zero or more named cases).
The case and assertion names are listed in `ASSERTIONS` in the Python source.

- Omit a case to leave it **NOT_RUN**. An absent receipt means all cases are
  NOT_RUN; a malformed or partial measurement record is rejected, not silently
  ignored.
- A skip is exactly `{"skip_reason":"missing-prerequisites"}` or another defined
  reason: `no-operator-approval`, `lab-unavailable`,
  `not-supported-on-pinned-build`, `unsafe-to-proceed`. The missing-prerequisites
  reason must agree with preflight. It cannot be combined with measurements.
- A measured case is exactly `{"assertions":{"<assertion>":"<sha256>", ...}}`,
  listing **every** named assertion for that case. For each assertion, save a
  JSON object at `evidence/<case>/<assertion>.json` with `schema`, `source_commit`,
  `lab_id`, `manifest_sha256`, `case`, `assertion`, `observed` (JSON boolean),
  `measured_at` (UTC seconds), and `measurement` (one short, printable line of
  operator-recorded readback). Use the exact input file digest in the receipt.
  A false observation yields **FAIL**. All true observations yield
  **QUALIFIED**, meaning only that the complete operator record is internally
  consistent. Unsupported cutover must not be attempted for a plan/inspect build.

### Worker continuity at desktop cutover

For the `windows-host-install` assertion `old-worker-identity-retained`,
add `worker_status_sha256` to its assertion record, exactly
`{"before":"<sha256>","after":"<sha256>"}`. Bind the exact JSON bytes in
`evidence/windows-host-install/worker-before.json` and
`evidence/windows-host-install/worker-after.json`. Each has exactly
`schema` (1), `source_commit`, `lab_id`, `manifest_sha256`, `capture`
(`before` or `after`), `captured_at` (UTC seconds) and `response` (the native
`Status` JSON object). Obtain both replies from the intended owned lab worker,
using the before instance to bind the after query, rather than copying a
previous reply. Each capture must be fresh, before the assertion time, and
ordered before/after; use distinct seconds.

A positive receipt requires both replies to report the minted lab VM running
with the same runtime ID, PID, process creation time and generation. A changed
or failed readback cannot qualify even when the operator marks the assertion
true. Keep originals private. The verifier checks their bindings and identity
consistency; it cannot authenticate the process that produced a JSON file or
prove timing or authority from timestamps alone.

The verifier rejects stale or future records (seven-day window), wrong/missing
bindings, unrecognized fields and cases, manually asserted status strings, and
evidence reused under a different assertion. Hardware cases require the lab
reservation from preflight. No hardware identity string is accepted as a new
selector in the result. The verifier does **not** authenticate the operator or
prove the measured observations are true. Content hashes bind bytes; an operator
who can rewrite all records and hashes can manufacture consistent files. Inspect
the original host/guest readback and cleanup logs before accepting a result. Keep
those logs private and separate, and avoid putting sensitive host identifiers in
measurement text. Exit 0 means the report was valid, irrespective of case status.
Exit 2 means the record was refused. Synthetic tests do not qualify a native run.
