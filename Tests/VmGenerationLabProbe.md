# VM generation lab probe

Standalone diagnostic only; do not add to Guest Tool, any RPC, or update
admission. No VM/host management is performed by this program. Build with the
Windows SDK when authorized: `cl /nologo /W4 /WX /std:c++17 Tests\VmGenerationLabProbe.cpp`.
`--sample-guest` opens only the documented Windows guest generation device
and issues one polling IOCTL. Its access mask requires read and write rights
even though the only operation is a read. Microsoft documents administrative
or system access for this API; **do not elevate during source/fixture testing**.
No public endpoint or telemetry collects the value.

In a later isolated lab, record the actual host HCS RuntimeId and one guest
sample before the control pause/resume; record both again afterwards. For each
individual native restore path, independently record the host RuntimeId again
and sample after completion (capture repeated post-restore samples separately
if checking settling/latency, never overwrite a failure). Supply these pairs
in chronological order to `--compare-lab`. Each RuntimeId is the independently
observed GUID written in lowercase with hyphens removed, and each generation
is the probe's opaque 32-hex output. Compare requires a stable pause control,
the same RuntimeId on each restore, and pairwise-distinct restore generations
not equal to the baseline. Any unsupported, short, all-zero, ambiguous or
missing sample makes that trial inconclusive, not a pass.

[Microsoft's guest generation identifier documentation](https://learn.microsoft.com/en-us/windows/win32/hyperv_v2/virtual-machine-generation-identifier)
warns a polling sample can be stale. This test observes only the tested build
and restore paths. It does not prove native HCS coverage, bind a host identity
inside the guest, invalidate restored sockets/permits/ledgers, or make a check
atomic with a side effect. Even passing results cannot enable updates.
