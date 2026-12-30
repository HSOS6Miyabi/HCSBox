# Windows portable CI archive

> Exact ordinary product evidence for source 54356ab (2026-12-30) is in [current handoff](Handoff-20261230.zh-CN.md): host functional artifact 18164037099 and portable 18163936420 have different sizes/digests/test scope. The latter was exercised for standard-user Help only; neither is a formal release or native acceptance.

Development-lane GitHub Actions can assemble the ordinary Windows x64 and ARM64
builds into a portable ZIP without installing WinFsp. The assembly uses the 9P
client linked against the extracted pinned SDK, not a running driver. The
portable archive contains no result for a live mount, guest or hardware test.

The ZIP name begins with `HCSBox_CI_Not_Live_Accepted_` and contains
`CI-NOT-LIVE-ACCEPTED.txt` with the producing commit. A read-only CI check
inspects that marker and compares the two clients’ PE machine headers and
exact bytes against their compile-only artifacts. It also checks the two
extensionless Linux 9P helpers and their ELF architectures before upload
as `HCSBox-Portable-CI-Not-Release`. Do not promote it to a release or use
it as evidence of native acceptance. The working assembly directory is
isolated from the normal packaging output.
