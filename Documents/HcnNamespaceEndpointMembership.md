# Owned HCN namespace endpoint membership

In **HCN resources**, choose **Namespace**, refresh, select a managed Host or
Guest namespace, and inspect it. For guided edits choose one managed endpoint
and **Add selected endpoint** or **Remove selected endpoint**. Expert mode uses
`ResourceType: "Endpoint"`, `RequestType: "Add"` or `"Remove"`, and
`Settings: { "EndpointId": "<GUID>" }`. Neither mode moves an endpoint from a
different namespace. Default and unregistered namespaces stay read-only.

Both modes now send the full inspected `ExpectedProperties`. A submitted
attempt, canceled confirmation, selection change, or manual Refresh consumes
the snapshot. Live inventory refresh can keep an unchanged snapshot, or clear
it if the namespace was deleted, changed, or cannot be verified. Notifications
only trigger observation. If callbacks are unavailable, refresh manually.
Inspect again before retrying or making another change.

The existing host-network mutation lock and container lease restrictions still
apply. The backend checks the live endpoint GUID, resource-manager registration,
native `Owner`, associated network and namespace. Before the native call it
compares the exact inspected target against the properties of the **same**
namespace handle it is about to modify. Add requires both an unattached endpoint
and no existing membership for it; Remove requires that both the endpoint
association and the namespace membership identify the selected pair. Remote
endpoints are not blanket-blocked: HCN still decides which requests it supports.
The comparison is optimistic; HCN has no atomic conditional modification and
other tools can still race it.

After successful submission `Applied: true` is retained even if readback fails,
without replaying the operation. `ReadbackSucceeded` means the exact namespace
and endpoint were observed and passed the identity checks. `MembershipVerified`
further requires both sources to show the requested association (or removal)
and the other endpoint members to remain unchanged. A missing or mismatched
readback is not a rollback and does not establish connectivity. Inspect before
manually retrying. Unverified properties from a different owner or identity are
not returned. This path changes neither the separately journaled
[owned container membership](HcnNamespaceContainers.md) nor network/endpoint
policy edits.

Contracts: [Microsoft HCN schema](https://learn.microsoft.com/en-us/virtualization/api/hcn/hns_schema)
defines the modify envelope, namespace resource data and endpoint association;
[Microsoft hcsshim](https://github.com/microsoft/hcsshim/blob/main/hcn/hcnnamespace.go)
corroborates reading endpoint IDs out of the namespace resource list.
`Tests/HcnNamespaceEndpointMembership.Tests.cpp` exercises the production
logic with injected reads and writes; the mock-only Settings UI exercises
guided Add and expert Remove. Neither is native HCN acceptance.
