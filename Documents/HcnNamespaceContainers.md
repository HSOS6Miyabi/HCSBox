# Owned container network namespace membership

This workflow associates an owned process-isolated Windows container with a managed HCN Host namespace. The HCS naming namespace and HCN network namespace remain separate identities. Endpoint membership continues through its existing controls.

Configure the container networking in Container options, selecting the managed Host namespace and owned endpoints. The sole configuration authority is `Configuration.Options.Networking.NamespaceId`; this workflow does not add a second namespace field. In HCN resources, select Namespace and open **Owned container membership**. The dialog lists owned registrations and managed Host namespaces from verified inventory. It accepts no free-form native container ID. Create uses the existing non-credentialed path; credentialed creation remains available through the CCG manager and receives the same mapping verification.

The initial association uses HCS `Container.Networking.Namespace`, matching microsoft/hcsshim's real Windows container creation path. Before native submission, the protected membership ledger records the exact container owner, naming scope, kernel ID, epoch, selected HCN namespace and complete namespace baseline. The existing network mutex is acquired before the shared HCS layer/container/CCG store lock. The catalogue creation intent is durable before native work. The namespace baseline is checked again immediately before submission.

Creation does not guess `NamespaceContainerRequest.ContainerId`. While the exact HCS creation handle remains open, its Basic properties must identify the owned Container, expected owner/epoch and HCS naming scope. HCN readback must show exactly one added Container resource, preserve earlier container members, and return `Data.ID` exactly equal to that handle's `Basic.Id`. Only this successful provider observation creates a protected receipt binding the returned string to this one runtime ID, epoch, scope and HCN namespace. A matching display name, a catalogue ID, or a guessed RuntimeId is insufficient.

**Add** and **Remove** are available only for a live, settled runtime with that receipt. The service reopens the exact scoped HCS object, verifies its owner and runtime, checks catalogue and membership-ledger revisions, and compares complete namespace properties. It writes PendingAdd/PendingRemove before calling `HcnModifyNamespace` with `ResourceType:"Container"`, `RequestType:"Add"` or `"Remove"`, and `Settings:{ContainerId:<provider-returned string>}`. The native container handle remains pinned through native modification and readback. No guest/default namespace is authorized by this path.

After a successful native call, namespace membership and runtime identity are queried again before settling the ledger. If readback or publication fails, `Applied:true` is retained with an uncertain outcome. Refresh and explicitly reconcile; never automatically repeat the native mutation. A pending ledger entry refuses a second Add/Remove. A durable AppliedAdd/AppliedRemove marker is written only after HCN returns S_OK. Reconciliation may settle these terminal-success records from current native state and never repeats a create, Add or Remove. PendingAdd/PendingRemove without that terminal marker cannot be settled from a single observation; they remain retained because a failed RPC may complete later.

A namespace cannot be deleted while it has native resources, a retained membership receipt/intent, or a nondeleted owned container configured to use it, including another owner. Container registration deletion and re-creation require exact scoped native absence and disappearance of the receipt's native membership before retiring the receipt. Pending or uncertain creation/modification retains the dependency. The product does not clear another container's namespace resources to make deletion succeed.

## Platform and recovery limits

- Missing scoped HCS or HCN exports, unavailable Basic properties, unavailable inventory, default/guest namespace types, stale revisions and owner/scope/runtime mismatches refuse mutation.
- Existing containers without a provider-observed creation receipt cannot use Add/Remove. Configure networking for a subsequent normal creation instead.
- If HCN returns a different native string than exact held-handle Basic.Id, more than one new container ID, no new ID, or a changed earlier membership set, no mapping is authorized. Creation remains Uncertain with its journal/resources/CCG consumer retained. There is no fallback to KernelId, RuntimeId, a global HCS open, or a synthesized scope prefix.
- An unresolved create whose native instance never becomes observable remains retained. An empty enumeration by itself cannot prove that a timed-out native creation will never appear. This draft does not invent an abort contract for that case.
- Remove a live membership before ending the runtime if the platform does not retire it automatically. A residual membership after runtime disappearance blocks retirement; it is not silently cleared by an unproven ID.
- The HCN baseline comparison is optimistic concurrency with other HCN clients, not an OS-atomic transaction. Native provider rejection remains possible.
- Offline fixtures can prove the request and journal algorithms; actual host mapping and native Add/Remove are not verified by those fixtures. This draft was authored without tests, build, administrator, actual HCN/network or VM operations.

## Primary sources

- [Microsoft HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema): NamespaceResourceType Container, ModifyNamespaceSettingRequest, NamespaceContainerRequest.ContainerId string, NamespaceResourceContainer.Id string, schema 2.0.
- [Microsoft HCS schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference): Container.Networking and Networking.Namespace.
- [hcsshim creation networking](https://github.com/microsoft/hcsshim/blob/d2eb0783cbd0beeb7e4060b69dd4230fc3548280/internal/hcsoci/hcsdoc_wcow.go#L272): Windows creation sets `v2Container.Networking.Namespace = coi.actualNetworkNamespace`.
- [hcsshim HCN namespace implementation](https://github.com/microsoft/hcsshim/blob/d2eb0783cbd0beeb7e4060b69dd4230fc3548280/hcn/hcnnamespace.go): Container enum and returned Data.ID; generic native modify. No direct Container Add/Remove wrapper establishes a scoped wire-ID mapping.

Full-source searches also covered containerd `de4c4aa47f383efaab914eca404d682786141cbc` and Windows-classic-samples `434f6002bdf9cf9829406c3ff2b33387982d6168`. Their absence of a direct Container modify example is not treated as a reason to guess the ID. Exact archive digests and source matches are retained with the external draft.
