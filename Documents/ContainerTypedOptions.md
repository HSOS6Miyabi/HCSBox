# Managed container typed options draft

This extends process-isolated owned Windows container registrations with Processor, Networking and HvSocket options. It does not add HostedSystem, guest VBS or arbitrary HCS settings. All work is in this external draft; the implementation agent has not built, tested, called HCS/HCN or changed the repository.

## Confirmed public contracts

The Microsoft [HCS schema](https://learn.microsoft.com/en-us/virtualization/api/hcs/schemareference) defines Container.Processor Count as uint32 and Maximum/Weight as int64. The three limits are mutually exclusive; maximum uses hundredths of a percent, and weight ranges from 0 to 10000. Networking uses a Windows GUID string Namespace, GUID-array NetworkAdapters, boolean AllowUnqualifiedDnsQuery and string DnsSearchList. Container.HvSocket uses Config, unlike the VM device's HvSocketConfig wrapper. Its service ACL descriptors are strings, wildcard permission is boolean, and service keys are GUIDs. These fields begin with schema 2.0; the existing container Memory.SizeInMB requires schema 2.1.

Microsoft's [schema version reference](https://github.com/MicrosoftDocs/Virtualization-Documentation/blob/main/virtualization/api/hcs/SchemaReference.md#basicinformation) says a supported A.X version includes A.0 through A.X. The adapter requires Windows build 17763 or later, a successful Basic property query confirming major 2/minor at least 1, and the existing scoped workflow exports. OS version or DLL export presence alone does not establish schema support. Count additionally requires a nonzero host logical-processor count and cannot exceed it. No such gate was probed on this host during implementation.

The [public HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema) provides endpoint ID, Owner, HostComputeNetwork, HostComputeNamespace and MacAddress. Microsoft [hcsshim's namespace model](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnnamespace.go) represents membership as Type plus Data.ID and distinguishes Host from default/guest namespaces. Its [Windows container builder](https://github.com/microsoft/hcsshim/blob/main/internal/hcsoci/hcsdoc_wcow.go) uses the HCN namespace and comma-joins DNS suffixes for v2 Networking. This draft adds no implicit namespace attachment or foreign resource adoption.

## Typed model and bounded choices

Existing four-field HcsContainerConfiguration documents remain valid. The optional fifth field Options contains exactly Processor, Networking and HvSocket. Processor has Mode and Value; Default/0 omits the native processor object. Count has the application bound 1–65535, while Maximum and Weight accept 0–10000. Native Count is unsigned; Maximum/Weight are signed int64. Fractions, negatives, booleans-as-numbers, conflicting or unknown fields are rejected.

Networking is null or exactly NamespaceId, EndpointIds, DnsSearchList and AllowUnqualifiedDnsQuery. It supports 1–32 unique endpoints and at most eight bounded ASCII DNS suffixes. GUIDs are canonicalized and duplicate identities are rejected. NetworkSharedContainerName is deliberately unsupported; the builder never accepts a raw namespace-sharing name. HCS compute namespace and HCN network namespace remain distinct typed fields.

HvSocket is null or exactly AclProfile, ServiceIds and EnablePowerShellDirect. Profiles are SystemOnly and AdministratorsAndSystem. The builder owns the protected SY-only or SY/BA SDDL; public settings and UI cannot supply SDDL, arbitrary SIDs, deny/allow ACEs or wildcard binds. It bounds and canonicalizes 1–32 service GUIDs and always emits AllowWildcardBinds=false. Default bind/connect ACLs use the selected restricted profile, including unlisted services. PowerShell Direct requires the explicit administrator profile. No CCG cookie, credential specification or HvSocket transport is injected through these options.

## Ownership and lifecycle

EndpointEffects is a pure fault-injection seam. The real NativeEndpointEffects validates the HKLM managed resource registry, namespace type, endpoint owner NanaBox.ResourceManager and versioned managed-network creation record against fresh HCN properties. A display name or GUID alone is insufficient. VM adapters, default/guest namespaces, unregistered endpoints and system/default/mirrored networks are rejected.

Selected endpoints must equal the entire namespace endpoint membership, blocking hidden interfaces. Unknown namespace resource types and unknown container members are rejected. Allowed container-member IDs come exclusively from HcnNamespaceContainers::MembershipStore.ProviderContainerIds, which verifies protected exact native provider receipts. Catalog KernelId/RuntimeId guesses are not accepted as membership authority. This is an explicit integration dependency on the separate HcnNamespaceContainers draft.

The protected container-network-leases.json catalog binds authenticated owner SID, container registration, namespace and endpoint identity witnesses. Endpoint and namespace leases are exclusive to one registration. Creation verifies fresh endpoint associations against the durable witness. Namespace/endpoint/network modification and deletion through HCN management, endpoint port mutation for resource-manager endpoints and SwitchDelete retain the same store guard through native mutation. The lock order is global HostNetwork mutation mutex, then the HCS layer/container store; normal container operations, option configuration and CCG creation follow it. Other VM endpoint flows retain their existing owner checks.

Register retains networking alongside layer references before native creation. Apply options requires an owned Registered/Stopped registration, exact revision/epoch, successful native absence and no retained CCG consumer. It preserves compute namespace, memory and layers. The desired configuration and Configure intent become durable before endpoint-lease replacement. Failures leave Pending/Uncertain state and use the existing explicit Recover path, which repairs references and observes native state without replaying creation. Deletion releases networking only after existing exact scoped absence proof. CCG guarded creation uses the same Resources builder; BaseOS guards and CCG private state ownership remain intact.

## Product path

QuickStart gains a Managed Windows containers button. The modern dialog registers prepared writable layers with their catalog-owned immutable parents, edits typed options, and offers Create/Start/Stop/Terminate/Delete/Recover. It lists only registered HCS namespaces and complete owned HCN namespace membership. An unavailable configured network is marked unavailable and must be explicitly replaced; refresh failure cannot silently clear it.

Every mutation captures the exact selection/epoch/revision and typed fields before the existing modern confirmation flyout, which defaults to Cancel. Native work begins on the background thread only after approval. Service and dialog errors use static messages. Native responses remain under the existing CCG private JSON guards and validated identity/state whitelist. No raw JSON, security descriptor or private DSM surface appears in this UI.

## Validation seam and integration

The two OS-free helper headers and their dependency hashes are frozen in pure-manifest.json for Luna. Verify CPU exclusive modes and native integer types; GUID and DNS bounds; exact HCN ownership/membership; unknown container-member rejection; duplicate/foreign lease conflicts; full resource mutation guards; fixed SDDL profiles; and Basic/schema/build/scoped export gating. No native test or build was run by this implementation agent.

Integrate the HcnNamespaceContainers receipt header/callback patch alongside these changes. HostedSystem/parent selection remains a separate patch owned by its agent; merge optional configuration fields without dropping Options. Apply small patches rather than overwriting source snapshots, preserving current root compile fixes and QuickStart workspace admission/welcome behavior. Native host behavior remains unverified until the authorized validation lane runs it.

Luna subsequently reported 58 focused pure checks passing, including the canonical GUID/MAC lease publication and endpoint/namespace/network fences. This does not validate Windows APIs, shared wiring or UI compilation. The independent CCG confirmation change is delivered under Drafts/ContainerCCGConfirmation and is not mixed into this options patch.
