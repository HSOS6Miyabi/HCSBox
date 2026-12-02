# HCS namespaces

The VM settings action **Manage HCS namespaces and VM identity** manages labels,
shows the selected namespace's HCS inventory, and selects a namespace for the VM.
Labels are stored in a protected machine-wide registry. Creating or forgetting a
label does not create, delete, or stop an HCS VM. Namespace identifiers are HCS
naming scopes, not Windows authorization boundaries.

An explicit persistent identity uses NanaBox configuration version 6 and an explicit
`HcsIdentity` containing `NamespaceId` and `KernelId`. The kernel identifier is a
canonical nonzero GUID; the namespace is either a canonical nonzero GUID or
an empty string selecting the default namespace. The kernel ID is generated
for the VM and remains
unchanged when its friendly name changes. Publishing a new configuration from
the settings editor regenerates its kernel identity; it does not reuse an
editor's provisional identity. Configuration copying alone is not cloning:
opening a copied existing file retains its identity and ownership conflict.
Explicit clone/import-as-new consumers must regenerate the identity before
publication and independently copy or register their storage references.

The default global configuration format and its existing HCS identity remain
unchanged. Scoped creation, opening, and enumeration use the official HCS
namespace APIs. Missing host exports, access denial, and an absent scoped VM
never trigger a retry in the global namespace. Capability output reports export
availability separately from successful host operations. Availability on a
particular host requires validation; this feature has no permission to mutate a
VM merely to probe support.

The settings editor requires both the old and new identities to be stopped and
released before publishing an identity change. Saved execution state and an
existing checkpoint tree prevent that change. A profile label may be forgotten
without changing an existing configuration's explicit scope. A scoped VM's
default guest/runtime state filenames and remote desktop pipes use its kernel
identity, so identical friendly names do not select the same resources.

VM ownership mutexes, storage access grants/revocations, network endpoint owner
tags, process management, GPU share refresh, and stopped-owner checks use the
actual persistent kernel identity. Headless guest queries and SCM forwarding
also compare the exact namespace and kernel identity with the authenticated
worker status. A namespace does not replace the existing account, protected
configuration, process identity, runtime epoch, or approval checks.

Scoped artifact references use reference protocol 2 and promote the protected
global artifact ledger to schema 2. Legacy readers reject that schema rather
than treating a scoped runtime as an absent global VM. New readers retain legacy
global leases and never downgrade the ledger. Runtime reference activation,
stopped-reference recovery, retirement, and fresh reclamation census use the
same scope and kernel ID. Unknown protocols and unverified owners retain data.
Existing immutable disk-copy consolidation, external references, saved-memory
references, and durable deletion guards remain applicable.

The namespace manager's mock implementation contains synthetic metadata only;
it does not create an HCS instance. Real namespace creation, duplicate friendly
names, rename/continuation, stopped-owner recovery, and reclamation remain host
integration gates. They must be exercised only in isolated fixtures supported
by the host, not by substituting a global fixture on an unsupported OS.

Cold clones use a fresh namespace and kernel identity when a read-only scoped
open probe proves not-found support. Missing exports, E_NOTIMPL, and
ERROR_NOT_SUPPORTED select an explicit default-namespace identity with a new
persistent kernel GUID before publication. Other probe errors fail the clone.
An existing scoped identity is never rewritten or retried globally; stopped
ownership still requires HCS_E_SYSTEM_NOT_FOUND in its persisted scope.
