# Check completeness of a consolidated acceptance record

The readiness command reads the same operator files described in
[Offline native acceptance result verification](NativeAcceptanceResult.md).
It verifies the files directly, not a previously generated status JSON.

```sh
python Tests/NativeAcceptanceReadiness.py --root <absolute-lab-root> --source-commit <pinned-full-commit>
python Tests/NativeAcceptanceReadiness.Tests.py
```

A missing, skipped, or failed case blocks completeness, even when all other
cases qualify. Older records without the Windows desktop-install and old-worker
coexistence case remain incomplete. The verifier also requires the stopped
checkpoint case; a valid result from either one cannot stand in for the other. There is no subset switch and no skip waiver. Exit 1 means
one or more cases block completeness; exit 2 means the source, manifest or
evidence could not be verified. Exit 0 means **all operator-recorded cases**
are structurally complete on this exact manifest. It does not prove what
happened in a lab, authenticate the operator, or authorize a build, release or
device operation. Review original observations and cleanup separately.
