# HCN network ownership

A name beginning with `NanaBox.Managed.` is a label, not proof that NanaBox owns a network. New networks created through either NanaBox network creation route receive a persistent machine-wide record binding their GUID, exact name and type. Inspection and mutation compare this record with the current HCN identity. Unregistered legacy networks and foreign networks are read-only.

## Adopt a network created with an older NanaBox version

1. Open HCN resources, select Network, refresh, select the network and choose Inspect.
2. If it has no existing record and matches the historical NanaBox default shape (isolated persistent ICS with DNS/DHCP and optional firewall), an explanation and **Adopt my legacy NanaBox network…** button appear.
3. Continue only if you recognize it as a network you created using NanaBox. Confirm the ownership question. Adoption requires an administrator process and enables future modification and deletion.

The inspected full properties are submitted automatically; no JSON entry is required. If the network changes after inspection, adoption is rejected and you must inspect again. Selecting a different resource, changing kind, refreshing or submitting another operation discards the inspected adoption baseline. The system Default Switch and networks that do not match the historical shape cannot be adopted. Existing ownership records are never silently replaced.

Creation registration failures attempt rollback only against the fresh GUID after its exact ID/name/type are checked again. If readback or cleanup fails, NanaBox leaves the resource unregistered and read-only. Deletion erases the ownership record only after HCN confirms successful removal. Runtime-owned disconnected network reclamation uses its existing lifecycle independently.
