# Implementation and acceptance status

> **2026-12-30 基线更新：** [当前维护交接与踩坑手册](Handoff-20261230.zh-CN.md) 记录 54356ab 精确 Build 52558978388 9/9、hosted Help7、普通私有父控制台产品验证及编译耗时；未实际验收真实 VM、设备、授权和安装，不将 CI 包作为正式发行。下文历史记录仍以原提交和场景为准。

## Unreleased continuation based on e6af991

The [continuation ledger](ContinuationAcceptance.zh-CN.md) separates source changes, fixture results and remaining live acceptance. See [Guest Tool maintenance](GuestToolMaintenance.md), [Windows setup checks](WindowsGuestSetupAcceptance.md) and [managed serial access](ManagedSerialConsole.md). The historical entries below are not evidence for this patch.

## Handoff baseline · 2026-12-15

Start with the [maintenance backlog and acceptance steps](MaintainerHandoff.zh-CN.md) and [release notes](ReleaseNotes.md). The entries below are historical observations, sometimes in reverse order. “Current” and “pending” describe their original build.

| Scope | Evidence | Still open |
|---|---|---|
| Native277, 1d9de878 | Six published assets verified. An installed Linux x64 guest received the matching package via serial bootstrap. Service configuration remained byte-identical. Desktop and managed service upgraded, normal shutdown and restart completed, the guest executable hash matched, HTTPS returned 200 and a live IPv4 query succeeded over VSOCK. | No VSOCK self-upgrade or uninstall demonstrated. The tested minimal systemd guest lacks systemd-run. No external network or GPU workload retest in this cycle. |
| Serial forwarding | Two ordinary clients used an elevated isolated broker. Windows Terminal launched. On a live system, an exclusive legacy reader caused waiting. Moving it to the forwarded pipe restored shared output. | Broker lifetime still follows the connection window. Test unattended ownership and discovery before promising always-on logging. |
| Management UI | Unavailable status with disabled buttons was observed while the guest was reachable. Elevated launch was used as a workaround. | Capture the failing discovery HRESULT and verify both privilege levels. |
| Source after preview | 46dbda6 added eight sample images. Seven further commits through 7801744 updated host DHCP, localization and CI. [Build Binaries](https://github.com/HSOS6Miyabi/HCSBox/actions/runs/49238334064) passed. | Separate workflows, real hardware and failure recovery require their own evidence. |

## Workspace power and connection controls (2026-12-10)

Native258 separates the accented Connect action from a single power action that switches between Start and Stop. Double-tapping a list item connects only; it does not start a stopped VM. In-flight management requests retain their launch debounce until actual RPC completion and a fresh successful inventory refresh. Failed startup messages are displayed, and internal build diagnostics are removed from normal cards. The incremental build, new resource pairs and 24-file deployment package passed scoped checks. Actual new GUI actions have not been exercised against a guest; installation is awaiting Windows elevation confirmation. A reported startup failure was independently traced to network-adapter initialization, which is not claimed fixed by the UI changes.

## Home-user filesystem permissions (2026-12-10)

Local runtime/checkpoint catalogs, storage ancestors and artifact files no longer reject a directory merely because Explorer added the current user's ACE, ownership is local-user based, or ACL inheritance is enabled. Windows still enforces the actual operation's access rights. Object identity, disk-chain consistency and guest-to-host/VM access boundaries remain separate. The welcome-page wordmark is corrected to HCSBOX. A conventional desktop installer now places the application under Program Files\HCSBox with Users read/execute access, Start Menu/desktop shortcuts and an uninstall entry; it retains VM data and runtime service registrations.

These changes address a reported real startup failure. Native256 built successfully and the focused actual-Win32 local-ACL regression passed 19 checks, including explicit and inherited current-user ACEs. Its 24-component deployment package passed manifest verification and was installed to the desktop application and stopped runtime service. No guest was started by deployment; earlier passed suites were not rerun. Native257 localization fixes cover welcome container buttons, container dialogs, 13 HCN controls, nine console context keys and GPU deployment target labels. Its final incremental build and 24-file package verification passed, including matching en/zh resources and placeholders. The desktop application was updated successfully; the running Native256 runtime service retained the same PID and executable path. These are build/resource and installation checks, not a claim of exhaustive visual or hardware acceptance.

## Native255 build follow-up (2026-12-09)

The official incremental host build at source revision 0b5e1ed completed successfully in 167147 ms without Clean. Its 22 raw package payloads match their manifest and all 588 production input pins match the frozen source snapshot. Host EXE SHA256: B80A46812140762BF132A9529CAC2C54CD22A2351DEDBBAC0D4AB29179267A6E. Official packaged frontend SHA256: 616F406AFDAF67744ABC6EF4F0A89F360BA8EE6E3B8BC5441DCC8E9D4B7955F0, matching its content-addressed standalone build record. The native UNC regression executable has identical source inputs but a different build fingerprint; its scoped results are reused, not represented as a rerun of the final binary. The separate Windows filesystem server SHA256 is BBE697B2F8BF1CA0B25A1DAD1E8DD4588326F16377B37C7FF0E2F454F69A4454.

Native255 is a candidate, not an automatic upgrade of existing running deployments. Installed desktop SessionAgent/COM/broker/Hyper-V socket acceptance remains outstanding. No existing guest deployment was changed by this build. Earlier passed functional checks were not rerun.
## Native UNC component fixes (2026-12-09)

An isolated native WinFsp UNC fixture passed read-only access, basic writable access, Unicode names, rename and access checks. New failures found afterward were verified separately: truncation now tolerates reasserting the existing rounded allocation after EOF shrinks; it still rejects actual allocation growth. The targeted truncation check passed.

Empty-directory deletion now acquires a directory handle relative to the confined export parent, then compares its full volume and 128-bit file identity with the original pinned object before marking that handle for deletion. A stale or mismatched location is refused. Both targeted directory unit checks and the minimal native UNC mkdir/rmdir regression passed; the backing directory disappeared immediately and remained absent after client/server exit.

The isolated fixture uses a random private test server prefix and explicit loopback mode. It does not register a production namespace or establish acceptance of the installed SessionAgent, COM broker or Hyper-V socket chain. Previously passed checks were reused rather than rerun. Bounded callback tracing is opt-in and omits paths and file contents.
## Current delivery scope (2026-12-09)

The product's public UI name is HCSBox; internal namespaces, executable and service identifiers remain compatible. Linux dynamic-memory live configuration acceptance and default-disabled WSL-style guest DropCache with UI settings have passed their scoped native checks. Exhaustive HCS/HCN feature coverage is no longer a delivery goal. Unfinished advanced work remains explicitly labeled rather than being deleted or advertised as complete.

Native250 passed the real Linux fixed-`MemTotal` reclaim/reinflation path. A later live configuration save exposed the V1 virtual-disk metadata-open limitation on in-use disks; a read-only native probe verified the V2 information-only, `ACCESS_NONE` open for all disks. Native251 applied the namespace-scope reader correction and continued automatic reclaim. Its live-save check then found the separate `QueryCheckpointDisk` reader still used V1. That reader is now corrected in source as well. Native252 Linux deployment acceptance passed: a guarded live minimum increase reached 7680 MiB, restoring 4096 MiB succeeded, and automatic reclaim resumed. The same runtime identity was preserved. Guest disk volumes, RAID state, routing and HTTP health passed; GPU device enumeration passed without a compute workload.

Guest DropCache core/RPC, installation opt-in, configuration/UI and host lifecycle integration are implemented and isolated native acceptance passed. Existing deployments require a matching Guest Tool upgrade and explicit opt-in; the new package does not enable cache reclaim automatically. Focused Windows/Linux compilation, opt-in parsing and actual RPC checks passed. The six-versus-seven-field host reply parser defect was corrected and all 51 direct parser checks pass. The disposable diskless, networkless Linux fixture passed: default Disabled; authenticated enable; successful kernel cache write after 120 idle seconds; no repeat through 130 additional idle seconds; confirmed disable; rearm and a second reclaim after a fresh idle window; final confirmed disable. Its worker and serial capture processes exited after cleanup. The fixture lacks graceful shutdown integration, so its normal shutdown request was rejected and its own instance was force-powered off. This does not establish lease-expiry timing or every platform/lifecycle combination. The zero-delta CPU rule and recovery after a failed post-drop counter read match current WSL behavior; initial static-review defect claims for these cases and the need for extra Linux capabilities were withdrawn after source verification.


Native252 builds successfully and all 588 production input pins and 22 host payload checksums match. Its combined candidate contains 24 payloads (ZIP SHA256 `9D1B37DB0BE078C6CC1A5301FA19B8B3E265E64A78858BC468A2CFCB2E5DCD67`). The corrected information-only disk readers are included; final live policy acceptance passed. Cache support is compiled with the default disabled. Portable Linux guest packages for `be304e488b083233c53107656918f4b43c68e166` passed the package workflow, architecture, static linkage and payload checksum verification; isolated native cache acceptance passed.

The desktop guest-filesystem session agent also had a separate COM startup defect: its absolute security descriptor omitted owner and group. These are now copied from the existing descriptor without changing its access list. A standalone native reproduction returned `E_INVALIDARG` for the old descriptor and `S_OK` for the corrected descriptor in separate ordinary-user processes. The actual corrected session-agent executable also builds without compiler warnings. Full session-agent integration is not established by the API test or compilation.
Native253 cold checkpoint validation passed three creates and restore with disk marker readback, then failed internal-node deletion with `ERROR_SHARING_VIOLATION`. Its operation journal and isolated test service were retained. The consolidation target's writable flush handle remained open during V2 read-only metadata readback. The current correction closes that flush handle after successful flush, retaining the separate replacement pin and all source guards. Native254 build and recovery acceptance passed. Recovery resumed the retained journal, kept its old unacknowledged partial output, published a fresh complete output, advanced the catalog from revision 4 to 5, retained A/C with B removed, and passed all eight active/descendant sector readbacks. The pending journal is gone and the unique test service was removed. No test VM started. Native253 remains unaccepted for this deletion path.

## Historical HCSBox candidate Native254

The x64 host package has 24 verified payloads. Host EXE SHA256 is 051A92644EE79ACC84FD6A6E31162D75F32BC0FAB3CAF06EE9C286C4CDD31755; host ZIP SHA256 is 2E9E2D9D008D907C46C6220546037D5BA05E7BF3D0E87FACCEEC15380F9A7B3F. All application input pins match the build snapshot; the later acceptance-ledger update is documentation-only drift. The UI PRI is byte-identical to the previously inspected Native253 HCSBox English/Chinese resource artifact, and the final PE reports HCSBox product metadata. These are compiled-artifact checks, not a visual UI acceptance.

The candidate includes the corrected desktop session agent and separate current Windows Guest Tool archive (E69EB0D1458759A35A353C19569FF7FBE36B3F93B5058CDE6E015966C42B03E1). Windows cache reclaim is unsupported; DropCache is a Linux feature. Portable amd64/arm64 Linux guest artifacts retain the verified be304e4 package provenance. Earlier isolated cache and owned-window lifecycle evidence applies to unchanged source paths; the corrected consolidation path additionally passed native journal recovery and disk readback.
## Practical release limits

- The public UI now uses HCSBox. Technical compatibility identifiers, services, package identity and existing paths keep their original names. The branded Native253 build passed compilation and package verification. Its no-VM checkpoint window fixture passed ten close-during-read cycles, each returning from the read before the manager completed while its owner remained alive; the fixture exited successfully. This verifies owned-window lifecycle, not a VM checkpoint transaction.
- Running checkpoints remain capability-gated. GPU state capture, live multi-disk pivot failure recovery and checkpoint child placement across volumes are not fully accepted; cross-volume child placement is unfinished. Do not advertise arbitrary running GPU workloads as checkpointable.
- The older-host native NIC policy reconnect probe returned `0xC0370105`. This path is not accepted on that host. VMQ/IPsec offloads, DDA, physical-drive attachment and multi-uplink SET need suitable hardware; mapping or mock checks do not establish hardware acceptance.
- Guided transparent/external-DHCP HCN creation remains unfinished pending uplink identity and host-network recovery support. This is outside the current practical delivery scope.
- The corrected guest-filesystem desktop agent has compilation and native COM API evidence. Existing installations require an explicit upgrade. These results do not establish end-to-end UNC acceptance for an already installed agent.
## Native HCS dynamic memory (isolated Linux acceptance passed, 2026-12-09)

Historical isolated acceptance baseline: Native247 and current Guest Tool source implement demand-driven adjustment, live policy changes, bounded native-operation/readback handling, state display, and epoch/lifecycle fencing. GPU-PV is not rejected categorically. `AllowMemoryOvercommit` remains separate from automatic memory sizing.

Policy tests pass 50 checks, configuration tests pass 27 checks, and Windows telemetry passes 4 checks. Linux parsing tests pass; this machine's WSL1 environment does not expose live `MemAvailable` or a memory-hotplug block-size file, so those live WSL1 observations are explicitly unsupported. Portable amd64 and arm64 guest packages for source commit `209fbfbb` are checksum-verified and statically linked.

Native pressure tests exposed allocator consistency failures in the earlier dynamic path: both GPU and non-GPU experimental runs failed allocator consistency during release, while the same workload passed at static 640 MiB. Native247 queries guest memory-block granularity and adds whole blocks beyond the verified backing range; reinflation/reclamation within that range remains 2 MiB-aligned. The corrected isolated Linux VM with GPU Mirror completed the same allocation/free workload without allocator failure: assigned memory moved from 512 to 384 MiB, grew to 640 MiB under pressure, then returned through 512 to 384 MiB after release. Pause suspended adjustments at 384 MiB; resume restored Active. Revision-fenced disable/enable reloads preserved the same runtime and generation, and disabled assignment stayed fixed in native readback. The disposable instance was terminated after these checks. This verifies GPU-PV coexistence with a CPU memory workload, not GPU compute workload behavior or a full Windows guest acceptance. Earlier experimental Native246 packages are not accepted releases. No formal VM or installed Guest Tool has been updated.

## Historical implementation evidence

Updated 2026-12-09. This is a handoff ledger, not a declaration that every
HCS/HCN capability or production workload has passed acceptance.

## Retained build provenance (2026-12-09)

Native247 is an earlier retained combined candidate: 24 payload hashes and all 25 ZIP entries verified. Its host EXE SHA256 is `64DDC53E68BDDAF6C1868213F77029BC8F015C8738158110B77B151AA3546FD9`; combined ZIP SHA256 is `5D7D01F54A367E5751CDAEFD94C705A38571774F9746DA2B3C7173029C5981B6`. The freshly compiled Windows GuestTool is packaged separately; portable Linux amd64/arm64 packages use source commit `209fbfbb1d6611baa6e427a6afdbd5812ebb0121`. The isolated dynamic-memory acceptance above does not supersede outstanding GUI or unrelated feature acceptance. Historical build entries below are provenance, not current release recommendations.

Superseded Native241 through Native246 build directories and combined candidates were sent to the Recycle Bin after verifying Native247 acceptance and release hashes. Text receipts and source evidence were retained. No deployed runtime or production guest was replaced. Other feature development remains deferred at the user's request.

### Historical Native240 baseline

Native240 is the latest retained combined candidate: 24 payloads, all staged
payload hashes and all 25 ZIP entries verified. Its ZIP SHA256 is
`890B5C107C83B66D316A8FC205611A0408F252FD3D7FDDF29A00487B6664EFB6`.
The host EXE SHA256 is
`9E4ACFB5CAEB1CA40BFC8349C9E3DB4697385887A41491F89992082D03CCE4AE`.
It includes the newly rebuilt namespace provider, rather than an older provider
copied from a previous release. Build provenance records the production inputs
separately from later source changes. This candidate has not been deployed or
accepted as a fix for the observed UI crash.

Native231 through Native236, Native238/239, and superseded combined candidates were sent to
the Recycle Bin after retaining their build receipts and logs. Their entries
below are historical evidence, not available deployment packages. Superseded
Linux packages and disposable test compilation outputs were also recycled.
Unmerged source, current deployed software and incremental build dependencies
were preserved. Cleanup confirmed no remaining test runtime service or test VM;
the production runtime and WSL remained running, and DSM returned HTTP 200.

Native236 compiled the owner-dialog, callback-retirement and helper-cache batch
successfully in 572 seconds; 22 host payloads and 575 production input pins
matched their receipts. The first standalone cache check rebuilt all components:
its process omitted the Go PATH setup used by the host build, while PATH is an
input to the conservative compiler fingerprint. That run is retained as a miss,
not a speedup witness. With the host's exact environment restored, a separate
17.837-second check reported verified frontend/session hits, ran no MIDL/C++
compilation, and copied helper bytes matching the package manifest exactly.
This verifies helper reuse, not an end-to-end application build speedup. Neither
this build nor source review establishes successful Windows GUI acceptance.

## Native238 and guest process reattachment (2026-12-09)

Native238 compiled successfully in 260.727 seconds after restoring the header
encoding. All 22 host payloads matched the manifest and the PDB was retained.
The 577-input comparison found no application-code drift; only this ledger
changed during the build. Its EXE SHA256 is
`7FD7687612F2915153581D925EF1729A09744E5B702969996AB94C7669B6ACE7`.
It contains the dispatcher and GuestFS fixes, but GUI acceptance remains pending.

A subsequent source change adds explicit process reattachment to the shared
HCS process manager. It verifies runtime, PID and creation timestamp around
opening the process and retains the same handle for later controls. Attached
sessions are control-only: query, signal, terminate and release are available;
original console and stdio are not recreated. The UI requires an explicit
inventory selection and confirmation. Process action results use weak-state
dispatcher completion. This change is not in Native238; focused tests, the next
host build and compatible native guest acceptance remain separate requirements.

Native239 subsequently compiled the process-attachment change in 394.100 seconds.
All 22 host payloads and the PDB were verified, with no application-input drift
among 578 pinned inputs. Its combined 24-payload candidate and all 25 ZIP entries
were verified; the superseded Native238 candidate was sent to the Recycle Bin
after retaining receipts. Neither compatible native process control nor GUI
acceptance is implied by these build results.

## Remaining GUI fixes after acebdd8 (2026-12-09)

The next CI run found the network mock lacked current NIC inspection, leaving
MAC controls correctly disabled. The mock now returns current state and revision,
normalizes MAC separators like the real backend, and the fixture explicitly
selects Static mode before editing. Separately, the disk dialog was visible but
blank while a nested loop ran inside a dispatcher callback. Owned Create/Resize
dialogs now return to the regular message loop and retain their page until the
exact child is destroyed; owner restoration checks its original identity.
These changes are undergoing targeted checks and Native240 compilation. Actual
GUI acceptance remains pending.

Native240 compiled these GUI fixes in 214.525 seconds. Its 22 host payloads,
PDB, 24-payload combined candidate and all 25 ZIP entries passed hash checks.
Among 579 pinned inputs there was no application-input drift. The prior
Native239 candidate was recycled after retaining receipts. The new build does
not prove actual XAML rendering or automation success.

## Helper cache dependency closure follow-up (2026-12-09)

Successive builds exposed that the common fingerprint hashed unrelated native
UI headers, invalidating every helper component. The source now tracks each
component's literal includes and MIDL imports separately, checks possible
shadowing inputs, and preserves the complete external compiler/SDK/library and
environment fingerprints. The tokenizer handles raw strings and comments;
unprovable include syntax disables caching. Focused closure checks and a fresh
cold/warm helper run are pending. The earlier Native236 warm result applies to
the prior implementation and does not validate this change.

## Source-scoped XAML quit policy (2026-12-09)

The b1d9987 CI screenshots establish that Create now renders and displays its
inline validation. After closing that child, the Welcome process still exited
with code zero before Resize could start. The Mile.Xaml backend posts a
thread-wide quit for a destroyed top-level content window; queue peeking cannot
reliably attribute a deferred quit to that child.

The project now compiles the pinned backend through a wrapper that redirects
only its quit call. A thread-local scoped policy suppresses that vendor zero
quit during verified same-thread owned-window destruction. Root destruction
resets the scope, and application Win32 quit calls are untouched. The project
item query verified one wrapper and zero original backend compilation items.
Eight headless groups compiled the actual policy and WM_DESTROY branch,
including genuine zero quit, nested root teardown and thread isolation. Actual
GUI acceptance and Native241 compilation remain pending. The Settings fixture
also now scrolls the virtualized navigation tree to locate offscreen rows.

The closure cache's first functional cold/warm runs passed with identical helper
bytes and no warm MIDL/C++ compilation. However, warm time was 69.615 seconds
because dependency analysis remained expensive. A subsequent lookup change
replaces inner PowerShell filesystem dispatch with equivalent .NET calls. Its
new timing and unchanged-warm behavior are being measured; no speedup is claimed.

## Native237 compilation result (2026-12-09)

Native237 stopped with a compilation failure after 543 seconds. The modified
HostNatDhcpView header had lost its UTF-8 BOM, so the host compiler interpreted
its Unicode strings using code page 936 and emitted C4819/C2001. The encoding
has been restored byte-for-byte except for its encoding marker before the
next incremental build. Native236 remains the
latest terminal successful combined candidate; Native237 is not deployable.

## Current GUI acceptance failure (2026-12-09)

The c05b3e8 Windows CI run completed with failures despite successful schema,
production-helper and separate guest-tool workflows. The settings fixture waited
for a confirmation during a read-only Route deletion, whose frontend requires
an inspected managed-route snapshot before displaying that confirmation. The
fixture is being corrected to check this preflight result directly. Separately,
the welcome disk-creation sequence still terminated with 0xC0000602; the new
ProcDump diagnostic artifact resolves the stowed failure to HRESULT
0x80010100 in HostNatDhcpView::Run at its apartment return, followed by an
unguarded second apartment return in the error path. Dispatcher-based UI
completion now replaces both apartment returns, guards view lifetime, and
contains callback errors. The welcome Start/RefreshConfiguration/Stop actions
also queue weak-page UI completions; worker threads signal an atomic completion
token while the launch-admission vector remains UI-thread-owned. Targeted
checks passed: 21 launch-admission cases, 11 NAT/DHCP source-contract checks,
20 compile-only lifecycle checks, and the corrected settings fixture parsed
successfully. A new host build and actual GUI acceptance remain pending.
Neither the owner-apartment
change nor Native236 is accepted as a fix for this crash yet.

## Guest filesystem reconnect retirement race (2026-12-09)

The network provider now observes a completed old bootstrap until its instance
retires, rather than immediately failing the first new WNet connection. Within
the existing initialization deadline it revalidates the live grant and protected
profile before attempting one start. A concurrent-start result is accepted only
for the explicit already-exists result with an observable matching instance;
readiness and live authorization are checked again before returning success.
Directory enumeration discards partial buffers and routes disconnected transport
errors through the existing callback status translation. File I/O is not replayed.
Focused frontend/provider compilation succeeded in 24.723 seconds with the
two changed source pins unchanged. An extracted production-loop fixture passed
retirement, concurrent-start, changed-authority, second-disappearance and timeout
cases. A real native callback against a loopback 9P server returned device-not-
connected with an empty directory result after transport loss. These checks do
not establish acceptance for a real kernel-mounted reconnect
or production guest. The acebdd8 Windows 9P WinFsp CI workflow also completed
successfully with the integrated native callback regression.

## Current GPU diagnostic integration (2026-12-08)

Linux live library inspection now reports a bounded static transitive ELF
dependency graph and a non-opening observation of `/dev/dxg`. It preserves
protected-copy and managed-mount deployment modes. Static candidate closure is
explicitly separate from loader/ABI compatibility and executed GPU proof.
The injected-observer C++ fixture is included in GuestTool CI. Both portable
Linux package architectures and the separate Intel diagnostic compiled from
`bd2fb837`; downloaded manifests and checksums matched. GuestTool CI on Windows
and Ubuntu passed after the fixture trailer correction in `4c7b59df`.
Native guest inspection and GPU execution remain separate validation work.
Its local native run passed 40 checks, including transitive missing edges,
record/request bounds, cycles, incompatible candidates and null observations.
These synthetic observations do not qualify actual mount trust or GPU execution.

The separate typed Intel D3D12 probe records selected adapter properties and
null-output capability preflight before actual device creation. Its workflow
compiles on diagnostic changes without running GPU operations. These added
observations have not been collected on hardware. Intel device creation and
WSL teardown remain unresolved; NVIDIA's earlier result does not prove Intel.

## Production journal recovery after confirmed thaw (2026-12-08)

The original checkpoint owner can now persist a receipt after native save,
continuation startup, authenticated guest thaw and catalog publication have
all been confirmed. The receipt binds the operation, exact configuration and
distinct continuation epoch without storing guest thaw credentials. If the
host then exits before journal retirement, explicit reconciliation can finish
metadata bookkeeping once scoped HCS absence and VM ownership are confirmed.
It does not start the VM, create a checkpoint or discard saved RAM/disk data.

Source review confirmed the receipt phase is reachable from normal successful
capture and accepted by the existing journal reader. Focused fixtures and the
application build remain pending. Loss during native save, an unknown save
result, or unconfirmed thaw still requires retaining the recovery fence and
all referenced artifacts; this change does not recover those branches.

The focused recovery fixture found that an empty authorized continuation string
was accepted by the inspection predicate, although execution later refused it.
The predicate now requires a nonempty string; the focused fixture rerun passed
59 checks with source hashes unchanged before and after compilation. Native232
compiled the preceding snapshot successfully in 268 seconds,
with 22 package entries verified and 549 production input pins unchanged. Its
receipt records that it predates this final predicate correction, so it is a
build witness rather than the final corrected candidate.

## Isolated WinFsp writable mount witness (2026-12-08)

The Native231 filesystem host passed the positive writable integration path
against a temporary local in-memory 9P server through a real WinFsp directory
mount. The run covered UTF-8 paths, writes, random reads, flush, truncation,
readback, rename, deletion and normal unmount. The fixture did not exercise a
guest VM, broker authentication, UNC discovery or opened-object deletion
negotiation. Existing formal guest mounts were not involved. This is mounted
loopback evidence for that host snapshot, separate from callback-only fixtures.

## HCN manager event refresh (2026-12-08)

The HCN manager now subscribes while its page is loaded and active. Recognized
service notifications invalidate its inventory; a debounced background read
updates the resource picker without overwriting editor drafts or inspection
results. Surviving resource selections retain their identity. Weak references,
subscription generations and inventory revisions discard stale results after
navigation, commands or window closure. Callback tokens are removed before
unregistration, including when unregistration fails. Missing callback exports
leave manual refresh available. This does not promise notifications for every
policy or resource change. Focused lifecycle review found no stale callback or
editor-overwrite gap. Native233 compiled this integration in 325 seconds with
22 manifest entries verified and 550 production inputs unchanged. Resource
validation found four status keys missing from both RESW files; those are now
added; the resource recheck passed 1,229 bilingual keys and 757 XAML bindings.
Native233 predates that resource fix.

The guided network form additionally offers ICS or NAT creation. NAT reuses
the IPv4 subnet/gateway validator; optional MAC pool bounds must both be valid
unicast addresses in ascending order within the same first octet. Transparent
creation and external DHCP remain unavailable in this guided path pending
explicit uplink identity binding and HCN-specific host-network recovery.
No host network was created to validate this source change.

## Owned-dialog CI follow-up (2026-12-08)

Earlier Windows UI runs lost the resize dialog during owned-window capture;
one run reported a stowed exception. The exact failing XAML callback remains
unconfirmed. The capture-only retry now avoids forcing nonclient frame
recalculation and checks the same process, thread and owner before changing or
restoring its temporary taskbar style. Disk Browse is scoped to the original
dialog HWND, and window loss is reported directly. Existing required screenshots,
nonblack pixel checks, Browse, invalid-input and Cancel checks remain in place.
The welcome fixture also checks that the removed About entry stays absent.
PowerShell parsing and call-contract review passed, including the final About
fixture update; native compilation and Windows UI acceptance remain pending.

Subsequent CI still reported a stowed exception. Its trace ended after the
Create page was released and before its dedicated thread's forced termination;
no Resize launch or dump was recorded. This does not identify the failing
callback. For a live Mile XAML owner on the current thread, disk dialogs now
queue asynchronously on that owner's dispatcher and use a child-identity-scoped
message pump. They reuse the initialized apartment and do not force-terminate
the owner thread. Completion also signals when the queued action is canceled.
Standalone/non-XAML owners retain the prior isolated-thread compatibility path.
Signed ProcDump monitoring now covers both welcome-process launches in CI, with
matching binaries/symbols and scoped Windows error events on failure. Native
compilation and GUI acceptance of this change remain pending.
The actual child `WM_DESTROY` branch passed six MSVC-compiled checks with fake
Win32 calls, including preservation of prior/owner quit messages and unchanged
cross-thread/standalone behavior. The fixture creates no windows and is now in
CI; its artifacts are retained rather than permanently deleted.

## Helper build cache refinement (2026-12-08)

RPC, WinFsp frontend and session helper outputs now have separate content-keyed
cache entries. Shared compiler/SDK input hashing is reused within each snapshot;
payload hashes are checked before reuse and changed inputs prevent publication.
Unknown input closures fall back to compilation. Successful scratch cleanup
requests the Recycle Bin after validating its exact path; failed builds or
unavailable recycling retain scratch with a warning. No permanent-delete
fallback is requested. Six build scripts passed parsing and input-closure
review. Native236 compiled successfully, and its matching-environment helper
check verified cache hits with identical payload hashes in 17.837 seconds,
compared with the earlier 58.857-second cold helper invocation. These timings
cover the standalone helper command only.

## Typed network DNS and NAT readback (2026-12-08)

The guided ICS/NAT network form now offers opt-in DNS domain, ordered search
suffixes and IPv4 server lists without requiring JSON. Empty fields are omitted;
ASCII/Punycode DNS labels and server addresses use the typed validator. This
sets the created network's `Dns` object and does not change host DNS settings.
Advanced DNS options and IPv6 servers remain outside the guided form.

HCN query replies now normalize an absent network `Type` to enum-zero `NAT`,
matching Microsoft's hcsshim implementation. Explicit values are preserved;
creation requests and ownership validation retain their existing requirements.
The focused pure-model fixture passed 76 checks plus 19 production wiring
checks. Resource validation passed 1,235 bilingual keys and 762 XAML bindings.
The model fixture is included in CI after dependency restore. Application build
and native network acceptance remain separate; no network was created here.

## Mirrored-network callback retirement (2026-12-08)

HCN and IP Helper subscriptions now use separate, nonreused opaque tokens
instead of direct instance pointers. Teardown revokes each token before calling
native cancellation outside callback and instance locks. Already entered
callbacks finish before revocation; late callbacks cannot resolve the retired
owner. Partial subscription failures use the same cleanup path. Cancellation
failures retain their actual HRESULT/Win32 diagnostics rather than implying
native cancellation succeeded. Focused lock/lifetime review found no gap;
compilation of this change and native callback acceptance remain pending.
This is not a confirmed explanation for the earlier dialog crash.

## Build and integration baseline

The local Native200 coherent-package build completed successfully (exit 0,
395180 ms). All 19 manifest entries matched size and SHA256; 146 application
source pins matched the captured and current tree. The application SHA256 is
`2EFC08B7D42BAB2B7E453A480A3154C5FE656BEEFC083D10D9C5CA79D992F65B`.
Its base is 206cf6f plus the frozen dirty application snapshot. This is a
candidate-build witness, not a tagged release, installation receipt or native
workload acceptance. The 33 Docs/Tests pins are separate; one test runner changed
during the build and is recorded independently. CI inputs did not drift.
Private deployment paths and guest identities remain outside this repository.

Native198 and Native199 failed compilation and produced no package. Their
reported errors were corrected before Native200. Historical Native197 success
remains evidence only for its own snapshot.
Native201 then compiled the checkpoint node-content template and bounded modal
layout; 19 package files matched their manifests. Its start-time witness covers
five changed application inputs, with a separately labelled after-start tracked
snapshot. Actual screenshots confirm readable node labels and hierarchy; the
full scroll/action/cancel GUI flow remains incomplete.

Native203 is the current successful integration candidate (exit 0, 278633 ms),
after correcting Native202's HCN task-memory wrapper compile failure. Its 19
package files matched size and SHA256. The application SHA256 is
`5D0D762E7F69462B6116E8DD0D9F7B535A3AFD67177D0B1840DE691355DBAF56`.
The start-time source snapshot records the 2b817df base, tracked-source metadata
and 43 changed entries in the snapshot's ApplicationOrOther category; those
entries did not drift. That mixed category is not a count of production compile
inputs. This is build evidence, not native acceptance of the new container/network
operations.

Commit e849c2c5 publishes the Native203 container/network and read-only Plan9
query integration, its focused tests and CI runners. Native204 produced no package:
the test-only welcome-page disk-dialog entry lacked the complete WinRT dispatcher
header. That include is corrected in the next candidate. The candidate also fixes
post-login console reconnect after transient transport loss while retaining
explicit disconnect, shutdown and replaced-session exclusions. Its pure policy
fixture passed 16 cases; application compilation and actual console recovery
remain separate acceptance gates.

Native205 completed successfully (exit 0, 246662 ms). All 19 package entries
matched size and SHA256. NanaBox.exe SHA256 is
`C92080A32EACB20BFAF3FD74EC6B59BD6E0A45AE42C428E91BCAA9C62AEDBCD9`.
The preserved PDB matches the executable's RSDS GUID and age. Its 34 production
source pins include two project-list files; those two were updated after build
completion only to list the already-compiled reconnect header. The other 32
production pins remain unchanged. This package supports the next welcome-dialog
crash investigation; that investigation and real console recovery are not yet
accepted.
Native209 compiled successfully (exit 0, 237500 ms): all 19 package entries and
two changed production inputs matched their recorded hashes. Executable SHA256:
`4C93F8E1151354870999ED754EEDCA3BEADE17669FE1EFDCAC13592BAE19BCD3`.
Actual WGC screenshots verified current-leaf selection, the complete confirmation
and Cancel returning to an idle/enabled manager, without native checkpoint calls.
The preceding manager/refresh/scroll captures belong to Native208. Its recorded
Refresh failure means they do not prove a successful full sequence; Native209
only verified the separate after-scroll selection/confirmation/Cancel segment.
A complete single-run mock sequence and real backend operations remain pending.
The single-selection container was
visibly highlighted and selected even though its SelectedNodes diagnostic vector
reported zero. Native209 also adds bounded test-only secondary-thread stage logs
for the still-unexplained CI welcome-dialog exception; that exception is not
claimed fixed by local dialog success.

Native213 compiled and packaged successfully: all 21 package entries and 38
production application input pins matched. Executable SHA256 is
`1312AE959F4DA5CC1F175E017E9AF7168402D7516A5ED17B8016F8268C4F2C62`.
Three headers subsequently received whitespace-only cleanup; all nonblank source
lines were retained. The current tree differs from the Native213 snapshot hashes
for those three inputs only; the other 35 production input pins still match. The
external receipts are `Native213-configuration-whitespace-normalized.json` and
`Native213-extra-EOF-normalized.json`. Native214 is expected to compile the
normalized source.
This build integrates combined container mappings, registry/device options,
existing caller-owned pipe enrollment, lost-host save recovery fences, and the
Hosted explicit-device forwarding/tool-share lifecycle. The packaged x64 device
probe and its five-field metadata were verified. Separate x64 and ARM64 probe
builds also passed; this is not native device-assignment acceptance.

Unknown device-add, device-remove or guest-probe outcomes retain pending journals
and references rather than replaying the operation. The forwarding plan's fake
effects seam passed, while real helper-process and hardware acceptance remain
pending. Disk dialogs now release their pages on the owning thread and isolate
background completion by window-lifetime tokens. Full UI and native checkpoint
acceptance remain separate requirements; the later terminal-quit hardening is
not part of the Native213 package.
The attempted complete checkpoint UI flow failed at CurrentLeaf registration
with `0x80070001` before reaching the backend; the mock sequence was stopped.
This is an observed UI failure, not evidence of a backend checkpoint call.

Native216 produced a linked x64 application executable from its captured
70-input integration snapshot (SHA256
`BAC822799B95491A12DCE994DF645A6252299D012E42F93ABD38AC73B30FA4AE`), but the
full build/package failed during OCI license collection because the `cel.dev/expr
v0.16.2` archive checksum was absent from the committed `OciLayerImport/go.sum`.
No complete package was produced. This is historical Native216 failure evidence,
not a current release gate: the user subsequently canceled all license-check and
download gates, and the license-check path was removed from main. Existing license
notices remain. Native216 is not a build witness for the current tree.

## Current Native217–219 evidence

Native217 completed with all 21 package manifest entries validated. Its focused
checkpoint UI sequence passed CurrentLeaf registration, then `uniqueStoppedCreate`
returned `E_INVALIDARG`; this remains a failed scenario, not complete checkpoint
acceptance. Root located the cause in `freshVirtualMachineRuntime`: its constructor
did not load `m_Configuration`, leaving `ParentMutationGuard` with an empty name.
The main-tree fix loads the configuration at fresh generation 0. Native219 R2 is
the pending verification for that fix; do not attribute it to Native217.

The `root_path` compatibility change is not the cause of this failure. QA observed
ordinary paths working and the extended-path case reporting `DriveType=1`. Do not
describe the defect as ordinary-path `GetAbsolutePath` behavior.

Native218 linked, but packaging stopped when Windows PowerShell 5.1 did not support
the builder's `Get-FileHash` usage; no complete package was produced. License
collection/download is no longer a gate, as noted above.

Commit `32ede22`'s Plan9 JSON string CI failure was fixed. Subsequent reported
coverage includes resource validation (1192 keys / 728 bindings), welcome-page
checks (64), post-About-removal checks (40), and typed MSVC coverage (58). Commit
`1ac040d` was pushed with nine Opaque integration files. These CI/fixture results
and the source integration do not replace native package or live workload evidence.

The first Native219 run was canceled by root's critical patch before a natural
terminal result. Native219 R2 did not verify the fix: a mid-run build-gate script
change invalidated its fingerprint, while the prior input timestamps could not
establish that the intended source revision was rebuilt. Native220 later completed
full native and Go-helper compilation; see the update below for package limits.

## Native220, long-path writer, Intel and ARC220 update

Native220 completed full native and Go-helper compilation. Its 21-entry package
does not include the OCI executable. PackagingFix1 passed its directed check and
is awaiting a new build; the OCI-containing package is not complete. HostCompute
and RuntimeService `.tlog` recompilation was separately confirmed.

The Utils long-path writer's actual MSVC fixture failed on an earlier revision
and passes on the current revision. The change preserves ACL and CAS behavior.
This fixture result does not replace package acceptance.

The current checkpoint capture-eligibility change passed its MSVC fixture (23
cases) and 12 source-contract checks. No dynamic WinRT UI, HCS request, or guest
checkpoint was exercised. PackagingFix1 passed directed sidecar checks for
missing, valid, malformed, wrong-architecture, hard-linked, and reparse-point
inputs, plus PowerShell AST checks. Its `Protect` calls used test stubs, so the
protected-storage ACL was not verified. A fresh full package build is pending;
Native220 predates PackagingFix1 and its package omitted the OCI executable.

Intel upgrade 2145 under WSL2 verified DXCore enumeration only. The Python D3D12
attempt timed out; this is inconclusive and does not establish hardware failure.
Original-author self-review and an independent ABI review are in progress.

ARC220 service Upgrade succeeded. The subsequent Start stopped with
`HCS_E_INVALID_JSON`; official DSM was not changed. No successful start or driver
workload is claimed.

## Integration after Native197

The next source candidate now includes managed Container Credential Guard and
Base OS layer/volume setup, mount ownership and recovery. Both are integrated
into the application project and compiled in Native200. Real native acceptance
remains pending. CCG's final focused private-data
and failure-path fixture passed 19 checks; earlier broader results used a
previous draft and do not validate this candidate. Base OS reference
classification passed 14 checks using the actual production visitor with
injected filesystem effects. Real path aliases, VHD mounting and native setup
remain separate acceptance gates. See ContainerCredentialGuard.md and the
Base OS layer management documentation.

The pushed 206cf6f Build Binaries workflow failed on four missing localization
fallback keys and an outdated lifecycle test locator. Both have been corrected;
targeted resource validation and the 15-check lifecycle runner passed. Four
separate guest/server package workflows succeeded. These
results do not supersede the recorded local Native197 application build.

Follow-up UI/source fixes expose current-leaf consolidation with the current
checkpoint identity and no-descendants eligibility, and merge running-state
information into folder workspaces without adding unrelated machines. The
current-leaf source/eligibility fixture passed 12 checks; actual XAML interaction
remains separate. NAT/DHCP synthetic inventory now returns an explicit empty
list instead of falling through to an unrelated mock action (9 contract checks).
The guest-file session agent now terminates on failed COM impersonation revert
(8 source-contract checks, not an injected system failure test).
The next build also includes a journaled live VirtualPCI executor and exact-epoch
termination-acceptance tracking; the focused acceptance-proof revision passed 7 mock cases and 16 source
contracts, without native HCS execution. Local DDA execution remains excluded on unsupported
hardware. Process callback registration now publishes bounded state hints;
WaitExit remains authoritative (23 fake-seam checks and source contracts passed,
not native callback-drain acceptance). Guest-file append mode now uses the
kernel append operation instead of positional WriteAt. Targeted Windows tests
passed for Open/Create offsets, readonly refusal and concurrent append handles;
this is not general writable UNC acceptance.
## Implemented changes and evidence

| Area | Current implementation | Evidence and limits |
|---|---|---|
| Container typed settings | Processor limits, owned endpoint/network leases and bounded HvSocket options are integrated and compiled in Native203 | Public pure fixture passed 58 checks; Windows native container acceptance remains pending. |
| HCN namespace containers | Provider-observed HCS/HCN identity receipt, typed membership CAS, unknown-result retention and deletion dependencies are integrated and compiled in Native203 | Public pure fixture passed 44 checks. Actual provider mapping has not been exercised on a supported native container. |
| Remote endpoints | Typed Local/Remote selection, native API prerequisites, post-create classification and existing ownership/CAS rules are integrated and compiled in Native203 | Public fixtures passed 56 helper and 17 wiring checks; actual remote network/controller acceptance remains pending. Settings resources passed 1178 bilingual keys and 724 bindings. |
| Read-only Plan9 CLI | The normal authenticated guest-query CLI now supports `plan9`, with existing report/configuration/owner/epoch guards | 32 source-contract checks passed. Guest mount Query acceptance is tracked separately; no Mount/Unmount is requested. |
| Checkpoint tree | Tree/listing, single-node and subtree removal, descendant reparenting, active-leaf handling, revision guards | Listing/graph-helper suite passed 36 checks. Coordinator crash/restore transactions and disk-full behavior require separate integration evidence. |
| Running production checkpoint | Non-GPU execution-continuation backend freezes the guest, saves temporary RAM, captures disks and persistent state, restores the original execution and confirms thaw; retained checkpoint excludes RAM | Capability suite passed 55 checks; external publication-fault fixture passed 3 cases. No full guest-consistency or multi-volume integration acceptance is implied. See NativeProductionContinuation.md. |
| Pending native save | Typed same-process Inspect/Reconcile retains the exact native context, RAM target, journal and original guest capability | Initial integration compiled in Native195. Follow-up target-retirement, accepted-termination and recovery-entry fixes were integrated afterward; targeted production-template tests and source review passed, including persisted-then-threw metadata retry. Full native recovery and host-process-loss lease recovery remain unverified. |
| GPU inventory/export | Linux inventory avoids Windows CIM association queries, requires adapter-owned loadable ELF evidence, resolves declared dependencies and preserves explicit selection completeness; export uses the same ELF filter | Parser and shared-filter fixtures passed, including non-native ET_REL firmware exclusion. A real-file scan found 50 loadable ELF payloads and no parser errors after the fix. Native195 normal Inspect succeeded with four roots and 50 ELF records; declared dependencies resolved, 11 guest dependencies remain unverified. Normal Export succeeded with the protected ProgramFiles fallback: 50 files / 1,093,930,768 bytes. Payload verification and isolated guest acceptance remain separate. Guest deployment, ABI and workload success remain unproven. |
| Workspace startup | Canonical per-workspace admission suppresses duplicate starts; retained child/owner state permits later retry; connecting to a running VM is independent | Repository fixture passed 18 checks and is wired into the candidate helper CI job. Real UI rapid-click behavior remains separate. |
| Service stop retry | Completed futures are consumed once; failed preshutdown attempts retry only with a new budget; ordinary STOP behavior is preserved | Extracted production scheduling lambda passed 13 mock checks. SCM/preshutdown and real owner recovery were not exercised by that fixture. |
| Guest-file host installation | Run/provider identity, type, order and branch-shape checks precede a fresh durable intent; mutation rechecks ownership | Source review accepted. Typed v2 Inspect/Recover/Abort and a separate recovery RPC endpoint are integrated; original v1 is preserved. Production-helper mocks passed 39 checks and RPC contract checks passed 32; real service/registry fault acceptance remains unverified. |
| Guest filesystem | Bounded protocol, root-contained guest operations, runtime/revision approval checks, read-only and writable callbacks | Atomic no-replace negotiation and opened-FID metadata/replacement cleanup fixes are integrated and published in ee009359. Targeted Windows Go and actual Native callback tests passed externally; The opened-FID case also passed on WSL2/ext4 using a confirmed single-test Linux binary. General writable mount acceptance and adversarial external rename/cleanup concurrency remain open. |
| NIC policies | MAC spoofing, DHCP allow/guard inverse, router guard, VLAN, bandwidth, VMQ, IPsec, mirroring and teaming are wired through applicable backends | Mapping/boundary and mocked VMMS suites passed. Protected-network/device-naming remain VMMS-only; unavailable native features are rejected. Tests do not prove hardware offload. |
| SCSI and disk controls | Controllers/locations, collision validation, physical identity preflight and QoS configuration | Pure topology, identity/parser and mocked QoS suites passed. DDA and physical-device execution are not tested on unsupported hardware. |
| Host network recovery | Restores owned-target IP prefix/SkipAsSource and route metric; retains strict switch identity checks; records recovery status | Recovery mocks passed under PowerShell 5.1 and 7.6.9 after correcting null backup-path binding. These are not real network-mutation acceptance. Partial SET without ownership proof remains unresolved; never weaken the gate to accept arbitrary subsets. |
| Console and serial | Start/reconnect path, pure remembered display scaling, separate power/network menus, COM0/1 HCS mapping and busy-pipe reporting | Independent named-pipe probe confirmed ready/busy(121)/missing(2). Current desktop inspection could not establish reliable visual evidence due integrity mismatch; an old visible executable is not evidence for a new build. |

## Important remaining work

- Finish isolated guest GPU installation and actual GPU workload acceptance;
  successful inventory and export do not prove guest ABI compatibility.
- Validate writable WinFsp and remaining external rename/delete concurrency;
  the atomic no-replace implementation itself is now published.
- Complete pending production-save reconciliation and lost-host lease recovery.
- Validate historical installation-intent recovery against the actual service
  and registry lifecycle; never discard partially applied ownership records.
- Validate host-network recovery end to end on an isolated host; retain an
  explicit unresolved outcome when switch ownership cannot be proven.
- Disk-quota exhaustion now shares the WaitingForSpace classifier. Seven
  extracted production predicates passed 70 checks; actual storage/journal
  interruption acceptance remains separate.
- The candidate CI job now invokes new helper fixtures, including startup
  admission, parser compatibility, GPU export filtering and network recovery.
  Verify the pushed workflow run; syntax parsing alone is not test execution.
- Complete native integration gates for live checkpoints, GPU-PV, multi-disk and
  cross-volume recovery, writable WinFsp, actual switch mutation and guest VSS.
  Unsupported hardware/OS cases belong in the ledger, not forced local probes.

## HCS/HCN capability coverage

Typed UI/model/creation paths exist for the implemented compute, memory,
network, storage and guest-service settings. Additional creation JSON is an
expert escape hatch; it is not typed feature coverage or host acceptance.
First-class file-backed PMem and VirtioSerial creation/configuration paths are
integrated and compiled in Native195; PMem physical backing/live modification
remain unsupported. VirtualPCI typed creation, read-only native admission and UI
compiled in Native197; the local unsupported DDA
hardware is not an execution test target. The live PCI executor, Base-OS
setup/mount and Container Credential Guard are integrated and compiled in
Native200; native workload acceptance remains pending. Container Credential Guard
differs from Windows Credential Guard/VBS inside a guest.

Hosted/WCOW composition is now integrated in the working tree: typed global/scoped
container configuration, a real utility-VM boot producer, protected parent/child
identities, guest storage/network mapping, CCG sharing/resume, and modern management
views. The 70-file overlay passed exact current-base and candidate SHA gates.
It includes the same-managed unknown-create fence and consistent SCSI controller
identity. Native206 failed on a non-project JSON include; all four such includes
were corrected to Mile.Json.h. Native207 then failed on a path-type mismatch and
the mock UI sequence's unsupported TreeView API and misplaced callback assignment.
Native208 corrects those errors and compiled successfully (exit 0, 343095 ms).
All 19 package entries matched size and SHA256, and all 77 production input pins
matched. NanaBox.exe SHA256 is
`41F998FB2A8843640928854B0AD4CEAFF3682B3559D5D85294C83628BA1957BC`.
Its preserved PDB matches the executable RSDS GUID/age. No real Windows-container
boot is asserted yet. Earlier pure fixtures
validate their own frozen helpers and do not establish native acceptance of this
composite. A focused 66-check configuration/scope/dependency/lifecycle fixture
passed, including the parent fence while guest release is still unfinished.

The follow-up NAT/DHCP interface now probes capabilities by operation and displays
the same mapping snapshot that passed backend verification. Its 28 dependency
fault-injection cases and focused mapping mocks passed; both headers compiled in
Native208. No host network was modified by those tests.

HCN network modification now includes typed DNS, Extension, Subnet and IPSubnet
requests with CAS, ownership and version checks. Pure tests passed 57 checks and
13 source wiring checks; actual mutation acceptance remains separate. Endpoint
Port modification remains rejected without verified VM/port provenance. Network
mutation now uses durable ownership records rather than a name prefix alone.
The native internal WinNAT/configurable DHCP manager is now integrated after
Native195: typed/protocol tests, standalone worker/lifecycle compilation and UI
syntax checks passed. The complete application compiled in Native197; real host
operation and recovery acceptance remain pending. The existing
HCN ICS/DHCP editor is a separate feature. See
[Internal WinNAT and DHCP management status](HostNatDhcpManagement.md).
An exported HcnModifySdnRoute symbol alone is not a verified modification
contract. The upstream HCSShim route implementation explicitly uses delete and
create; retain the native-modify restriction until a supported request contract
is established. See the [HCSShim route implementation](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnroute.go)
and [HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema).

## Native221 candidate follow-up

The RuntimeService worker monitor now records a generic `LastError` when a worker
exits nonzero and no more specific control error exists. An MSVC-extracted fake
fixture passed; this is not a live worker or VM result.

Three compute `Basic` property queries now use the default query form. HostCompute
event 11001 confirmed that the previous `PropertyTypes` selection was rejected as
an unknown enum. The edit is based on that native failure evidence and the
documented default query shape; no post-fix native query/build result is claimed.

The guest GPU profile-v3 shell fixture passed under WSL. It covered managed
read-only 9p/overlay acceptance, writable and unmanaged-profile rejection,
idempotent v1/v2 migration, byte-preserving removal, and an unchanged host
`/etc/profile` hash. This fixture did not install the profile in a production
guest.

A separate CurrentLeaf run observed Create A/B/C, Delete C and persisted markers.
Its fixture asserted the wrong parent location, so Restore was not verified.
Native221 completed from source base `56dfba1` with exit code 0 in 463,442 ms.
Its package manifest had 22 entries with no failures, including the OCI helper;
all 614 production input pins matched. The build tlog confirms `HostCompute.cpp`
and `RuntimeService.cpp` were recompiled. `NanaBox.exe` SHA256 was
`1614FA385B4AEC540ADE2859C735140B0F10F7B6610D8593CE48CFADE69E2836`. This is a
native package build result, not live guest, GPU, or checkpoint restore acceptance.

The NativeAppend Go tests passed on Windows and Ubuntu/WSL2. Its Windows native
callback fixture passed against a temporary loopback guest-filesystem server;
this was not a mounted volume or live guest. The existing GuestFilesystem
workflow already runs `go test ./...`; the WinFsp workflow now includes and runs
the public callback fixture. The Linux guest package workflow now triggers on
the profile compatibility script so its CI artifact can be refreshed.

## Native224 checkpoint and classic display UI

Native224 completed a full build/package for the checkpoint-window close fix,
classic display modes and layout updates. Its checkpoint logic fixture passed 21
cases. The no-VM close fixture passed normal close and injected `E_FAIL`; in both
cases the owner remained alive until explicitly closed. The slow-read mode remains
untested. The checkpoint spacing screenshot was reviewed. These checks do not
establish complete visual or live-console acceptance.

Native225 completed a full build/package with 22 manifest entries and all 614
production input pins matching. `NanaBox.exe` SHA256 was
`CB1EB10721E673C34959C3ECEE1067391BAB5844CBAEE9776718C2D13601187B`. The managed
connection fix resolves either selected source or runtime snapshot to one
registered service, reads its protected snapshot, and verifies the pinned owner
process and runtime identity; unmanaged configurations keep their existing path.
A static review passed. The actual Native225 source-path UI flow was paused before
interaction, so it remains unverified.

## Focused guest mount and VMMS command fixtures

`GuestTool/Plan9Tests.cpp` compiled with the CI flags and passed its updated fake
mount suite for overlay construction, mount identity, ownership, case handling,
options and path validation. It did not call a native mount API.

`Tests/VmmsCommands.ps1` passed 103 production command cases after extracting
the embedded VMMS script, including NIC revision-driven operations. It used
stateful mocks and did not call Hyper-V or other native APIs. The embedded-script
extractor now recognizes both `PS` and `NBVMNIC` raw-string delimiters.

## Recent implementation and runtime evidence

### Follow-up implementation (2026-12-08)

VMMS adapter settings now expose absolute bandwidth limits, port mirroring,
guest teaming permission, VMQ weight and IPsec offload limits. Each group uses
the native cmdlet's available parameters and inspected adapter properties,
includes its values in the inspected revision, and reads the values back after
an update. Configuration and UI support do not establish effective hardware
offload on a particular adapter.
Nine focused mock assertions passed for bandwidth parsing, supported parameter
metadata, stale revisions, preserved minimum weight and readback mismatches.

NUMA inputs are populated from inspected processor and memory properties rather
than example defaults. Missing or nonrepresentable values remain blank, and
NUMA setters check cmdlet support and verify readback. The existing 23 mocked
CPU/compatibility/paging cases passed; they do not cover the new NUMA actions.

SET inventory resolves physical members by GUID rather than matching interface
descriptions. Unresolved membership disables replacement; replacement also
requires the inspected member IDs to remain unchanged. Focused PowerShell mocks
passed duplicate-description, invalid-member and stale-selection cases without
calling native networking APIs.

The Linux systemd unit now uses a bounded notify startup. The supervisor signals
only its validated startup/initial-fork milestone; this is not transport or
protocol readiness. Static review passed, but Linux build and runtime validation
of this change are still pending. Offline GPU dependency inspection now includes
the managed WSL library location through the existing trusted observation path.

Bilingual resource validation passed 1,208 settings keys and 743 XAML bindings,
plus 64 welcome keys and 40 bindings. The changes in this subsection are source
updates, not a new installed or published binary. Existing running deployments
were not restarted or updated for these changes.

### Runtime recovery and typed guest options (2026-12-08)

The forced-stop fallback now terminates the exact authenticated HCS runtime
before treating a worker exit as confirmation. Pending operations retain their
operation and system handles across timeout. A definite failure can be retried
after revalidation; an unknown outcome after service restart is reconciled
without blindly resubmitting. Once native termination is confirmed, a hung
worker can be ended through its pinned process handle, followed by a scoped
absence check. This path passed source review and compilation, not a new live
forced-stop scenario.

A terminal brokered filesystem transport failure now signals the dispatcher
owner to retire the old volume. Old handles report disconnection, and local
close bookkeeping still runs. Interrupted requests and writes are not replayed.
An enabled, running session agent may remount under the existing automatic-mount
policy; otherwise a normal WNet connection can establish a new session. Seven
source assertions passed; actual WinFsp teardown/remount behavior still needs a
normal integration run.

The native rename/cleanup callback fixture initially failed because it still
attached without negotiating opened-object deletion and expected a pathname
unlink. The fixture now negotiates the existing protocol, checks delete
admission and verifies deletion through a clone of the original open FID. Its
real C++ callbacks passed against the synthetic 9P server without mounting a
filesystem; no production deletion behavior was changed for this fixture fix.

The Windows NativeAppend callback CI fixture then failed to load WinFsp with
`C06D007E`: its child process did not receive the verified runtime DLL search
directory. The runner now launches the child with the manifest-verified WinFsp
runtime environment, and its PowerShell wrapper forwards an optional SDK path.
The corrected fixture passed locally against a temporary loopback Go 9P server
using Go 1.27.4 and the WinFsp 2.2.26323 SDK. This was a callback fixture without
a mounted volume; it does not establish live guest or service behavior.

Creation-only host-time-zone and battery options now have typed configuration,
schema, UI and persistence. An explicit time-zone value requires HCS 2.4; omitted
options preserve existing documents. The schema suite passed 27 cases, and a
new focused version-boundary case also passed. Resource validation passed
1,214 settings keys and 749 XAML bindings. The read-only Native231 CLI also
confirmed stable round trips for the baseline and explicit false time zone plus
battery configuration, and rejected a string used as the time-zone Boolean.
Hosts lacking the required schema do
not require a hardware test for these options.

The guest-package builder accepts a compiler parallelism limit from 1 through 8
while retaining the incremental Build target. Native230 built the new source;
Native231 then rebuilt the final runtime refinement successfully in 167 seconds.
All 22 host payloads matched their manifest and all 548 production inputs matched
the captured source. An independent combined candidate contains those payloads
and the unchanged, previously verified namespace provider (24 payloads total).
These candidates have not replaced a running deployment or the published preview.

Portable Linux workflow 48064303851 succeeded for both architectures on commit
10733ae4e7745a24dc197f5ac297d06fb40c0c45. Both artifacts matched their published
digests and passed all 16 checksum entries. The new systemd notification path
has compiled successfully but has not been installed in a running guest.

### Published preview

[HCSBox 2.0.1701.0 Preview](https://github.com/HSOS6Miyabi/HCSBox/releases/tag/v2.0.1701.0-preview.20261203)
contains the combined Windows x64 package, Linux amd64/arm64 guest packages and
SHA256SUMS. The four uploaded asset digests matched the staged files. The Windows
package includes the updated namespace provider and registration script; the
Linux packages come from successful workflow run 47087030339.

### Existing Linux guest rollout

The published host and Linux guest packages were also deployed to an existing
Linux appliance. The normal guest installer completed with exit code 0 and an
active systemd service. Existing service choices were retained except for the
explicitly selected live GPU sharing and writable guest filesystem options.

Legacy copied GPU directories initially prevented live mounts because the mount
targets were not empty. They were preserved as sibling backup directories before
activating the shares. The resulting three 9P mounts and library overlay were
read-only, with an empty mount error map. A CUDA PTX workload then read back 42
from input 41, with successful cleanup. Normal UNC access verified the guest
identity and wrote and read back a unique marker. After guest services restarted,
the old UNC connection needed a normal WNet reconnection; that reconnection and
subsequent reads succeeded. The guest remained running with no pending runtime
action, and its HTTPS application returned HTTP 200. Private configuration,
identifiers, addresses, credentials and runtime receipts are not in this repository.

### Namespace provider version updates

The provider installer now accepts a new content-addressed DLL version for the
same owned provider name and network type. Previously it compared the old path
with the new version's hash directory and rejected normal upgrades. Each version
keeps its own immutable file; fresh client processes can load the new version
without requiring host sign-out. Normal registration succeeded without sign-out,
and a fresh client using the new provider completed a WNet connection and UNC read.

### Normal runtime lifecycle acceptance

An isolated guest completed a configured `Shutdown` stop with exit code 0,
runtime phase `Stopped`, worker PID 0 and no pending action. Its runtime service
then completed the normal Native227 upgrade successfully. This verifies the
graceful stop and service upgrade paths for that guest. Its subsequent normal
start returned a running worker, and the corrected guest package was installed
without changing the selected service policy.

### Read-only GPU library union

The native library-union builder now opens its lower directories without following
the final symlink and checks the actual mount's read-only flag. Managed Windows
9P roots can expose synthetic mode 0777 even on a read-only mount; applying the
local writable-directory rule to those roots prevented the library union from
becoming ready after a successful guest package installation. The manager's
existing share identity and mount checks remain in place. The new binary was
installed successfully: all three 9P shares and the merged library overlay were
read-only, the error map was empty and the expected GPU libraries were present.
A CUDA PTX kernel changed a value from 41 to 42, and all cleanup calls succeeded.

The same guest enumerated the Intel hardware adapter through typed DXCore calls.
Actual D3D12 device creation returned `0x887A0004` at both `11_0` and `1_0_CORE`;
no queue or copy was submitted and neither run timed out. The cause of that
device-creation failure remains unresolved. These probe results do not establish
that Intel D3D12 workloads are unavailable on this host/guest combination.
Video codec and application acceleration support were not tested.

### Linux package manifest compatibility

The package builder includes `GuestFilesystemThirdPartyNotices.md` in its
checksum manifest. The installer now accepts that exact packaged filename;
previously it rejected its own generated package before any installation writes.
Unknown entries and unsafe paths remain rejected. A targeted check extracted the
production manifest loop and exercised the actual 16-entry generated package:
the corrected installer accepted it, the previous installer rejected its notice
entry, and unknown names and traversal paths remained rejected. This script-only
change does not require rebuilding the native host binaries. The corrected
package subsequently completed its normal installer with exit code 0 and active
guest services.

### Guest filesystem ordinary-user acceptance

On an isolated guest, an ordinary non-elevated user successfully connected an
registered read-only share through `WNetAddConnection3W` and read a small file
through its UNC path. The connection returned Win32 success and the file's length
and SHA-256 were recorded without publishing its contents. After updating the
provider and guest package, a fresh client repeated the connection and read
successfully with the new provider binary. This covers normal explicit network
connection and file access.

### Route inspection compatibility

Route inspection no longer requires a `SupportedActions` object in an older
backend response. When capability information is absent, the UI displays the
inspection result and leaves modification disabled. This addresses the settings
round-trip fixture response that omitted the field; the production backend
already reports it.

Disk dialog cleanup now verifies the owner thread and registered XAML page
identity before closing or waiting for a window. A numeric HWND can be reused
after a dialog closes; cleanup must not close a newly opened successor with that
handle. This fixes a concrete lifecycle defect that can explain the CI resize
dialog disappearing after creation. Runtime behavior is not yet confirmed.

Native227 built these changes with exit code 0 in 187,599 ms. All 22 package
entries passed with no unexpected files; all 614 production input pins matched.
The build receipt confirms that `Utils.cpp` and
`VirtualMachineSettingsPage.cpp` recompiled. `NanaBox.exe` SHA256 was
`985301C6DADEC782828EEE18AF28BDBFC0B2536C9020E7DDF70513B6FDAA6A88`. This
build result does not establish runtime acceptance for either change.

### Classic video automatic resolution: bounded opt-in implementation

Classic video now offers manual zoom, aspect-preserving automatic scaling and
automatic resolution. Automatic resolution sends one request after the viewport
settles and waits up to three seconds for a matching remote desktop size event.
A successful COM call alone does not establish guest support. Failure or missing
readback stops further automatic requests for that connection and retains
aspect-preserving scaling; explicit retry or reconnection permits another attempt.
Confirmed requests may follow later viewport changes, each with the same bound.
The three-second bound applies only to waiting for the size event; the synchronous
COM request itself is not bounded and may block the UI thread. Enhanced-session
display handling is unchanged.

Native226 built this source with exit code 0 in 301,128 ms. All 22 package entries
passed, all 614 production input pins matched, and 548 freshness inputs were
recorded. `NanaBox.exe` SHA256 was
`2AF20664D14FC273D608FA9AD3B8A010D70D1A03CE2D1D50DA7AF5290AF585F5`. No runtime
resolution request or guest size-event acceptance is claimed.

## Handoff discipline

Keep public documentation neutral. Do not commit private guest configurations,
credentials, serial logs, screenshots, validation outputs or local administrative
pipe details. Record the exact source revision and build used by each receipt.
Separate source review, pure/mock tests, real subsystem execution and end-to-end
acceptance. A stopped observation, stale PID, exported API, self-reported success
or green parser test is not authority to mutate or delete an object.

### Network startup preflight (2026-12-10)

Startup now checks every explicitly selected connected network against the live
HCN inventory before changing any endpoint. If a switch has disappeared, the
error lists the affected adapters and asks the user to select their switches
again. It does not silently move adapters to another network. Inventory lookup
also avoids opening a missing system Default Switch, which can trigger a long
Windows ICS recovery attempt and obscure the missing-switch error with a generic
invalid-parameter result. This check does not repair Windows ICS or substitute
for validating host networking.

### Runtime startup error visibility and switch-port query timeouts (2026-12-10)

The runtime supervisor retains the start offset and a read handle for each new
worker log. On failure it can publish that launch's marked diagnostic, matched to
the verified process exit code, as the existing LastError shown in the manager.
Reads are bounded; multiline resource details survive. Missing or malformed
records retain the generic exit-code fallback, and an existing specific control
error takes precedence. Adopted workers without a known launch boundary also use
the fallback. Focused helper verification covers stale attempts, exit-code
matching, multiline UTF-8, truncation and absent markers (5 cases).

Switch-port WMI queries use semi-synchronous enumeration so the configured result
retrieval timeout applies. Query failures identify their WMI class. Feature
application, readback and rollback remain in place; this is not a bypass of
requested network settings. The outer child-process timeout remains necessary
for provider calls that do not honor an enumeration timeout.

The switch-port queries also constrain the association class as in Microsoft's
Hyper-V networking example: port allocation uses Msvm_ElementSettingData, and
port features use Msvm_EthernetPortSettingDataComponent. On the affected host, a
read-only comparison of the same port reproduced the unconstrained association
query timeout; the constrained allocation query returned one object in about
0.06 seconds. This verifies the query correction, while a subsequent complete
VM startup remains the end-to-end acceptance check.

Native263 end-to-end startup on the affected host subsequently reached Ready and
Running after applying switch-port policies; the supervisor had no pending
operation or startup error. The guest's HTTP and HTTPS management endpoints both
returned HTTP 200, and its serial console was usable. These observations verify
the startup regression repair. A separate host Default Switch/ICS recovery issue
remains under investigation; temporarily disconnecting an unavailable optional
adapter is an explicit VM configuration choice, not an automatic network remap.

### Welcome-page shutdown for foreground-owned VMs

The welcome-page power toggle also supports VMs owned directly by a connection
window. Discovery retains the selected runtime instance ID; the background stop
request locates its live owning process and window, and the owner validates the
configuration path and runtime ID before submitting normal shutdown. It uses the
existing power transition and guest shutdown behavior, without terminating the
owner process. Modal/closing/busy owners reject the request. A timeout reports
that submission may already have occurred and is never automatically retried.
Older foreground owners without this protocol return an explanatory error.
Service-managed VM actions retain their existing service path. A foreground
action's completed-state refresh is independent of unrelated service discovery
failures. Nine isolated owner-window checks passed using extracted product
methods and hidden mock windows; no VM or machine registry was used. The
same-thread fixture did not cover transport timeout. Native264 compiled and its
24-file deployment package passed manifest verification. Desktop-only deployment
preserved the running service and guest worker processes. Visual acceptance of
the real welcome page remains unverified.

Foreground console activation now uses the published per-instance owner window.
Older owners with only one console can still be reused; ambiguous multiple-window
legacy owners report an error instead of activating an unrelated VM console.

### Switch-scoped native DHCP and fixed interface addresses (in acceptance)

The new DHCP/NAT changes supersede the earlier single-scope/explicit-authorize
UI description. Switch settings own pool, DNS, gateway, lease, exclusions,
reservations and NAT mappings. VM adapters can edit their MAC reservation without
owning a DHCP scope. The native responder supports multiple switch interfaces
through one lazily bound UDP/67 socket; no approved scopes leave that port free.
Updates retain outstanding leases, quarantining incompatible leases until their
original expiry. Per-packet processing uses native interface/registry checks;
PowerShell inspection is cached rather than launched for each packet.

Existing Internal switches can be explicitly registered when their host address
matches the scope. A selected covering WinNAT can be associated without adopting
its deletion rights. Borrowed switches/NATs survive registration removal, and
borrowed mappings are read-only. Windows' internal-prefix limitation remains;
multiple DHCP scopes do not establish arbitrary multi-prefix WinNAT support.

The core Guest Tool now has MAC-targeted IPv4 query/update operations and a host
client API. Windows configuration is persistent; Linux/DSM runtime static IPv4
requires explicit nonpersistent acknowledgment, with DHCP-client/persistent/DNS
control reported unsupported. DHCP reservation is separate and works without
using this Guest Tool API. UI access to guest static configuration is not yet
implemented; the NIC reservation editor is implemented.

Native265 incremental compilation succeeded, with stable before/after input
hashes and a verified 24-file deployment package. Eight production lease-load /
protocol assertions, ten mocked backend assertions and six mocked scoped
firewall assertions passed. The Windows Guest Tool compiled and focused IPv4
production-function fixtures passed. These checks made no production network,
service or VM changes; actual DHCP packet traffic and live guest IPv4 changes
remain unaccepted. No new runtime or production network configuration has been
deployed. See
[the detailed switch DHCP status](HostNatDhcpManagement.md).

Real-host preparation of a disabled scope subsequently found the journal's
PowerShell `Set-Acl -LiteralPath` resolving a registry path through the filesystem
provider. No VM restart or DHCP switch had occurred. SaveRecord now opens or
creates native registry keys and updates only the Record value, preserving
other scopes, sibling values and inherited Windows access controls. It removes
the ACL rewrite and avoids force-recreating existing registry keys. A disposable
HKCU preservation fixture passed six checks. GUID strings from CIM providers are
explicitly converted, and zero-mapping NAT inventory uses enumeration rather
than a filtered lookup that can report a normal empty result as an error. Three
focused provider checks passed. Native267 incremental compilation and 24-file
manifest verification succeeded; Native265/266 are superseded. Runtime and
packet-level acceptance remain pending.

Native272 was built with stable source hashes and its 24-file package was
verified, then deployed successfully. The first live activation exposed a
Winsock interface-index byte-order defect; an ephemeral socket probe isolated
WSA 10022 to the converted index. The corrected host-order implementation now
reaches `DhcpRunning` on the live host while its VM remains running. Native
startup and packet handling no longer spawn PowerShell/WMI inventory queries.
Actual guest lease acceptance subsequently passed: the guest received an OFFER
and ACK for its reservation, and the native lease journal recorded the matching
MAC/address in `bound` state with a fresh future expiry. The probe used a no-op
configuration script, so it did not apply guest address, route or DNS changes.
The additional NAT interface migration remains pending.

The guest IPv4 settings editor and managed-runtime forwarding route are now
implemented in source and undergoing validation. The per-adapter editor is
collapsed by default, makes no automatic guest requests, and discovers operation
capabilities through an explicit query. It pins the queried runtime instance,
supports the actual runtime MAC, and separates immediate guest changes from VM
configuration saves and DHCP reservations. It does not claim persistent Linux
configuration or perform automatic updates on the production guest.

Native274 compiled this editor and route successfully; all 24 deployment payloads
passed manifest size/hash verification. Four fake-service binding assertions
passed for query routing, exact instance forwarding, and rejection of changed
registration/runtime identities before Update dispatch. Nine UI source-contract
checks passed; these are not visual or interactive UI acceptance. The official
Linux workflow built both architectures, and the downloaded amd64 package passed
manifest/checksum verification and contains `GuestNetworkIPv4`. The host runtime and
Linux amd64 guest package were installed on 2026-12-12. A live read-only
query through the runtime service returned the expected adapter, IPv4 address,
prefix and default gateway. The guest reported runtime-only static configuration
support. No production guest Update was run. The Native274 isolated Linux mock
`--edit-config-test` rendered collapsed and expanded adapter IPv4 controls;
fields and Apply were disabled before query. A live Query was verified separately
through the service; interactive Query and Apply were not clicked.

On guests that mount `/opt` late, wait for the existing supervisor executable
before backing up an installation. A login prompt alone does not prove that
the application volume is mounted. The upgraded guest service was active and
its executable matched the package hash. The only change to service settings
was an explicit disabled default for cache reclaim.

## Serial terminals and Guest Tool maintenance (2026-12-12)

See [Guest Tool maintenance and serial terminals](GuestToolMaintenance.md) for the debugger API, bootstrap flow and maintenance prerequisites. An elevated broker connected two non-elevated clients of the same user to an isolated backend. Both clients survived pause and resume, received separate status events, and did not replay offline input. The Linux staging harness accepted a matching archive and rejected invalid offsets and hashes. Windows guest self-test and offline ISO generation passed. Real guest installation, upgrade, uninstall and a full VM reboot with Terminal attached still require live verification.
