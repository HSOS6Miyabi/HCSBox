# Continuation route audit

Public source: `98834f7aaadacb133182b2d751b2a614918d6c83`. This is a
source/route audit of the continuation, not a claim that historical or synthetic
checks qualify this source. BLOCKED means an applicable lab or permission is
missing. NOT_IMPLEMENTED means no supported production route was identified.
IMPLEMENTED_UNACCEPTED means a scoped route exists, but its requested acceptance
is not established. See the feature coverage and continuation ledger for
historical evidence and components outside the native delivery scope.

| Plan | Source/route | Current boundary |
|---|---|---|
| Workspace power, ownership, and local runtime | Runtime service and owner controls; authorized guest read-only queries | IMPLEMENTED_UNACCEPTED for current ordinary/admin GUI state, re-open and detached restart recovery. Delegated cold Start remains blocked by policy, not by an unexplained lab failure. |
| Serial relay | Runtime-owned serial relay and paired forwarded terminal attachment | IMPLEMENTED_UNACCEPTED for restart adoption, permissions and reconnect; previous scoped no-boot relay test is not that run. |
| Windows and Linux Guest Tool | Verified offline ISO, x64 and ARM64 bootstrap, legacy compatible routes | IMPLEMENTED_UNACCEPTED for Windows install/update/uninstall and Linux verified rollback/reload on current source. Native guest online updater admission is disabled; no claim of online update. BLOCKED for missing approved Windows/ARM64 fixtures. |
| Display, settings, host installer | Main application GUI, recovery, configuration, packaging | IMPLEMENTED_UNACCEPTED for current live window lifecycle/DPI, installer activation and installed shortcut/entry behavior. |
| Checkpoint/storage/VSS | Protected catalog, checkpoint disk graph, recovery and guest quiesce routes | IMPLEMENTED_UNACCEPTED for current multi-disk recovery and real guest consistency/restore. BLOCKED for controlled Windows VSS writer and suitable disks where unavailable. Placing a checkpoint child on a different volume than its parent is NOT_IMPLEMENTED; this is distinct from a VM whose disks span volumes. |
| WinFsp/guest filesystem | Approval, broker, provider and desktop session routes | IMPLEMENTED_UNACCEPTED for actual latest driver activation, revocation, multi-user and crash/rename integration; BLOCKED in the ordinary test lane. |
| Network and DHCP | HCN native policy, owned DHCP and Linux networkd profile persistence | IMPLEMENTED_UNACCEPTED for post-reload, DHCP lease persistence and host-version effects. Guided transparent/external DHCP creation and the eBPF/XDP data plane are NOT_IMPLEMENTED. |
| CPU/memory/SCSI/QoS/firmware | Typed declarations and guarded readbacks | IMPLEMENTED_UNACCEPTED for current native role/hardware variations and runtime readback; configuration check alone is not device evidence. |
| HCS integration | HCS 2.5 creation declarations; separate Guest Tool heartbeat/lifecycle query | IMPLEMENTED_UNACCEPTED for native operational readback. No native per-service operational result is produced by the heartbeat route. |
| GPU-PV, DDA, physical pass-through | Policy/probe, prepared-device and native guarded admission routes | BLOCKED for real acceptance without isolated prepared device and GPU workload; fixture/command support is not device acceptance. |
| Migration | Storage-group inspection and offline owned source/readiness | IMPLEMENTED_UNACCEPTED for read-only two-host workflow; BLOCKED without two approved hosts; native live cutover is NOT_IMPLEMENTED. |
| Containers and layers | Owned typed WCOW/HostedSystem workflow and layer catalog | IMPLEMENTED_UNACCEPTED for isolated lifecycle and native provider integration; unsupported LCOW/HostProcess and arbitrary hosted-resource providers are NOT_IMPLEMENTED. |
| Generic VMMS compatibility | Separate historical routes, not native substitution | Out of current native acceptance scope. |

Key exact-source Git blob pins for the routes under discussion:

| Path | Blob |
|---|---|
| `NanaBox/HcsGuestServicesOptions.h` | `789cdd5036d8fee0afd3cb2284ea90545baa2428` |
| `NanaBox/HcsGuestServicesOptionsView.h` | `4164b60a22b4f32f78f582099e1621ef8d4b6ec9` |
| `NanaBox/HeadlessGuestQuery.h` | `5f9f68925f2ff34a2cbd00e9127faf1f41e511ce` |
| `NanaBox/GuestPackageManage.h` | `5c3c0423664b4c594abbdd96e0f167df2e416368` |
| `NanaBox/GuestToolMedia.h` | `93fa44627cc2ab9f3f73186f96b9d116aad8e555` |
| `NanaBox/HcsMigrationOfflineSource.h` | `83a35decf31f5dd072a94106d1b2e261b0c4ba2b` |
| `NanaBox/RuntimeService.OfflineMigration.inl` | `d08940af8653ecd7a50d3b2f05e4bde021b4d0c1` |
| `NanaBox/VirtualMachineRuntime.Migration.cpp` | `366db4e461055802ea51905f29e3fea3e49bddb0` |
| `GuestTool/GuestTool.cpp` | `e10530e67f1d9fa7182d1761511503cf11b40d55` |
| `Documents/HyperVFeatureCoverage.md` | `5ef6a3cc44bb2179017e52dfa724cdfb3ebdd6a3` |
| `Documents/ContinuationAcceptance.zh-CN.md` | `7c792cb00586efce49618630541862bf7ad1a05c` |

## Safe HCS integration projection

`python Tests/NativeIntegrationEvidence.py --config <owned.7b>` prints creation
declarations only. Optionally add `--heartbeat-report <saved.json>
--expected-runtime-id <independently-known-guid>` for a saved output of
`--query-guest ... heartbeat ...`. It checks shape and runtime ID, but cannot
authenticate saved bytes. It does not run the native tool. The output never
claims that declared or omitted services were observed or disabled. Missing
typed options are unspecified, not inferred as disabled; even a
reported live Guest Tool agent does not establish native heartbeat, shutdown,
time sync or KVP operational state.
